// The xboard / CECP side of Game (protocol version 2), entered by the "xboard" command:
// moves in coordinate notation, positions by setboard (the engine's own FEN, compound
// pieces, D / d pawns and the promotion list included), thinking lines while "post" is on,
// and analyze mode. "variant maharajahd" names the game: H. G. Muller's notation, where
// D / d alone gives the double step and the list in field 7 alone the promotions.
// "variant fischerandom" is Chess960: setboard brings the start (X-FEN or Shredder-FEN
// castling), and castling is written as the king onto its own rook ("e1h1", "c1g1"). Every
// variant reads that form, the orthodox king's two-square move ("e1g1") and O-O / O-O-O.
// The UCI side is in Game.cpp.

#include "../headers/Game.h"
#include "../headers/Move.h"
#include "../headers/ParseNumber.h"
#include "../headers/Search.h"
#include "../headers/Version.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>

using namespace std;

namespace maharajah {

namespace {

// the first word of `line` and the text after it (leading spaces dropped)
pair<string_view, string_view> split_command(string_view line) {
  line.remove_prefix(min(line.find_first_not_of(' '), line.size()));
  const auto end = min(line.find(' '), line.size());
  string_view rest = line.substr(end);
  rest.remove_prefix(min(rest.find_first_not_of(' '), rest.size()));
  while(!rest.empty() && rest.back() == ' ')
    rest.remove_suffix(1);
  return { line.substr(0, end), rest };
}

// "40", "0.5": seconds, possibly with a fraction, in milliseconds
int seconds_to_ms(const string_view text) {
  return static_cast<int>(strtod(string{ text }.c_str(), nullptr) * 1000.0 + 0.5);
}

// level's BASE: minutes, or "M:SS"
int base_to_ms(const string_view text) {
  const auto colon = text.find(':');
  if(colon == string_view::npos)
    return seconds_to_ms(text) * 60;
  return parse_number(text.substr(0, colon)) * 60'000 + seconds_to_ms(text.substr(colon + 1));
}

// O-O / O-O-O (or with zeros), as some GUIs send castling, as the engine's own move
// string; anything else unchanged
string castling_text_to_move(Board& board, const string_view text) {
  const bool kingside = text == "O-O" || text == "0-0";
  if(!kingside && text != "O-O-O" && text != "0-0-0")
    return string{ text };
  MoveList list;
  board.generate_moves(list);
  for(const int move : list) {
    if(!Move::is_castling(move))
      continue;
    // stored as the king onto its rook: the rook's side of the king says which castling
    const bool rook_kingside = (Move::target_of(move) & 7) > (Move::source_of(move) & 7);
    if(rook_kingside == kingside)
      return Board::move_to_string(move);
  }
  return string{ text };
}

bool is_one_of(const string_view command, const initializer_list<string_view> words) {
  return ranges::find(words, command) != words.end();
}

// commands that ask nothing of the engine between searches
bool is_ignored(const string_view command) {
  return command.empty() ||
         is_one_of(command,
                   { "xboard", "accepted", "rejected", "random", "computer", "name", "rating", "ics", "easy", "hard", "draw", "hint", "bk", "otim", ".", "?" });
}

// commands that may wait until the search is over without spoiling it
bool keeps_search(const string_view command) {
  return is_one_of(command, { "time",     "otim",     "post", "nopost", "easy", "hard", "computer", "name",  "rating", "ics",  "random",
                              "accepted", "rejected", "ping", "level",  "st",   "sd",   "memory",   "cores", "option", "hint", "bk" });
}

} // namespace

void Game::print_xboard_features() const {
  cout << "feature done=0\n";
  cout << "feature myname=\"Maharajah " << MAHARAJAH_VERSION << "\" ping=1 setboard=1 usermove=1 time=1 draw=0 sigint=0 sigterm=0"
       << " reuse=1 analyze=1 colors=0 san=0 nps=0 debug=0 pause=0 exclude=0 memory=1 smp=1 variants=\"normal,maharajahd,fischerandom\"\n";
  cout << "feature option=\"Skill Level -spin " << SearchConfig::max_skill << ' ' << SearchConfig::min_skill << ' ' << SearchConfig::max_skill << "\"\n";
  cout << "feature option=\"UseNNUE -check 1\"\n";
  cout << "feature option=\"EvalFile -file \"\n";
  cout << "feature option=\"Seed -spin 0 0 2147483647\"\n";
  cout << "feature done=1\n" << flush;
}

void Game::xboard_replay() {
  if(!engine_.set_position(xboard_.start_fen))
    xboard_.start_fen = Fen::start_position;

  for(size_t index{ }; index < xboard_.moves.size(); ++index) {
    if(!engine_.apply_move(xboard_.moves[index])) {
      xboard_.moves.resize(index);
      break;
    }
  }
}

void Game::xboard_user_move(const string_view text) {
  // kept in the engine's own form, so undo can replay it
  const string move = castling_text_to_move(engine_.board, text);
  if(!engine_.apply_move(move)) {
    cout << "Illegal move: " << text << '\n' << flush;
    return;
  }

  xboard_.moves.push_back(move);
  if(!xboard_.force && !xboard_.analyzing && engine_.board.state.side == xboard_.engine_side)
    xboard_think();
}

void Game::print_xboard_result() const {
  const Board& board = engine_.board;
  if(!board.in_check())
    cout << "1/2-1/2 {Stalemate}\n" << flush;
  else if(board.state.side == white)
    cout << "0-1 {Black mates}\n" << flush;
  else
    cout << "1-0 {White mates}\n" << flush;
}

void Game::set_xboard_time_limits() {
  if(xboard_.movetime_ms > 0) {
    set_time_limits(-1, 0, 1, xboard_.movetime_ms);
    return;
  }

  const int clock = xboard_.clock_ms >= 0 ? xboard_.clock_ms : xboard_.base_ms;
  // the moves this side has made since the start: the moves list alternates and the
  // engine is on move, so half of it
  const int moves_made = static_cast<int>(xboard_.moves.size() / 2);
  const int session = xboard_.moves_per_session;
  const int moves_to_go = session > 0 ? session - moves_made % session : 30;
  set_time_limits(clock, xboard_.increment_ms, moves_to_go, -1);
}

SearchResult Game::xboard_search(ostream* info) {
  // "?" (move now) and "quit" are heard however the search is limited
  engine_.time_control.poll_input = true;
  stop_requested_ = false;
  discard_move_ = false;

  const int max_depth = Limits::max_ply;
  return run_search(engine_, xboard_.depth > 0 ? min(xboard_.depth, max_depth) : max_depth, info);
}

void Game::xboard_think() {
  // nothing to play: the game is over
  if(!engine_.board.has_legal_move()) {
    print_xboard_result();
    return;
  }

  set_xboard_time_limits();
  const SearchResult result = xboard_search(xboard_.post ? &cout : nullptr);

  if(discard_move_ || engine_.time_control.quit || !result.best_move)
    return;

  const string move = Board::move_to_string(result.best_move);
  engine_.apply_move(move);
  xboard_.moves.push_back(move);
  cout << "move " << move << '\n' << flush;
}

void Game::xboard_analyze() {
  set_time_limits(-1, 0, 30, -1);
  xboard_search(&cout);

  // searched out (a mate, a depth limit): the analysis waits for the next command
  while(!stop_requested_)
    read_search_input();
}

void Game::read_xboard_search_input(string&& line) {
  TimeControl& time = engine_.time_control;
  const auto [command, rest] = split_command(line);

  if(command.empty() || command == "." || command == "draw")
    return;

  if(command == "quit") {
    stop_requested_ = true;
    time.stopped = true;
    time.quit = true;
    return;
  }

  // move now: the search plays the best move it has
  if(command == "?") {
    if(!xboard_.analyzing) {
      stop_requested_ = true;
      time.stopped = true;
    }
    return;
  }

  // While analysing a ping is answered at once; while thinking on its own move, only
  // after the move is sent.
  if(command == "ping" && xboard_.analyzing) {
    cout << "pong " << rest << '\n' << flush;
    return;
  }

  // Anything else changes the game ("force", "new", "usermove", "undo", "setboard",
  // "result", "exit", ...): the search stops, and a move it was thinking on is void.
  if(!keeps_search(command)) {
    stop_requested_ = true;
    time.stopped = true;
    discard_move_ = !xboard_.analyzing;
  }
  pending_.push_back(std::move(line));
}

void Game::xboard_new_game() {
  xboard_.start_fen = Fen::start_position;
  xboard_.moves.clear();
  xboard_.maharajahd = false;
  xboard_.fischerandom = false;
  Board::chess960_notation = false;
  xboard_.force = false;
  xboard_.engine_side = black;
  xboard_.depth = -1;
  xboard_.clock_ms = -1;
  xboard_replay();
  engine_.transposition_table.clear();
}

// normal and maharajahd: the same start and moves, only setboard's notation differs;
// fischerandom: the start comes by setboard, castling is the king onto its rook
void Game::xboard_variant(const string_view name) {
  if(!is_one_of(name, { "normal", "maharajahd", "fischerandom" })) {
    cout << "Error (unsupported variant): " << name << '\n' << flush;
    return;
  }
  xboard_.maharajahd = name == "maharajahd";
  xboard_.fischerandom = name == "fischerandom";
  Board::chess960_notation = xboard_.fischerandom;
}

// "MPS BASE INC"
void Game::xboard_level(const string_view arguments) {
  const auto [moves_per_session, after_moves] = split_command(arguments);
  const auto [base, increment] = split_command(after_moves);
  xboard_.moves_per_session = max(parse_number(moves_per_session), 0);
  xboard_.base_ms = base_to_ms(base);
  xboard_.increment_ms = seconds_to_ms(increment);
  xboard_.movetime_ms = 0;
}

void Game::xboard_setboard(const string_view fen) {
  if(const auto loaded = engine_.set_position(fen); !loaded) {
    cout << "tellusererror Illegal position: " << loaded.error() << '\n' << flush;
    xboard_replay();
    return;
  }
  xboard_.start_fen = string{ fen };
  xboard_.moves.clear();
}

void Game::xboard_undo(const size_t count) {
  xboard_.moves.resize(xboard_.moves.size() - min(count, xboard_.moves.size()));
  xboard_replay();
}

// "NAME=VALUE", or "NAME" alone
void Game::xboard_option(const string_view text) {
  const auto equals = text.find('=');
  const string_view name = text.substr(0, equals);
  const string_view value = equals == string_view::npos ? string_view{ } : text.substr(equals + 1);
  if(!set_option(name, value))
    cout << "Error (unknown option): " << name << '\n' << flush;
}

bool Game::xboard_command(const string_view line) {
  const auto [command, rest] = split_command(line);

  if(is_ignored(command))
    return true;
  if(command == "quit")
    return false;

  // the game
  if(command == "new") {
    xboard_new_game();
  } else if(command == "variant") {
    xboard_variant(rest);
  } else if(command == "setboard") {
    xboard_setboard(rest);
  } else if(command == "usermove") {
    xboard_user_move(rest);
  } else if(command == "undo") {
    xboard_undo(1);
  } else if(command == "remove") {
    xboard_undo(2);
  }
  // who plays
  else if(command == "force" || command == "result") {
    xboard_.force = true;
  } else if(command == "go") {
    xboard_.force = false;
    xboard_.engine_side = engine_.board.state.side;
    xboard_think();
  } else if(command == "playother") {
    xboard_.force = false;
    xboard_.engine_side = opponent(engine_.board.state.side);
  } else if(command == "analyze") {
    xboard_.analyzing = true;
  } else if(command == "exit") {
    xboard_.analyzing = false;
  }
  // the limits of a search
  else if(command == "level") {
    xboard_level(rest);
  } else if(command == "st") {
    xboard_.movetime_ms = seconds_to_ms(rest);
  } else if(command == "sd") {
    xboard_.depth = parse_number(rest);
  } else if(command == "time") {
    // centiseconds
    xboard_.clock_ms = max(parse_number(rest), 0) * 10;
  }
  // the engine
  else if(command == "protover") {
    print_xboard_features();
  } else if(command == "ping") {
    cout << "pong " << rest << '\n' << flush;
  } else if(command == "post") {
    xboard_.post = true;
  } else if(command == "nopost") {
    xboard_.post = false;
  } else if(command == "memory") {
    set_option("Hash", rest);
  } else if(command == "cores") {
    set_option("Threads", rest);
  } else if(command == "option") {
    xboard_option(rest);
  }
  // a move without "usermove" (a GUI that rejected the feature)
  else if(engine_.board.parse_move(castling_text_to_move(engine_.board, command))) {
    xboard_user_move(command);
  } else {
    cout << "Error (unknown command): " << command << '\n' << flush;
  }

  return true;
}

void Game::xboard_loop() {
  protocol_ = Protocol::xboard;
  engine_.info_format = InfoFormat::xboard;
  xboard_ = { };
  xboard_replay();

  string input;
  while(true) {
    // analysis runs whenever no command is waiting
    if(xboard_.analyzing && pending_.empty())
      xboard_analyze();

    if(engine_.time_control.quit || !next_command(input) || !xboard_command(input) || engine_.time_control.quit)
      break;
  }
}

} // namespace maharajah
