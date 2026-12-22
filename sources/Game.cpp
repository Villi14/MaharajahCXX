#include "../headers/Game.h"
#include "../headers/Bitboard.h"
#include "../headers/Clock.h"
#include "../headers/Move.h"
#include "../headers/Notation.h"
#include "../headers/Perft.h"
#include "../headers/Search.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <sys/select.h>
#  include <unistd.h>
#endif

// CMake defines MAHARAJAH_VERSION as a string literal. The Flutter build hook
// can't: on Windows it runs cl.exe through cmd.exe, which mangles the command
// line when an argument carries quotes. It passes the bare MAHARAJAH_VERSION_NUMBER
// instead, and the string is made here.
#if !defined(MAHARAJAH_VERSION) && defined(MAHARAJAH_VERSION_NUMBER)
#  define MAHARAJAH_STRINGIFY_(x) #x
#  define MAHARAJAH_STRINGIFY(x) MAHARAJAH_STRINGIFY_(x)
#  define MAHARAJAH_VERSION MAHARAJAH_STRINGIFY(MAHARAJAH_VERSION_NUMBER)
#endif

using namespace std;

namespace maharajah {

namespace {

// the console input buffer, before any redirection (tests swap std::cin's buffer)
streambuf* const console_input = cin.rdbuf();

// true when a line of input is waiting, so a running search can react to "stop"
bool input_waiting() {
  streambuf* const input = cin.rdbuf();
  if(input->in_avail() > 0)
    return true;
  if(input != console_input)
    return false;

#if defined(_WIN32)
  static const HANDLE handle = GetStdHandle(STD_INPUT_HANDLE);
  static DWORD mode{ };
  static const bool pipe = !GetConsoleMode(handle, &mode);
  DWORD available{ };
  if(pipe)
    return !PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr) || available > 0;
  GetNumberOfConsoleInputEvents(handle, &available);
  return available > 1;
#else
  fd_set read_fds;
  FD_ZERO(&read_fds);
  FD_SET(STDIN_FILENO, &read_fds);
  timeval timeout{ };
  select(STDIN_FILENO + 1, &read_fds, nullptr, nullptr, &timeout);
  return FD_ISSET(STDIN_FILENO, &read_fds);
#endif
}

// integer at the start of `text` after any spaces; 0 when there is none, as atoi
int to_int(string_view text) {
  text.remove_prefix(min(text.find_first_not_of(' '), text.size()));
  int value{ };
  from_chars(text.data(), text.data() + text.size(), value);
  return value;
}

// integer following `name` in a "go" command, or `fallback` when absent
int go_argument(const string_view command, const string_view name, const int fallback) {
  const auto position = command.find(name);
  if(position == string_view::npos)
    return fallback;
  return to_int(command.substr(position + name.size()));
}

// N of "go nodes N", at least 1; 0 when absent
u64 go_nodes(const string_view command) {
  constexpr string_view name{ "nodes" };
  const auto position = command.find(name);
  if(position == string_view::npos)
    return 0;
  string_view text = command.substr(position + name.size());
  text.remove_prefix(min(text.find_first_not_of(' '), text.size()));
  u64 value{ };
  from_chars(text.data(), text.data() + text.size(), value);
  return max<u64>(value, 1);
}

// option names are compared without regard to case, as UCI asks
bool same_name(const string_view left, const string_view right) {
  const auto lower = [](const char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; };
  return ranges::equal(left, right, { }, lower, lower);
}

// `input` is the command `token`, alone or followed by arguments ("go" but not "gox")
bool is_token(const string_view input, const string_view token) {
  return input.starts_with(token) && (input.size() == token.size() || input[token.size()] == ' ' || input[token.size()] == '\n');
}

// name and value of a "setoption name <name> value <value>" line
optional<pair<string_view, string_view>> option_name_value(const string_view input) {
  constexpr string_view prefix{ "setoption name " };
  constexpr string_view separator{ " value " };
  if(!input.starts_with(prefix))
    return nullopt;
  const string_view rest = input.substr(prefix.size());
  const auto at = rest.find(separator);
  if(at == string_view::npos)
    return nullopt;
  return pair{ rest.substr(0, at), rest.substr(at + separator.size()) };
}

} // namespace

Game::Game() {
  // once the search is told to stop, later lines wait for the move to be sent
  engine_.time_control.poll = [this](TimeControl&) {
    if(!stop_requested_ && input_waiting())
      read_search_input();
  };
}

