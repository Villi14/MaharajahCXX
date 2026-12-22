#pragma once

#include "Engine.h"

#include <memory>
#include <ostream>
#include <span>

namespace maharajah {

struct SearchResult {
  Move best_move{ };
  // score of the last completed iteration
  int score{ };
  // last completed iteration
  int depth{ };
  u64 nodes{ };
};

// Iterative-deepening PVS with aspiration windows, a transposition table, null-move
// pruning, late-move reductions, futility / late-move pruning and SEE-pruned quiescence.
// Weaker skill levels cap the depth and may pick a near-best root move.
class Search {
  public:
  static constexpr int infinity{ Scores::infinity };
  static constexpr int mate_value{ Scores::mate_value };
  static constexpr int mate_score{ Scores::mate_score };

  explicit Search(Engine& engine)
      : Search(engine, engine.board) { }

  // Searches `board` (a copy of the engine's, for a helper thread) with the engine's
  // hash table and settings. Thread 0 is the main search: it alone checks the clock
  // and input, clears the stop flag and picks the move. A helper just stops when the
  // flag is set.
  Search(Engine& engine, Board& board, const int thread_index = 0)
      : engine_(engine)
      , board_(board)
      , thread_index_(thread_index)
      , helper_(thread_index > 0) {
    if(engine.eval_config.eval_mode == EvalMode::nnue && engine.nnue.has_loaded_weights()) {
      nnue_ = &engine.nnue;
      accumulators_ = std::make_unique<std::array<NnueAccumulator, Limits::max_ply + 1>>();
    }
  }

  // Searches to `depth` plies (or until stopped). Writes UCI "info" lines to `info` if given.
  SearchResult run(int depth, std::ostream* info = nullptr);

  // Score of the current position, searched `depth` plies deep, for the side to move.
  int negamax(int alpha, int beta, int depth);
  int quiescence(int alpha, int beta);

  [[nodiscard]] u64 nodes() const {
    return nodes_;
  }

#ifdef MAHARAJAH_TESTING
  friend struct SearchTestAccess;
#endif

  private:
  // late move reductions start with this move, from this depth on
  static constexpr int full_depth_moves{ 4 };
  static constexpr int reduction_limit{ 3 };
  static constexpr int aspiration_window{ 50 };
  // the pruning depth of the weaker levels; deeper, reverse futility pruning checks for
  // zugzwang and moves that give check are not pruned
  static constexpr int shallow_pruning_depth{ 2 };
  // a capture losing more than this per ply of depth by SEE is not searched
  static constexpr int losing_capture_margin_per_depth{ 100 };
  // the clock and input are checked once per this many nodes
  static constexpr u64 communicate_interval{ 2048 };
  // The one-ply search after a stop before the first iteration has a limit of its own:
  // the search's time limit again, at least the minimum, or the default without one.
  static constexpr int fallback_min_ms{ 100 };
  static constexpr int fallback_default_ms{ 1000 };

  // Move-ordering scores; moves are searched highest score first.
  struct MoveOrder {
    static constexpr int hash_move{ 30000 };
    // the previous iteration's principal variation move
    static constexpr int pv_move{ 20000 };
    // plus MVV-LVA and, for a capturing promotion, the promotion bonus
    static constexpr int capture{ 10000 };
    // plus the promotion bonus
    static constexpr int quiet_promotion{ 9500 };
    // plus the value of the promoted piece
    static constexpr int promotion_bonus{ 2000 };
    static constexpr int first_killer{ 9000 };
    static constexpr int second_killer{ 8000 };
    // a capture that loses material by SEE, plus MVV-LVA: after every quiet move
    static constexpr int losing_capture{ -40000 };
  };
  // history scores stay within +-history_limit, below the killer moves
  static constexpr int history_limit{ 7000 };
  static_assert(history_limit < MoveOrder::second_killer);

  // The root moves of the current iteration with their scores, for picking the move
  // to play (anti-repetition, weaker skill levels).
  struct RootMoves {
    int count{ };
    std::array<Move, Limits::max_moves> moves{ };
    std::array<int, Limits::max_moves> scores{ };

    void add(const Move move, const int score) {
      if(count == Limits::max_moves)
        return;
      moves[count] = move;
      scores[count] = score;
      ++count;
    }

    // best score first, ties in search order
    void sort();
  };

  // The bounds the next iteration is searched with, close around the last score.
  struct AspirationWindow {
    int alpha{ -infinity };
    int beta{ infinity };
    int step{ aspiration_window };

    // Moves the bound that `score` failed at past it (the score is fail-soft), by a step
    // that doubles on every retry; false if the score lies inside the window.
    bool widen(int score);
    void center_on(int score);
  };

  // What negamax knows about its node before it looks at the moves.
  struct Node {
    // after the check extension and the internal iterative reduction
    int depth{ };
    bool pv{ };
    bool in_check{ };
    // 0 in check
    int static_eval{ };
    // the side to move stands better than two plies ago: prune and reduce less
    bool improving{ };
    // never at the root, in PV nodes or in check
    bool can_prune{ };
  };

  // What to do with a move that looks not worth searching. A pruned mate would stay hidden
  // for several iterations, so all but the most shallow pruning spares moves giving check,
  // which are known only once made.
  enum class Pruning { none, always, unless_check };

  void reset();
  void communicate();
  // "go nodes": the main thread checks it at every node, so the limit is kept closely
  [[nodiscard]] bool node_limit_reached() const;
  // adds the nodes searched since the last report to the engine's helper_nodes
  void report_nodes();
  [[nodiscard]] bool stopped() const {
    return engine_.time_control.stopped.load(std::memory_order_relaxed);
  }
  [[nodiscard]] int evaluate();
  // NNUE evaluation of the current node: its accumulator is reused, updated from the
  // parent's or rebuilt
  [[nodiscard]] int evaluate_nnue();
  [[nodiscard]] bool should_return_draw_score() const;
  [[nodiscard]] int effective_depth(int depth) const;

