// The xboard / CECP side of Game (protocol version 2), entered by the "xboard" command:
// moves in coordinate notation, positions by setboard (the engine's own FEN, compound
// pieces and fields 7-8 included), thinking lines while "post" is on, and analyze mode.
// "variant maharajahd" is the same game in H. G. Muller's notation: unmoved pawns are
// D / d and field 7 lists the promotion pieces.
// The UCI side is in Game.cpp.

#include "../headers/Game.h"
#include "../headers/Search.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

// as in Game.cpp: the Flutter build hook passes the bare MAHARAJAH_VERSION_NUMBER
#if !defined(MAHARAJAH_VERSION) && defined(MAHARAJAH_VERSION_NUMBER)
#  define MAHARAJAH_STRINGIFY_(x) #x
#  define MAHARAJAH_STRINGIFY(x) MAHARAJAH_STRINGIFY_(x)
#  define MAHARAJAH_VERSION MAHARAJAH_STRINGIFY(MAHARAJAH_VERSION_NUMBER)
#endif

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

int to_int(const string_view text) {
  int value{ };
  from_chars(text.data(), text.data() + text.size(), value);
  return value;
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
  return to_int(text.substr(0, colon)) * 60'000 + seconds_to_ms(text.substr(colon + 1));
}

// commands that may wait until the search is over without spoiling it
bool keeps_search(const string_view command) {
  for(const string_view word : { "time", "otim", "post", "nopost", "easy", "hard", "computer", "name", "rating", "ics", "random",
                                 "accepted", "rejected", "ping", "level", "st", "sd", "memory", "cores", "option", "hint", "bk" }) {
    if(command == word)
      return true;
  }
  return false;
}

// Whether the engine plays `fen` by the rules of "maharajahd", where D / d alone gives the
// double step and the list in field 7 alone the promotions. The engine knows two kinds of
// sides: classic (Q, R, B, N; double step by rank) and variant (any unmoved pawn; also M, C,
// A). So a classic side's pawns must be D exactly on its home rank; anything else is refused
// rather than played by the wrong rules. Empty when fine; `fen` has been parsed already.
string_view maharajahd_problem(const string_view fen, const array<bool, 2>& side_variant) {
  string_view rest = fen;
  string_view placement, promotions;
  for(int field{ }; field < 7 && !rest.empty(); ++field) {
    const auto [word, after] = split_command(rest);
    if(field == 0)
      placement = word;
    if(field == 6)
      promotions = word;
    rest = after;
  }

  int rank{ 8 };
  for(const char ch : placement) {
    if(ch == '/')
      --rank;
    if(ch != 'P' && ch != 'D' && ch != 'p' && ch != 'd')
      continue;
    const bool is_white = ch == 'P' || ch == 'D';
    if(promotions.find(is_white ? 'Q' : 'q') == string_view::npos)
      return "maharajahd needs the promotion pieces after the move number";
    const bool unmoved = ch == 'D' || ch == 'd';
    if(!side_variant[is_white ? white : black] && unmoved != (rank == (is_white ? 2 : 7)))
      return "a side promoting to Q, R, B, N only needs D / d on its home rank and nowhere else";
  }
  return { };
}

} // namespace