void Game::read_search_input() {
  TimeControl& time = engine_.time_control;
  string line;

  if(!getline(cin, line)) {
    stop_requested_ = true;
    time.stopped = true;
    time.quit = true;
    return;
  }

  if(!line.empty() && line.back() == '\r')
    line.pop_back();

  if(protocol_ == Protocol::xboard) {
    read_xboard_search_input(std::move(line));
    return;
  }

  if(is_token(line, "stop") || is_token(line, "quit")) {
    stop_requested_ = true;
    time.stopped = true;
    time.quit = is_token(line, "quit");
  } else if(is_token(line, "isready")) {
    cout << "readyok\n" << flush;
  } else if(!line.empty()) {
    pending_.push_back(std::move(line));
  }
}

bool Game::next_command(string& command) {
  if(!pending_.empty()) {
    command = std::move(pending_.front());
    pending_.pop_front();
    return true;
  }

  if(!getline(cin, command))
    return false;

  if(!command.empty() && command.back() == '\r')
    command.pop_back();
  return true;
}

GameState Game::state() const {
  return game_state_;
}

int Game::shutdown() {
  game_state_ = end_game;
  return score_;
}

string Game::print_bitboard(const u64 bitboard, const bool print_to_console) {
  stringstream ss;
  if(print_to_console) {
    ss << "0x" << hex << bitboard << ",";
  } else {
    for(int rank{ }; rank < BoardGeometry::ranks; ++rank) {
      for(int file{ }; file < BoardGeometry::files; ++file) {
        const Squares square{ to_square(rank * BoardGeometry::ranks + file) };

        if(!file) {
          string rank_string = to_string(BoardGeometry::ranks - rank);
          ss << " " << rank_string << " ";
        }
        ss << " ";
        const bool bit{ get_bit(bitboard, square) };
        ss << (bit ? "1" : "0");
      }
      ss << '\n';
    }
    ss << "\n    a b c d e f g h\n";
    ss << "    Bitboard: ";
    ss << "0x" << hex << bitboard << '\n';
  }

  if(print_to_console) {
    cout << ss.str() << '\n';
  }
  return ss.str();
}

string Game::print_board(const bool print_to_console) const {
  stringstream ss;
  ss << "\n";
  for(int rank{ }; rank < BoardGeometry::ranks; ++rank) {
    for(int file{ }; file < BoardGeometry::files; ++file) {
      if(!file)
        ss << " " << 8 - rank << " ";

      const Pieces piece = engine_.board.state.piece_on(to_square(rank * BoardGeometry::ranks + file));
      ss << " ";
      if(piece == no_pieces)
        ss << ".";
      else
        ss << Notation::display_pieces[piece];
    }
    ss << "\n";
  }

  ss << "\n    a b c d e f g h\n\n";
  ss << "    Side:     " << (engine_.board.state.side ? "black" : "white") << "\n";
  ss << "    En passant:  ";
  if(engine_.board.state.en_passant != no_square)
    ss << Notation::square_to_coordinates[engine_.board.state.en_passant];
  else
    ss << "no";
  ss << "\n";
  // clang-format off
  ss << "    Castling:  "
     << ((engine_.board.state.castle & wk) ? 'K' : '-')
     << ((engine_.board.state.castle & wq) ? 'Q' : '-')
     << ((engine_.board.state.castle & bk) ? 'k' : '-')
     << ((engine_.board.state.castle & bq) ? 'q' : '-') << "\n";
  // clang-format on
  ss << "\n";

  string str = ss.str();
  if(print_to_console)
    cout << str;

  return str;
}

expected<void, string_view> Game::parse_fen(const string_view fen) {
  return engine_.board.parse_fen(fen);
}

void Game::print_attacked_squares(Colors side) const {
  stringstream ss;

  for(int rank{ }; rank < BoardGeometry::ranks; ++rank) {
    for(int file{ }; file < BoardGeometry::files; ++file) {
      const auto square = to_square(rank * BoardGeometry::ranks + file);
      if(!file)
        ss << " " << BoardGeometry::ranks - rank << " ";

      ss << " " << (engine_.board.is_square_attacked(square, side) ? 1 : 0);
    }
    ss << "\n";
  }
  ss << ("\n    a b c d e f g h\n\n");
  cout << ss.str();
}

void Game::print_move(const int move) {
  cout << Board::move_to_string(move) << '\n';
}

void Game::print_move_list() const {
  MoveList moves_list;
  engine_.board.generate_moves(moves_list);
  stringstream ss;

  if(moves_list.size() == 0) {
    ss << "\n     No move in the move list!\n";
    cout << ss.str();
    return;
  }

  ss << "\n     move    piece     capture   double    enpass    castling\n\n";

  for(const int move : moves_list) {
    // clang-format off
    ss << "      " << left << setw(5) << Board::move_to_string(move) << right
       << "   " << Notation::display_pieces[Move::get_move_piece(move)]
       << "         " << (Move::get_move_capture(move) ? 1 : 0)
       << "         " << (Move::get_move_double(move) ? 1 : 0)
       << "         " << (Move::get_move_enpassant(move) ? 1 : 0)
       << "         " << (Move::get_move_castling(move) ? 1 : 0) << "\n";
    // clang-format on
  }

  ss << "\n\n     Total number of moves: " << moves_list.size() << "\n\n";

  cout << ss.str();
}

