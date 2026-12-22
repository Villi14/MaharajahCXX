#pragma once

#include "Engine.h"
#include "Search.h"

#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace maharajah {

enum GameState { start_game, play_game, end_game };

struct Game {
  static constexpr int default_hash_mb{ 64 };
  static constexpr int min_hash_mb{ 4 };
  static constexpr int max_hash_mb{ 1024 };

  Game();
  // the search's input callback refers to this object
  Game(const Game&) = delete;
  Game& operator=(const Game&) = delete;
  void play(bool debug = false);
  int shutdown();
  [[nodiscard]] GameState state() const;
  std::string print_board(bool print_to_console = true) const;
  void print_attacked_squares(Colors side) const;
  std::expected<void, std::string_view> parse_fen(std::string_view fen);
  static std::string print_bitboard(u64 bitboard, bool print_to_console = false);
  static void print_move(Move move);
  // the pseudo-legal moves of the current position
  void print_move_list() const;
  Move parse_move(std::string_view move_string) const;
  void parse_go(std::string_view command);
  // Searches and prints "bestmove". With `wait_for_stop` ("go infinite") a search that
  // ends by itself still holds the move back until "stop" or "quit" arrives.
  void search_position(int depth, bool wait_for_stop = false);
  void parse_position(std::string_view command);
  // UCI; an "xboard" command switches to xboard_loop
  void uci_loop();
  // xboard / CECP protocol version 2, entered by the "xboard" command
  void xboard_loop();

  static void print_uci_info();

#ifdef MAHARAJAH_TESTING
  friend struct GameTestAccess;
#endif

  private:
  enum class Protocol { uci, xboard };

  // the xboard game: the position is start_fen plus moves (undo replays it)
  struct XboardState {
    std::string start_fen{ Fen::start_position };
    std::vector<std::string> moves{ };
    bool force{ };
    bool analyzing{ };
    // "variant maharajahd": setboard takes D / d pawns and the promotion list
    bool maharajahd{ };
    // "variant fischerandom": Chess960; castling is written as the king onto its own rook
    // (Board::chess960_notation, as Fairy-Stockfish writes it), also on the orthodox squares
    bool fischerandom{ };
    bool post{ true };
    Colors engine_side{ black };
    // "level MPS BASE INC" (40 moves in 5 minutes until one arrives), "st", "sd", "time"
    int moves_per_session{ 40 };
    int base_ms{ 300'000 };
    int increment_ms{ };
    int movetime_ms{ };
    int depth{ -1 };
    // the engine's clock from the last "time", -1 before one arrives
    int clock_ms{ -1 };
  };

  // Sets an option by its UCI name in any case (also xboard's "option NAME=VALUE");
  // false when the name is unknown.
  bool set_option(std::string_view name, std::string_view value);
  // Resets the time control and sets the limits of the next search: the clock (-1 =
  // none), the increment, the moves until the next time control and a fixed time per
  // move (-1 = none).
  void set_time_limits(int clock_time, int increment, int moves_to_go, int movetime);

  // the "EvalFile" option: a network file replaces the built-in network, "" or "<empty>"
  // restores it; a file that cannot be loaded leaves the classic evaluation
  void load_network(const std::string& path);

  // one UCI command; false when the session is over ("quit", or "xboard" and its loop)
  bool uci_command(std::string_view input);
  // the moves after "position ... moves", up to the first illegal one
  void play_moves(std::string_view move_list);
  // a line that arrived during a UCI search (see read_search_input)
  void read_uci_search_input(std::string&& line);

  // one xboard command; false on "quit"
  bool xboard_command(std::string_view command);
  void print_xboard_features() const;
  // loads start_fen and plays the moves again
  void xboard_replay();
  // the commands of the same names
  void xboard_new_game();
  void xboard_variant(std::string_view name);
  void xboard_level(std::string_view arguments);
  void xboard_setboard(std::string_view fen);
  void xboard_option(std::string_view text);
  // takes back up to `count` moves ("undo" one, "remove" two)
  void xboard_undo(std::size_t count);
  void xboard_user_move(std::string_view move);
  // searches and plays the engine's move, or reports the result when there is none
  void xboard_think();
  // analyses until a command interrupts it
  void xboard_analyze();
  // the result of a game whose side to move has no legal move
  void print_xboard_result() const;
  // the limits of the engine's next move, from "level", "st" and "time"
  void set_xboard_time_limits();
  // searches to the depth of "sd", listening for commands; the time limits are set before
  SearchResult xboard_search(std::ostream* info);
  // a line that arrived during an xboard search (see read_search_input)
  void read_xboard_search_input(std::string&& line);

  // ends the running search, which then sends its move
  void stop_search();
  // Reads one line that arrived during a search: "stop" and "quit" (or the end of the
  // input) end the search, "isready" is answered at once, anything else waits in
  // pending_ until the search is over.
  void read_search_input();
  // the next command: one that arrived during a search, else a line of input
  bool next_command(std::string& command);

  Engine engine_{ };
  // commands that arrived during a search, oldest first
  std::deque<std::string> pending_{ };
  // "stop" or "quit" arrived for the current search
  bool stop_requested_{ };
  GameState game_state_{ start_game };
  int score_{ };
  bool verbose_{ false };
  Protocol protocol_{ Protocol::uci };
  XboardState xboard_{ };
  // the xboard command that ended the search makes its move void ("force", "new", ...)
  bool discard_move_{ };
};

} // namespace maharajah
