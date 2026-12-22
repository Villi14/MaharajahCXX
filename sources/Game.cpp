// What the protocols of Game share: input during a search, options and time limits. The
// protocols are in Uci.cpp and XBoard.cpp, the text pictures in GamePrint.cpp.

#include "../headers/Game.h"
#include "../headers/Clock.h"
#include "../headers/ConsoleInput.h"
#include "../headers/ParseNumber.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

using namespace std;

namespace maharajah {

namespace {

// option names are compared without regard to case, as UCI asks
bool same_name(const string_view left, const string_view right) {
  const auto lower = [](const char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; };
  return ranges::equal(left, right, { }, lower, lower);
}

// reads a line without its line end, "\r\n" included; false at the end of the input
bool read_line(string& line) {
  if(!getline(cin, line))
    return false;
  if(!line.empty() && line.back() == '\r')
    line.pop_back();
  return true;
}

// `time_ms` less a margin for GUI lag
int without_lag(const int time_ms) {
  return time_ms > 1500 ? time_ms - 50 : time_ms;
}

} // namespace

Game::Game() {
  // once the search is told to stop, later lines wait for the move to be sent
  engine_.time_control.poll = [this](TimeControl&) {
    if(!stop_requested_ && input_waiting())
      read_search_input();
  };
}

GameState Game::state() const {
  return game_state_;
}

int Game::shutdown() {
  game_state_ = end_game;
  return score_;
}

void Game::play(const bool debug) {
  game_state_ = play_game;
  verbose_ = debug;

  if(debug) {
    (void)parse_fen(Fen::start_position);
    print_board();
    search_position(6);
  } else {
    uci_loop();
  }
}

expected<void, string_view> Game::parse_fen(const string_view fen) {
  return engine_.board.parse_fen(fen);
}

// parse user/GUI move string input (e.g. "e7e8q")
Move Game::parse_move(const string_view move_string) const {
  return engine_.board.parse_move(move_string);
}

void Game::stop_search() {
  stop_requested_ = true;
  engine_.time_control.stopped = true;
}

void Game::read_search_input() {
  string line;

  if(!read_line(line)) {
    stop_search();
    engine_.time_control.quit = true;
    return;
  }

  if(protocol_ == Protocol::xboard)
    read_xboard_search_input(std::move(line));
  else
    read_uci_search_input(std::move(line));
}

bool Game::next_command(string& command) {
  if(pending_.empty())
    return read_line(command);

  command = std::move(pending_.front());
  pending_.pop_front();
  return true;
}

void Game::set_time_limits(const int clock_time, const int increment, const int moves_to_go, const int movetime) {
  TimeControl& time = engine_.time_control;
  time.reset();
  time.starttime = now_ms();

  if(movetime != -1) {
    time.timeset = true;
    time.stoptime = time.starttime + without_lag(movetime) + increment;
    return;
  }

  if(clock_time == -1)
    return;

  // an even share of the clock
  const int target = without_lag(moves_to_go > 0 ? clock_time / moves_to_go : clock_time) + increment;
  time.timeset = true;

  // a clock already run out
  if(clock_time <= 0) {
    time.stoptime = time.starttime + target;
    return;
  }

  // The share is a target: no iteration starts after 60 % of it, and one already running
  // may go on to 2.5 times it, but not past 40 % of the time left.
  const int stretched = max(target, min(target * 5 / 2, clock_time * 2 / 5));

  // Never past the clock itself. With "movestogo 1" (the last move of a 40/15 period)
  // the share is the whole clock, and the increment is added only after the move: keep a
  // reserve for the GUI's lag and the move's own overhead.
  const int latest = max(clock_time - 50 - clock_time / 20, clock_time / 2);

  const int hard_limit = min(stretched, latest);
  const int soft_limit = min(target * 3 / 5, hard_limit);
  time.stoptime = time.starttime + hard_limit;
  time.soft_stoptime = time.starttime + soft_limit;
}

void Game::load_network(const string& path) {
  if(path.empty() || path == "<empty>") {
    engine_.nnue.load_default_weights();
    return;
  }
  if(!engine_.nnue.load_weights(path.c_str()))
    cout << (protocol_ == Protocol::xboard ? "telluser" : "info string") << " cannot load the network " << path << "\n" << flush;
}

bool Game::set_option(const string_view name, const string_view value) {
  if(same_name(name, "Hash")) {
    engine_.transposition_table.resize(clamp(parse_number(value), min_hash_mb, max_hash_mb));
  } else if(same_name(name, "Skill Level")) {
    engine_.search_config = SearchConfig::for_skill(parse_number(value));
  } else if(same_name(name, "Threads")) {
    engine_.threads = clamp(parse_number(value), Engine::min_threads, Engine::max_threads);
  } else if(same_name(name, "EvalFile")) {
    load_network(string{ value });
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

} // namespace maharajah