// parse user/GUI move string input (e.g. "e7e8q")
int Game::parse_move(const string_view move_string) const {
  return engine_.board.parse_move(move_string);
}

// search position for the best move
void Game::search_position(const int depth, const bool wait_for_stop) {
  stop_requested_ = false;
  const SearchResult result = run_search(engine_, depth, &cout);

  // the search ran out of depth (or found nothing to search) before "stop"
  while(wait_for_stop && !stop_requested_)
    read_search_input();

  cout << "bestmove " << (result.best_move ? Board::move_to_string(result.best_move) : "(none)") << '\n' << flush;
}

// parse UCI "go" command, e.g. "go depth 8", "go nodes 100000", "go movetime 1000", "go wtime 60000 btime 60000 winc 1000"
void Game::parse_go(const string_view command) {
  // "go perft N": legal move paths to depth N, per root move as in Stockfish
  if(command.find("perft") != string_view::npos) {
    const u64 nodes = Perft(engine_.board).perft_divide(go_argument(command, "perft", 1));
    cout << "\nNodes searched: " << nodes << "\n\n" << flush;
    return;
  }

  const Colors side = engine_.board.state.side;
  const int increment = go_argument(command, side == white ? "winc" : "binc", 0);
  const int clock_time = go_argument(command, side == white ? "wtime" : "btime", -1);
  const int moves_to_go = go_argument(command, "movestogo", 30);
  const int movetime = go_argument(command, "movetime", -1);
  int depth = go_argument(command, "depth", -1);
  const bool is_infinite = command.find("infinite") != string_view::npos;

  set_time_limits(clock_time, increment, moves_to_go, movetime);
  engine_.time_control.node_limit = go_nodes(command);

  // no depth limit: search until the time runs out or "stop" arrives
  if(depth == -1)
    depth = Limits::max_ply;

  // a pure fixed-depth search runs to completion; anything else listens for "stop"
  engine_.time_control.poll_input = engine_.time_control.timeset || movetime != -1 || depth == Limits::max_ply;

  search_position(depth, is_infinite);
}

void Game::set_time_limits(const int clock_time, const int increment, int moves_to_go, const int movetime) {
  TimeControl& time = engine_.time_control;
  time.reset();
  int uci_time = clock_time;

  if(movetime != -1) {
    uci_time = movetime;
    moves_to_go = 1;
  }

  time.starttime = now_ms();

  if(uci_time != -1) {
    time.timeset = true;

    if(moves_to_go > 0)
      uci_time /= moves_to_go;

    // leave a margin for GUI lag
    if(uci_time > 1500)
      uci_time -= 50;

    time.stoptime = time.starttime + uci_time + increment;

    // On a clock the share of the remaining time above is a target: no iteration
    // starts after 60 % of it, and one already running may go on to 2.5 times it,
    // but not past 40 % of the time left.
    if(movetime == -1 && clock_time > 0) {
      const int target = static_cast<int>(time.stoptime - time.starttime);
      time.soft_stoptime = time.starttime + target * 3 / 5;
      time.stoptime = time.starttime + max(target, min(target * 5 / 2, clock_time * 2 / 5));

      // Never past the clock itself. With "movestogo 1" (the last move of a 40/15 period)
      // the share above is the whole clock, and the increment is added only after the
      // move: keep a reserve for the GUI's lag and the move's own overhead.
      const auto latest = time.starttime + max(clock_time - 50 - clock_time / 20, clock_time / 2);
      time.stoptime = min(time.stoptime, latest);
      time.soft_stoptime = min(time.soft_stoptime, time.stoptime);
    }
  }
}

/*  Example UCI commands to init position on chess board

    // init start position
    position startpos

    // init start position and make the moves on chess board
    position startpos moves e2e4 e7e5

    // init position from FEN string
    position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1

    // init position from fen string and make moves on chess board
    position fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1 moves e2a6 e8g8
*/
void Game::parse_position(string_view command) {
  if(command.starts_with("position"))
    command.remove_prefix(8);

  const auto moves_position = command.find("moves");
  const string_view setup = command.substr(0, moves_position);

  const auto fen_position = setup.find("fen");
  const bool from_fen = fen_position != string_view::npos && setup.substr(0, fen_position).find("startpos") == string_view::npos;
  if(const auto loaded = engine_.set_position(from_fen ? setup.substr(fen_position + 3) : Fen::start_position); !loaded) {
    cout << "info string " << loaded.error() << "\n" << flush;
    return;
  }

  if(moves_position != string_view::npos) {
    istringstream moves{ string(command.substr(moves_position + 5)) };
    string move;

    while(moves >> move) {
      if(!engine_.apply_move(move)) {
        cout << "info string illegal move ignored\n" << flush;
        break;
      }
    }
  }

  if(verbose_)
    print_board();
}