void Game::print_xboard_features() const {
  cout << "feature done=0\n";
  cout << "feature myname=\"Maharajah " << MAHARAJAH_VERSION << "\" ping=1 setboard=1 usermove=1 time=1 draw=0 sigint=0 sigterm=0"
       << " reuse=1 analyze=1 colors=0 san=0 nps=0 debug=0 pause=0 exclude=0 memory=1 smp=1 variants=\"normal,maharajahd\"\n";
  cout << "feature option=\"Skill Level -spin " << SearchConfig::max_skill << ' ' << SearchConfig::min_skill << ' ' << SearchConfig::max_skill
       << "\"\n";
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

void Game::xboard_user_move(const string_view move) {
  if(!engine_.apply_move(move)) {
    cout << "Illegal move: " << move << '\n' << flush;
    return;
  }

  xboard_.moves.emplace_back(move);
  if(!xboard_.force && !xboard_.analyzing && engine_.board.state.side == xboard_.engine_side)
    xboard_think();
}

void Game::xboard_think() {
  Board& board = engine_.board;

  // nothing to play: the game is over, and the result says why
  if(!board.has_legal_move()) {
    if(!board.in_check())
      cout << "1/2-1/2 {Stalemate}\n" << flush;
    else if(board.state.side == white)
      cout << "0-1 {Black mates}\n" << flush;
    else
      cout << "1-0 {White mates}\n" << flush;
    return;
  }

  const int depth = xboard_.depth > 0 ? min(xboard_.depth, static_cast<int>(Limits::max_ply)) : -1;
  if(xboard_.movetime_ms > 0) {
    set_time_limits(-1, 0, 1, xboard_.movetime_ms, depth);
  } else {
    const int clock = xboard_.clock_ms >= 0 ? xboard_.clock_ms : xboard_.base_ms;
    // the moves this side has made since the start: the moves list alternates and the
    // engine is on move, so half of it
    const int mps = xboard_.moves_per_session;
    const int moves_to_go = mps > 0 ? mps - static_cast<int>(xboard_.moves.size() / 2) % mps : 30;
    set_time_limits(clock, xboard_.increment_ms, moves_to_go, -1, depth);
  }

  TimeControl& time = engine_.time_control;
  // "?" (move now) and "quit" are heard however the search is limited
  time.poll_input = true;
  stop_requested_ = false;
  discard_move_ = false;

  const SearchResult result = run_search(engine_, depth == -1 ? Limits::max_ply : depth, xboard_.post ? &cout : nullptr);

  if(discard_move_ || time.quit || !result.best_move)
    return;

  const string move = Board::move_to_string(result.best_move);
  engine_.apply_move(move);
  xboard_.moves.push_back(move);
  cout << "move " << move << '\n' << flush;
}

void Game::xboard_analyze() {
  TimeControl& time = engine_.time_control;
  set_time_limits(-1, 0, 30, -1, -1);
  time.poll_input = true;
  stop_requested_ = false;
  discard_move_ = false;

  const int depth = xboard_.depth > 0 ? min(xboard_.depth, static_cast<int>(Limits::max_ply)) : Limits::max_ply;
  run_search(engine_, depth, &cout);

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

bool Game::xboard_command(const string_view line) {
  const auto [command, rest] = split_command(line);

  if(command.empty() || command == "xboard" || command == "accepted" || command == "rejected" || command == "random" || command == "computer"
     || command == "name" || command == "rating" || command == "ics" || command == "easy" || command == "hard" || command == "draw"
     || command == "hint" || command == "bk" || command == "otim" || command == "." || command == "?") {
    return true;
  }

  if(command == "quit")
    return false;

  if(command == "protover") {
    print_xboard_features();
  } else if(command == "ping") {
    cout << "pong " << rest << '\n' << flush;
  } else if(command == "new") {
    xboard_.start_fen = Fen::start_position;
    xboard_.moves.clear();
    xboard_.maharajahd = false;
    xboard_.force = false;
    xboard_.engine_side = black;
    xboard_.depth = -1;
    xboard_.clock_ms = -1;
    xboard_replay();
    engine_.transposition_table.clear();
  } else if(command == "variant") {
    // the start position and the moves are the same in both; only setboard's notation differs
    if(rest == "normal" || rest == "maharajahd")
      xboard_.maharajahd = rest == "maharajahd";
    else
      cout << "Error (unsupported variant): " << rest << '\n' << flush;
  } else if(command == "force") {
    xboard_.force = true;
  } else if(command == "result") {
    xboard_.force = true;
  } else if(command == "go") {
    xboard_.force = false;
    xboard_.engine_side = engine_.board.state.side;
    xboard_think();
  } else if(command == "playother") {
    xboard_.force = false;
    xboard_.engine_side = engine_.board.state.side == white ? black : white;
  } else if(command == "level") {
    const auto [mps, after_mps] = split_command(rest);
    const auto [base, increment] = split_command(after_mps);
    xboard_.moves_per_session = max(to_int(mps), 0);
    xboard_.base_ms = base_to_ms(base);
    xboard_.increment_ms = seconds_to_ms(increment);
    xboard_.movetime_ms = 0;
  } else if(command == "st") {
    xboard_.movetime_ms = seconds_to_ms(rest);
  } else if(command == "sd") {
    xboard_.depth = to_int(rest);
  } else if(command == "time") {
    // centiseconds
    xboard_.clock_ms = max(to_int(rest), 0) * 10;
  } else if(command == "usermove") {
    xboard_user_move(rest);
  } else if(command == "setboard") {
    if(const auto loaded = engine_.set_position(rest); !loaded) {
      cout << "tellusererror Illegal position: " << loaded.error() << '\n' << flush;
      xboard_replay();
    } else if(const auto problem = xboard_.maharajahd ? maharajahd_problem(rest, engine_.board.state.side_variant) : string_view{ }; !problem.empty()) {
      cout << "tellusererror Illegal position: " << problem << '\n' << flush;
      xboard_replay();
    } else {
      xboard_.start_fen = string{ rest };
      xboard_.moves.clear();
    }
  } else if(command == "undo" || command == "remove") {
    const size_t count = min<size_t>(command == "undo" ? 1 : 2, xboard_.moves.size());
    xboard_.moves.resize(xboard_.moves.size() - count);
    xboard_replay();
  } else if(command == "post") {
    xboard_.post = true;
  } else if(command == "nopost") {
    xboard_.post = false;
  } else if(command == "analyze") {
    xboard_.analyzing = true;
  } else if(command == "exit") {
    xboard_.analyzing = false;
  } else if(command == "memory") {
    set_option("Hash", rest);
  } else if(command == "cores") {
    set_option("Threads", rest);
  } else if(command == "option") {
    const auto equals = rest.find('=');
    const string_view name = rest.substr(0, equals);
    const string_view value = equals == string_view::npos ? string_view{ } : rest.substr(equals + 1);
    if(!set_option(name, value))
      cout << "Error (unknown option): " << name << '\n' << flush;
  } else if(engine_.board.parse_move(command)) {
    // a move without "usermove" (a GUI that rejected the feature)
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