  // the score of being mated at this ply
  [[nodiscard]] int mated_score() const {
    return -mate_value + ply_;
  }

  // one iteration of run: searches `depth` until the score lies inside the window
  int search_iteration(AspirationWindow& window, int depth);
  // For a search stopped before its first iteration finished ("stop" right after "go", a
  // time limit already in the past): a one-ply search still gives a move. It has a limit of
  // its own, not none: with dozens of men in reach of each other (pawn walls with swarms
  // behind them) the quiescence search of that one ply ran for hours. Stopped again, it
  // plays the best of the root moves it finished, or the first legal move; depth stays 0.
  void search_one_ply(SearchResult& result);

  // Plays `move` one ply deeper, remembering the position for repetition detection;
  // false (and nothing changed) if the move is illegal.
  bool make_move(Move move, TypeMove type_move = TypeMove::all_moves);
  // Passes the turn one ply deeper (null-move pruning).
  void make_null_move();
  // Takes back the last make_move or make_null_move.
  void unmake_move();

  // the weaker levels keep the search their strength was measured with: it ignores
  // Node::improving
  [[nodiscard]] bool uses_improving() const {
    return engine_.search_config.pruning_depth > shallow_pruning_depth;
  }
  // `static_eval` of this node is better than the one two plies ago
  [[nodiscard]] bool is_improving(int static_eval) const;
  // reverse futility pruning: true when the static evaluation is so far above beta that the
  // node can return it
  [[nodiscard]] bool reverse_futility_cutoff(const Node& node, int beta) const;
  // late move pruning: past this many moves, quiet ones are not searched
  [[nodiscard]] int late_move_limit(const Node& node) const;
  // futility, late-move and losing-capture pruning of one move, before it is made
  [[nodiscard]] Pruning move_pruning(const Node& node, Move move, int moves_searched, int late_limit, int alpha);
  // Score of the move just made: reduced if late and quiet, then in a null window, then in
  // the full window, each only if the one before did not settle it.
  int search_move(const Node& node, int alpha, int beta, int moves_searched, bool quiet);

  // true when the side to move may be in zugzwang, where null-move pruning is unsound
  [[nodiscard]] bool zugzwang_prone() const;
  // score after passing the turn, from a reduced null-window search at beta
  int null_move_score(int beta, int depth);
  // makes `move` followed by the child's line the principal variation from this ply
  void update_pv(Move move);
  // killer moves and history after the quiet `move` caused a beta cutoff, with a
  // malus for the quiet moves searched before it
  void reward_quiet_cutoff(Move move, int depth, std::span<const Move> failed_quiet_moves);

  void update_history(Move move, int bonus);
  // `hash_move` (from the hash table, no_move if none) is searched first
  [[nodiscard]] int score_move(Move move, Move hash_move, bool see_order);
  [[nodiscard]] int score_capture(Move move, int promotion_bonus, bool see_order);
  // with `see_order`, captures that lose material by SEE go after the quiet moves
  void sort_moves(MoveList& moves_list, Move hash_move = no_move, bool see_order = false);
  void enable_pv_scoring(const MoveList& moves_list);

  int verify_root_candidate_score(Move move);
  bool root_move_repeats_position(Move move);
  Move select_non_repeating_root_move(Move best_move);
  // Picks the root move to play: the best one at full strength. Weaker skill levels avoid
  // repeating a position and vary their play early in the game.
  Move select_root_move();
  // a random near-best root move that survives a tactical check, most often `best_move`
  Move select_varied_root_move(Move best_move);
  // the first legal move in move order, no_move without one
  Move first_legal_move();

  void print_info(std::ostream& out, int score, int depth, int elapsed) const;
  void print_uci_info(std::ostream& out, int score, int depth, int elapsed, u64 nodes) const;
  void print_xboard_info(std::ostream& out, int score, int depth, int elapsed, u64 nodes) const;

  Engine& engine_;
  Board& board_;
  int thread_index_{ };
  bool helper_{ };
  // nodes already added to the engine's helper_nodes
  u64 reported_nodes_{ };

  u64 nodes_{ };
  int ply_{ };
  // the board's repetition_index at the root: later entries are the searched line
  int root_repetition_index_{ };
  bool follow_pv_{ };
  bool score_pv_{ };
  std::array<std::array<Move, Limits::max_ply + 1>, 2> killer_moves_{ };
  std::array<std::array<int, BoardGeometry::squares>, PieceCount::all> history_moves_{ };
  // static evaluation of the node at each ply of the line, no_static_eval in check
  static constexpr int no_static_eval{ -infinity - 1 };
  std::array<int, Limits::max_ply + 1> static_evals_{ };
  std::array<int, Limits::max_ply + 1> pv_length_{ };
  std::array<std::array<Move, Limits::max_ply + 1>, Limits::max_ply + 1> pv_table_{ };
  RootMoves root_moves_{ };
  // set when the engine evaluates with a loaded network; accumulators by ply
  const Nnue* nnue_{ };
  std::unique_ptr<std::array<NnueAccumulator, Limits::max_ply + 1>> accumulators_;
};

// Lazy SMP: searches the engine's position with `engine.threads` threads that share
// the hash table, each on its own copy of the board. The main thread reports and
// picks the move; the helpers only fill the hash table, until the main thread
// finishes. With one thread this is Search(engine).run(); with more the result
// depends on thread timing.
SearchResult run_search(Engine& engine, int depth, std::ostream* info = nullptr);

} // namespace maharajah