void Game::print_uci_info() {
  cout << "id name Maharajah " << MAHARAJAH_VERSION << "\n";
  cout << "id author Villi\n";
  cout << "option name Hash type spin default " << default_hash_mb << " min " << min_hash_mb << " max " << max_hash_mb << "\n";
  cout << "option name Skill Level type spin default " << SearchConfig::max_skill << " min " << SearchConfig::min_skill << " max " << SearchConfig::max_skill
       << "\n";
  cout << "option name Threads type spin default " << Engine::min_threads << " min " << Engine::min_threads << " max " << Engine::max_threads << "\n";
  cout << "option name EvalFile type string default <empty>\n";
  cout << "option name UseNNUE type check default true\n";
  cout << "option name Seed type spin default 0 min 0 max 4294967295\n";
  cout << "option name UCI_Chess960 type check default false\n";
  cout << "uciok\n" << flush;
}

void Game::uci_loop() {
  string input;

  // a banner only: the id and options answer "uci", a second unasked uciok confuses GUIs
  cout << "Maharajah " << MAHARAJAH_VERSION << " by Villi\n" << flush;

  while(next_command(input)) {
    if(input.empty())
      continue;

    // isready
    if(input.starts_with("isready")) {
      cout << "readyok\n" << flush;
    }

    // position (the transposition table is kept between the moves of a game)
    else if(input.starts_with("position")) {
      parse_position(input);
    }

    // ucinewgame
    else if(input.starts_with("ucinewgame")) {
      parse_position("position startpos");
      engine_.transposition_table.clear();
    }

    // go
    else if(is_token(input, "go")) {
      parse_go(input);
    }

    // quit
    else if(input.starts_with("quit")) {
      break;
    }

    // xboard: the rest of the session speaks CECP
    else if(is_token(input, "xboard")) {
      xboard_loop();
      break;
    }

    // uci
    else if(input.starts_with("uci")) {
      print_uci_info();
    }

    else if(const auto option = option_name_value(input)) {
      set_option(option->first, option->second);
    }

    // "quit" arrived during a search
    if(engine_.time_control.quit)
      break;
  }
}

bool Game::set_option(const string_view name, const string_view value) {
  if(same_name(name, "Hash")) {
    engine_.transposition_table.resize(clamp(to_int(value), min_hash_mb, max_hash_mb));
  } else if(same_name(name, "Skill Level")) {
    engine_.search_config = SearchConfig::for_skill(to_int(value));
  } else if(same_name(name, "Threads")) {
    engine_.threads = clamp(to_int(value), Engine::min_threads, Engine::max_threads);
  } else if(same_name(name, "EvalFile")) {
    // a network file replaces the built-in network, "<empty>" restores it; a file that
    // cannot be loaded leaves the classic evaluation
    const string path{ value };
    if(path.empty() || path == "<empty>") {
      engine_.nnue.load_default_weights();
    } else if(!engine_.nnue.load_weights(path.c_str())) {
      if(protocol_ == Protocol::xboard)
        cout << "telluser cannot load the network " << path << "\n" << flush;
      else
        cout << "info string cannot load the network " << path << "\n" << flush;
    }
  } else if(same_name(name, "UseNNUE")) {
    // "false" (xboard: "0") switches to the classic evaluation
    engine_.eval_config.eval_mode = value == "false" || value == "0" ? EvalMode::classic : EvalMode::nnue;
  } else if(same_name(name, "UCI_Chess960")) {
    // castling written as the king onto its rook also for the orthodox squares; the
    // castling field is read in either form whatever this says
    Board::chess960_notation = value == "true" || value == "1";
  } else if(same_name(name, "Seed")) {
    // a nonzero seed makes the weaker skill levels repeat the same games; 0 keeps the
    // system-random seed the engine started with
    if(const unsigned long seed = strtoul(string{ value }.c_str(), nullptr, 10))
      engine_.random.state = static_cast<unsigned int>(seed);
  } else {
    return false;
  }
  return true;
}

void Game::play(const bool debug) {
  game_state_ = play_game;
  verbose_ = debug;

  if(debug) {
    (void)parse_fen(Fen::start_position);
    print_board();
    search_position(6);
  } else
    uci_loop();
}

} // namespace maharajah
