// The UCI side of Game, the protocol the engine starts with. The xboard side is in
// XBoard.cpp, what both share in Game.cpp.

#include "../headers/Game.h"
#include "../headers/ParseNumber.h"
#include "../headers/Perft.h"
#include "../headers/Search.h"
#include "../headers/Version.h"

#include <algorithm>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

using namespace std;

namespace maharajah {

namespace {

// integer following `name` in a "go" command, or `fallback` when absent
int go_argument(const string_view command, const string_view name, const int fallback) {
  const auto position = command.find(name);
  if(position == string_view::npos)
    return fallback;
  return parse_number(command.substr(position + name.size()));
}

// N of "go nodes N", at least 1; 0 when absent
u64 go_nodes(const string_view command) {
  constexpr string_view name{ "nodes" };
  const auto position = command.find(name);
  if(position == string_view::npos)
    return 0;
  return max<u64>(parse_number<u64>(command.substr(position + name.size())), 1);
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

void Game::uci_loop() {
  string input;

  // a banner only: the id and options answer "uci", a second unasked uciok confuses GUIs
  cout << "Maharajah " << MAHARAJAH_VERSION << " by Villi\n" << flush;

  // time_control.quit: "quit" arrived during a search
  while(next_command(input) && uci_command(input) && !engine_.time_control.quit) {
  }
}

bool Game::uci_command(const string_view input) {
  if(input.starts_with("isready")) {
    cout << "readyok\n" << flush;
  } else if(input.starts_with("position")) {
    // the transposition table is kept between the moves of a game
    parse_position(input);
  } else if(input.starts_with("ucinewgame")) {
    parse_position("position startpos");
    engine_.transposition_table.clear();
  } else if(is_token(input, "go")) {
    parse_go(input);
  } else if(input.starts_with("quit")) {
    return false;
  } else if(is_token(input, "xboard")) {
    // the rest of the session speaks CECP
    xboard_loop();
    return false;
  } else if(input.starts_with("uci")) {
    print_uci_info();
  } else if(const auto option = option_name_value(input)) {
    set_option(option->first, option->second);
  }
  return true;
}

void Game::read_uci_search_input(string&& line) {
  if(is_token(line, "stop")) {
    stop_search();
  } else if(is_token(line, "quit")) {
    stop_search();
    engine_.time_control.quit = true;
  } else if(is_token(line, "isready")) {
    cout << "readyok\n" << flush;
  } else if(!line.empty()) {
    pending_.push_back(std::move(line));
  }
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

  if(moves_position != string_view::npos)
    play_moves(command.substr(moves_position + 5));

  if(verbose_)
    print_board();
}

void Game::play_moves(const string_view move_list) {
  istringstream moves{ string(move_list) };
  string move;

  while(moves >> move) {
    if(!engine_.apply_move(move)) {
      cout << "info string illegal move ignored\n" << flush;
      return;
    }
  }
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

// search position for the best move
void Game::search_position(const int depth, const bool wait_for_stop) {
  stop_requested_ = false;
  const SearchResult result = run_search(engine_, depth, &cout);

  // the search ran out of depth (or found nothing to search) before "stop"
  while(wait_for_stop && !stop_requested_)
    read_search_input();

  cout << "bestmove " << (result.best_move ? Board::move_to_string(result.best_move) : "(none)") << '\n' << flush;
}

} // namespace maharajah
