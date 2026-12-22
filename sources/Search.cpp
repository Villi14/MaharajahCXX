#include "../headers/Search.h"
#include "../headers/Bitboard.h"
#include "../headers/Clock.h"
#include "../headers/Endgame.h"
#include "../headers/Evaluation.h"
#include "../headers/Evaluator.h"
#include "../headers/Move.h"
#include "../headers/See.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace maharajah {

namespace {

// most valuable victim / least valuable attacker, indexed [attacker][victim]
constexpr auto mvv_lva = [] {
  std::array<std::array<int, PieceCount::all>, PieceCount::all> table{ };
  const auto value = [](const int piece) { return Evaluation::piece_value[piece] / 100 + 1; };

  for(int attacker{ }; attacker < PieceCount::all; ++attacker) {
    for(int victim{ }; victim < PieceCount::all; ++victim)
      table[attacker][victim] = value(victim) * 100 + (10 - value(attacker));
  }
  return table;
}();

// a move searched later than this is reduced like this one
constexpr int max_reduction_moves{ 256 };

// quiet moves remembered per node for the history malus; the ones after them go without
constexpr int max_failed_quiets{ 256 };

// late-move reductions in plies, indexed [depth][moves searched]
const auto late_move_reductions = [] {
  std::array<std::array<int, max_reduction_moves>, Limits::max_ply + 1> table{ };
  for(int depth{ 1 }; depth <= Limits::max_ply; ++depth) {
    for(int moves{ 1 }; moves < max_reduction_moves; ++moves)
      table[depth][moves] = static_cast<int>(0.75 + std::log(depth) * std::log(moves) / 2.25);
  }
  return table;
}();

// Plies a late quiet move is reduced by: from the table plus `adjustment`, one less in
// PV nodes, at least one and never into quiescence (depth is at least reduction_limit).
int late_move_reduction(const int depth, const int moves_searched, const bool pv_node, const int adjustment) {
  const int reduction =
      late_move_reductions[std::min(depth, Limits::max_ply)][std::min(moves_searched, max_reduction_moves - 1)] - (pv_node ? 1 : 0) + adjustment;
  return std::clamp(reduction, 1, depth - 2);
}

// stable insertion sort of `moves` by their `scores`, best score first
void sort_by_score(const std::span<int> moves, const std::span<int> scores) {
  for(std::size_t i{ 1 }; i < moves.size(); ++i) {
    const int score = scores[i];
    const int move = moves[i];
    std::size_t j = i;
    while(j > 0 && scores[j - 1] < score) {
      scores[j] = scores[j - 1];
      moves[j] = moves[j - 1];
      --j;
    }
    scores[j] = score;
    moves[j] = move;
  }
}

} // namespace

void Search::reset() {
  nodes_ = 0;
  reported_nodes_ = 0;
  if(!helper_)
    engine_.time_control.stopped = false;
  follow_pv_ = false;
  score_pv_ = false;
  ply_ = 0;
  root_repetition_index_ = board_.repetition_index;

  killer_moves_ = { };
  history_moves_ = { };
  static_evals_.fill(no_static_eval);
  pv_table_ = { };
  pv_length_ = { };
  root_moves_ = { };
}

void Search::communicate() {
  if(helper_) {
    report_nodes();
    return;
  }

  TimeControl& time = engine_.time_control;

  if(time.timeset && now_ms() > time.stoptime)
    time.stopped = true;

  if(node_limit_reached())
    time.stopped = true;

  if(time.poll_input && time.poll)
    time.poll(time);
}

bool Search::node_limit_reached() const {
  const TimeControl& time = engine_.time_control;
  return !helper_ && time.node_limit && nodes_ + time.helper_nodes.load(std::memory_order_relaxed) >= time.node_limit;
}

void Search::report_nodes() {
  engine_.time_control.helper_nodes.fetch_add(nodes_ - reported_nodes_, std::memory_order_relaxed);
  reported_nodes_ = nodes_;
}

int Search::evaluate() {
  const int score = nnue_ ? evaluate_nnue() : Evaluator::evaluate(board_.state);
  return Endgame::adjust(board_.state, score);
}

int Search::evaluate_nnue() {
  const BoardState& state = board_.state;
  NnueAccumulator& accumulator = (*accumulators_)[ply_];
  if(!accumulator.computed || accumulator.key != state.hash_key) {
    // the parent position is the state saved by the last make_move (or null move)
    const NnueAccumulator* parent = ply_ > 0 ? &(*accumulators_)[ply_ - 1] : nullptr;
    if(parent && board_.ply > 0 && parent->computed && parent->key == board_.history[board_.ply - 1].hash_key)
      nnue_->update(board_.history[board_.ply - 1], state, *parent, accumulator);
    else
      nnue_->refresh(state, accumulator);
  }
  return nnue_->evaluate(accumulator, state.side);
}

int Search::effective_depth(const int depth) const {
  const int cap = engine_.search_config.max_depth_cap;

  if(depth <= 0)
    return 1;
  if(cap == Limits::max_ply || depth < cap)
    return depth;
  return cap;
}

bool Search::should_return_draw_score() const {
  if(ply_ == 0)
    return false;

  const BoardState& state = board_.state;
  return (state.standard_rules && state.halfmove >= 100) || board_.is_search_repetition(root_repetition_index_) || board_.is_insufficient_material();
}

void Search::print_info(std::ostream& out, const int score, const int depth, const int elapsed) const {
  const u64 nodes = nodes_ + engine_.time_control.helper_nodes.load(std::memory_order_relaxed);
  if(engine_.info_format == InfoFormat::xboard)
    print_xboard_info(out, score, depth, elapsed, nodes);
  else
    print_uci_info(out, score, depth, elapsed, nodes);
}

void Search::print_xboard_info(std::ostream& out, const int score, const int depth, const int elapsed, const u64 nodes) const {
  const int mate_in = Scores::mate_in_moves(score);
  const int xboard_score = mate_in > 0 ? 100000 + mate_in : mate_in < 0 ? -100000 + mate_in : score;

  out << depth << ' ' << xboard_score << ' ' << elapsed / 10 << ' ' << nodes;
  for(int count{ }; count < pv_length_[0]; ++count)
    out << ' ' << Board::move_to_string(pv_table_[0][count]);
  out << '\n' << std::flush;
}

void Search::print_uci_info(std::ostream& out, const int score, const int depth, const int elapsed, const u64 nodes) const {
  if(const int mate_in = Scores::mate_in_moves(score))
    out << "info score mate " << mate_in;
  else
    out << "info score cp " << score;
  out << " depth " << depth << " nodes " << nodes << " nps " << nodes * 1000 / static_cast<u64>(std::max(elapsed, 1)) << " hashfull "
      << engine_.transposition_table.hashfull() << " time " << elapsed << " pv ";

  for(int count{ }; count < pv_length_[0]; ++count)
    out << Board::move_to_string(pv_table_[0][count]) << ' ';

  out << '\n' << std::flush;
}

bool Search::AspirationWindow::widen(const int score) {
  if(score <= alpha && alpha > -infinity)
    alpha = std::max(score - step, -infinity);
  else if(score >= beta && beta < infinity)
    beta = std::min(score + step, +infinity);
  else
    return false;

  step *= 2;
  return true;
}

void Search::AspirationWindow::center_on(const int score) {
  step = aspiration_window;
  alpha = score - step;
  beta = score + step;
}

int Search::search_iteration(AspirationWindow& window, const int depth) {
  while(true) {
    follow_pv_ = true;
    const int score = negamax(window.alpha, window.beta, depth);
    if(stopped() || !window.widen(score))
      return score;
  }
}

SearchResult Search::run(const int depth, std::ostream* info) {
  const auto start = now_ms();
  SearchResult result{ };
  reset();

  AspirationWindow window;
  const int max_depth = effective_depth(depth);

  // iterative deepening; odd helpers start a ply deeper so the threads spread over
  // two depths instead of all searching the same tree
  for(int current_depth{ 1 + thread_index_ % 2 }; current_depth <= max_depth && !stopped(); ++current_depth) {
    const int score = search_iteration(window, current_depth);
    if(stopped())
      break;

    window.center_on(score);
    result.score = score;
    result.depth = current_depth;

    if(info && pv_length_[0])
      print_info(*info, score, current_depth, static_cast<int>(now_ms() - start));

    if(helper_)
      continue;

    if(root_moves_.count > 0)
      result.best_move = select_root_move();

    // the next iteration would most likely not finish before the hard limit
    if(engine_.time_control.soft_stoptime && now_ms() >= engine_.time_control.soft_stoptime)
      break;
  }

  if(helper_)
    report_nodes();
  else if(!result.best_move)
    search_one_ply(result);

  result.nodes = nodes_;
  return result;
}

void Search::search_one_ply(SearchResult& result) {
  TimeControl& time = engine_.time_control;
  const bool timeset = time.timeset;
  const auto stoptime = time.stoptime;
  const bool poll_input = std::exchange(time.poll_input, false);
  const u64 node_limit = std::exchange(time.node_limit, 0);
  const auto limit = timeset ? std::max<std::int64_t>(stoptime - time.starttime, fallback_min_ms) : fallback_default_ms;
  time.timeset = true;
  time.stoptime = now_ms() + limit;
  time.stopped = false;

  follow_pv_ = false;
  const int score = negamax(-infinity, infinity, 1);
  if(!stopped()) {
    result.score = score;
    result.depth = 1;
  }
  result.best_move = root_moves_.count > 0 ? select_root_move() : first_legal_move();

  time.timeset = timeset;
  time.stoptime = stoptime;
  time.poll_input = poll_input;
  time.node_limit = node_limit;
  time.stopped = true;
}

namespace {

// Helper search threads, stopped and joined when this goes out of scope.
class HelperThreads {
  public:
  HelperThreads(Engine& engine, const int count)
      : engine_(engine)
      , boards_(static_cast<std::size_t>(count), engine.board) {
    threads_.reserve(boards_.size());
    try {
      for(int index{ }; index < count; ++index) {
        threads_.emplace_back([&engine, &board = boards_[static_cast<std::size_t>(index)], index] { Search(engine, board, index + 1).run(Limits::max_ply); });
      }
    } catch(...) {
      // the destructor does not run for a half-built object
      stop_and_join();
      throw;
    }
  }

  HelperThreads(const HelperThreads&) = delete;
  HelperThreads& operator=(const HelperThreads&) = delete;

  ~HelperThreads() {
    stop_and_join();
  }

  private:
  void stop_and_join() {
    engine_.time_control.stopped = true;
    for(std::thread& thread : threads_)
      thread.join();
  }

  Engine& engine_;
  std::vector<Board> boards_;
  std::vector<std::thread> threads_;
};

} // namespace

SearchResult run_search(Engine& engine, const int depth, std::ostream* info) {
  // Against a bare king, and a pawn or more up in a small endgame, every level plays at
  // full strength: the weak levels' depth cap and pruning left level 1 unable to mate
  // with king + queen or to promote in KPK (Endgame.h). Swapped for this search only,
  // before any helper thread reads it.
  struct ConfigRestore {
    Engine& engine;
    SearchConfig saved;
    ~ConfigRestore() {
      engine.search_config = saved;
    }
  } restore{ engine, engine.search_config };
  if(engine.search_config.skill_level < SearchConfig::max_skill && Endgame::plays_full_strength(engine.board.state)) {
    const int ui_difficulty = engine.search_config.ui_difficulty;
    engine.search_config = SearchConfig::for_skill(SearchConfig::max_skill);
    engine.search_config.ui_difficulty = ui_difficulty;
  }

  TimeControl& time = engine.time_control;
  time.helper_nodes = 0;

  const int helper_count = std::clamp(engine.threads, Engine::min_threads, Engine::max_threads) - 1;
  if(helper_count == 0)
    return Search(engine).run(depth, info);

  // cleared before the helpers start: the main search clears it only once it runs
  time.stopped = false;

  SearchResult result;
  {
    const HelperThreads helpers(engine, helper_count);
    result = Search(engine).run(depth, info);
  }

  result.nodes += time.helper_nodes;
  return result;
}

bool Search::make_move(const int move, const TypeMove type_move) {
  ++ply_;
  board_.remember_position();

  if(board_.make_move(move, type_move))
    return true;

  --ply_;
  board_.forget_position();
  return false;
}

void Search::make_null_move() {
  ++ply_;
  board_.remember_position();
  board_.make_null_move();
}

void Search::unmake_move() {
  --ply_;
  board_.forget_position();
  board_.pop_state();
}

// Requires the side to move to have at least two pieces besides king and pawns. With a
// single piece the pass may be the only move that does not lose: in
// kbK5/pp6/1P6/8/8/8/8/R7 w after 1. Ra6 every black move is mated (bxa6 b7#, a
// bishop move Rxa7#), but the pass fails high and Ra6 was never searched.
bool Search::zugzwang_prone() const {
  return count_bits(board_.state.non_pawn_pieces(board_.state.side)) < 2;
}

int Search::null_move_score(const int beta, const int depth) {
  // the reduction grows with depth
  const int reduction = 2 + depth / 6;

  make_null_move();
  const int score = -negamax(-beta, -beta + 1, std::max(0, depth - 1 - reduction));
  unmake_move();

  return score;
}

void Search::update_pv(const int move) {
  pv_table_[ply_][ply_] = move;
  for(int next_ply{ ply_ + 1 }; next_ply < pv_length_[ply_ + 1]; ++next_ply)
    pv_table_[ply_][next_ply] = pv_table_[ply_ + 1][next_ply];
  pv_length_[ply_] = pv_length_[ply_ + 1];
}

void Search::reward_quiet_cutoff(const int move, const int depth, const std::span<const int> failed_quiet_moves) {
  killer_moves_[1][ply_] = killer_moves_[0][ply_];
  killer_moves_[0][ply_] = move;

  const int bonus = std::min(engine_.search_config.history_bonus_scale * depth * depth, history_limit / 4);
  update_history(move, bonus);
  for(const int failed_move : failed_quiet_moves)
    update_history(failed_move, -bonus);
}

bool Search::is_improving(const int static_eval) const {
  return ply_ >= 2 && static_evals_[ply_ - 2] != no_static_eval && static_eval > static_evals_[ply_ - 2];
}

bool Search::reverse_futility_cutoff(const Node& node, const int beta) const {
  const SearchConfig& config = engine_.search_config;
  if(!node.can_prune || node.depth > config.pruning_depth)
    return false;

  // an improving position is trusted a ply more
  const int margin_depth = node.depth - (uses_improving() && node.improving ? 1 : 0);
  if(node.static_eval - config.reverse_futility_margin_per_depth * margin_depth < beta)
    return false;

  // Like the null move this assumes that some move keeps the evaluation, so beyond the
  // last two plies it is skipped where zugzwang is likely (Morphy's mate).
  return node.depth <= shallow_pruning_depth || !zugzwang_prone();
}

int Search::late_move_limit(const Node& node) const {
  const SearchConfig& config = engine_.search_config;
  const int limit = config.late_move_pruning_base + config.late_move_pruning_scale * node.depth;
  // a third fewer when the position is not improving
  return uses_improving() && !node.improving ? limit - limit / 3 : limit;
}

Search::Pruning Search::move_pruning(const Node& node, const int move, const int moves_searched, const int late_limit, const int alpha) {
  const SearchConfig& config = engine_.search_config;
  if(!node.can_prune || node.depth > config.pruning_depth)
    return Pruning::none;

  // Except for late moves in the last two plies, a node searches one move before it prunes:
  // pruning every move would leave it without a score, or misreport mate / stalemate.
  const bool any_searched = moves_searched > 0;

  // a capture that loses this much material is not worth a search this shallow
  if(Move::is_capture(move)) {
    const bool losing = any_searched && see_evaluate(board_, move) < -losing_capture_margin_per_depth * node.depth;
    return losing ? Pruning::unless_check : Pruning::none;
  }

  if(Move::is_promotion(move))
    return Pruning::none;

  // futile: a quiet move cannot lift a static evaluation this far below alpha
  const bool futile = any_searched && node.static_eval + config.futility_margin_per_depth * node.depth <= alpha;
  const bool late = moves_searched >= late_limit;
  if(!futile && !late)
    return Pruning::none;

  if(node.depth <= shallow_pruning_depth)
    return Pruning::always;
  return any_searched ? Pruning::unless_check : Pruning::none;
}

int Search::search_move(const Node& node, const int alpha, const int beta, const int moves_searched, const bool quiet) {
  const int depth = node.depth - 1;

  // the first move gets the full window
  if(moves_searched == 0)
    return -negamax(-beta, -alpha, depth);

  // late move reduction: a late quiet move is first searched shallower, and is done with
  // if even so it does not beat alpha
  if(quiet && moves_searched >= full_depth_moves && node.depth >= reduction_limit && !node.in_check) {
    // one ply more when the position is not improving
    const int adjustment = uses_improving() && !node.improving ? 1 : 0;
    const int reduction = late_move_reduction(node.depth, moves_searched, node.pv, adjustment);
    const int score = -negamax(-alpha - 1, -alpha, depth - reduction);
    if(score <= alpha)
      return score;
  }

  // the null window only asks whether the move beats alpha; the full window is for one
  // that lands inside it
  const int score = -negamax(-alpha - 1, -alpha, depth);
  if(score > alpha && score < beta)
    return -negamax(-beta, -alpha, depth);
  return score;
}

// Fail-soft negamax alpha-beta with principal variation search: the first move gets the
// full window, later ones a null window that only proves them no better than alpha.
int Search::negamax(int alpha, const int beta, const int depth) {
  pv_length_[ply_] = ply_;
  if(ply_ == 0)
    root_moves_.count = 0;

  if(should_return_draw_score())
    return 0;

  TranspositionTable& hash_table = engine_.transposition_table;
  const u64 hash_key = board_.state.hash_key;
  const bool root = ply_ == 0;
  const bool pv_node = beta - alpha > 1;
  const TranspositionTable::Probe hash_entry = hash_table.probe(hash_key, alpha, beta, depth, ply_);
  if(!root && !pv_node && hash_entry.score != TranspositionTable::no_entry)
    return hash_entry.score;

  if(nodes_ % communicate_interval == 0 || node_limit_reached())
    communicate();

  const bool in_check = board_.in_check();

  // In check the search goes on (the check extension below) instead of dropping into
  // quiescence, which would stand pat on a position that may be mate.
  if(depth == 0 && !in_check)
    return quiescence(alpha, beta);

  if(ply_ >= Limits::max_ply)
    return evaluate();

  // the king has been captured
  if(!board_.state.bitboards[colored(K, board_.state.side)])
    return mated_score();

  ++nodes_;

  Node node{ .depth = depth, .pv = pv_node, .in_check = in_check };
  if(in_check) {
    // not evaluated: nothing below that uses the evaluation applies in check
    static_evals_[ply_] = no_static_eval;
    // check extension
    ++node.depth;
  } else {
    node.static_eval = evaluate();
    static_evals_[ply_] = node.static_eval;
    node.improving = is_improving(node.static_eval);
    node.can_prune = !root && !pv_node;
  }

  // internal iterative reduction: without a stored move the move ordering is poor,
  // so search shallower; the next iteration finds the move in the table
  if(node.depth >= 4 && !root && !hash_entry.move)
    --node.depth;

  // so far above beta that a shallow search would fail high too
  if(reverse_futility_cutoff(node, beta))
    return node.static_eval;

  // null-move pruning: if the position still fails high after passing the turn, a real
  // move would too; tried only where the static evaluation already beats beta
  if(node.depth >= 3 && node.can_prune && node.static_eval >= beta && !zugzwang_prone()) {
    const int score = null_move_score(beta, node.depth);
    if(stopped())
      return 0;
    // an unverified mate from the null move is not returned
    if(score >= beta)
      return score >= mate_score ? beta : score;
  }

  MoveList moves_list;
  board_.generate_moves(moves_list);

  if(follow_pv_)
    enable_pv_scoring(moves_list);

  sort_moves(moves_list, hash_entry.move, true);

  const int late_limit = late_move_limit(node);
  HashFlag hash_flag = HashFlag::alpha;
  int best_move{ };
  int best_score{ -infinity };
  int legal_moves{ };
  int moves_searched{ };
  // non-captures searched without a cutoff, for the history malus
  std::array<int, max_failed_quiets> quiet_moves;
  int quiet_count{ };

  for(const int move : moves_list) {
    const bool capture = Move::is_capture(move);
    const bool quiet = !capture && !Move::is_promotion(move);

    const Pruning pruning = move_pruning(node, move, moves_searched, late_limit, alpha);
    if(pruning == Pruning::always)
      continue;

    if(!make_move(move))
      continue;

    ++legal_moves;

    if(pruning == Pruning::unless_check && !board_.in_check()) {
      unmake_move();
      continue;
    }

    const int score = search_move(node, alpha, beta, moves_searched, quiet);

    unmake_move();

    if(stopped())
      return 0;

    // fail-soft scores below alpha are bounds; keep them at alpha so the weak skill
    // levels choose among the same near-best moves as before
    if(root)
      root_moves_.add(move, std::max(score, alpha));

    ++moves_searched;
    best_score = std::max(best_score, score);

    // found a better move
    if(score > alpha) {
      hash_flag = HashFlag::exact;
      best_move = move;
      alpha = score;
      update_pv(move);

      // fail-soft beta cutoff
      if(score >= beta) {
        hash_table.write(hash_key, score, node.depth, HashFlag::beta, ply_, move);

        if(!capture)
          reward_quiet_cutoff(move, node.depth, std::span(quiet_moves).first(static_cast<std::size_t>(quiet_count)));

        return score;
      }
    }

    if(!capture && quiet_count < max_failed_quiets)
      quiet_moves[quiet_count++] = move;
  }

  // no legal moves: mate or stalemate
  if(legal_moves == 0)
    return in_check ? mated_score() : 0;

  // exact score, or an upper bound at or below alpha when the node fails low
  hash_table.write(hash_key, best_score, node.depth, hash_flag, ply_, best_move);
  return best_score;
}

// Captures only, until the position is quiet: the side to move may "stand pat" on the
// static evaluation instead of capturing.
int Search::quiescence(int alpha, int beta) {
  if(should_return_draw_score())
    return 0;

  if(nodes_ % communicate_interval == 0 || node_limit_reached())
    communicate();

  ++nodes_;

  if(ply_ >= Limits::max_ply)
    return evaluate();

  const int evaluation = evaluate();

  // fail-soft beta cutoff
  if(evaluation >= beta)
    return evaluation;

  int best_score = evaluation;
  if(evaluation > alpha)
    alpha = evaluation;

  MoveList moves_list;
  board_.generate_moves(moves_list, TypeMove::only_captures);
  sort_moves(moves_list);

  const int see_margin = engine_.search_config.quiescence_see_prune_margin;

  for(const int move : moves_list) {
    // skip clearly losing exchanges
    const int see = see_evaluate(board_, move);
    if(see < -see_margin && evaluation + see < alpha)
      continue;

    if(!make_move(move, TypeMove::only_captures))
      continue;

    const int score = -quiescence(-beta, -alpha);

    unmake_move();

    if(stopped())
      return 0;

    if(score > best_score)
      best_score = score;
    if(score > alpha) {
      alpha = score;
      if(score >= beta)
        return score;
    }
  }

  return best_score;
}

// History with gravity: an entry moves towards +-history_limit by a step that shrinks
// as it gets closer, so it stays bounded and below the killer move scores.
void Search::update_history(const int move, const int bonus) {
  int& entry = history_moves_[Move::piece_of(move)][Move::target_of(move)];
  entry += bonus - entry * std::abs(bonus) / history_limit;
}

int Search::score_capture(const int move, const int promotion_bonus, const bool see_order) {
  // en passant victims are not on the target square; they count as pawns
  const Pieces victim = board_.state.piece_on(Move::target_of(move), opponent(board_.state.side));
  const Pieces attacker = Move::piece_of(move);
  const int order = mvv_lva[attacker][victim == no_pieces ? P : victim] + promotion_bonus;

  // only a more valuable piece taking a less valuable one can lose material
  const bool may_lose = victim != no_pieces && Evaluation::piece_value[attacker] > Evaluation::piece_value[victim];
  if(see_order && may_lose && !promotion_bonus && see_evaluate(board_, move) < 0)
    return MoveOrder::losing_capture + order;
  return MoveOrder::capture + order;
}

int Search::score_move(const int move, const int hash_move, const bool see_order) {
  int promotion_bonus{ };
  if(Move::is_promotion(move))
    promotion_bonus = MoveOrder::promotion_bonus + Evaluation::piece_value[Move::promoted_of(move)];

  // checked before the hash move, though it scores below it; only the first match counts
  if(score_pv_ && pv_table_[0][ply_] == move) {
    score_pv_ = false;
    return MoveOrder::pv_move;
  }

  if(move == hash_move)
    return MoveOrder::hash_move;

  if(Move::is_capture(move))
    return score_capture(move, promotion_bonus, see_order);

  if(promotion_bonus > 0)
    return MoveOrder::quiet_promotion + promotion_bonus;
  if(killer_moves_[0][ply_] == move)
    return MoveOrder::first_killer;
  if(killer_moves_[1][ply_] == move)
    return MoveOrder::second_killer;
  return history_moves_[Move::piece_of(move)][Move::target_of(move)];
}

void Search::sort_moves(MoveList& moves_list, const int hash_move, const bool see_order) {
  std::array<int, Limits::max_moves> move_scores;
  const std::size_t count = moves_list.size();

  for(std::size_t i{ }; i < count; ++i)
    move_scores[i] = score_move(moves_list[i], hash_move, see_order);

  sort_by_score(std::span(moves_list.moves).first(count), std::span(move_scores).first(count));
}

void Search::enable_pv_scoring(const MoveList& moves_list) {
  follow_pv_ = false;

  for(const int move : moves_list) {
    if(pv_table_[0][ply_] == move) {
      score_pv_ = true;
      follow_pv_ = true;
    }
  }
}

void Search::RootMoves::sort() {
  const auto size = static_cast<std::size_t>(count);
  sort_by_score(std::span(moves).first(size), std::span(scores).first(size));
}

// Score of a root move from a fresh shallow search (it shares the hash table and
// move-ordering tables with the main search).
int Search::verify_root_candidate_score(const int move) {
  const bool saved_follow_pv = follow_pv_;
  const bool saved_score_pv = score_pv_;
  int score = -infinity;

  if(make_move(move)) {
    follow_pv_ = false;
    score_pv_ = false;
    score = -negamax(-infinity, infinity, 1);
    unmake_move();
  }

  follow_pv_ = saved_follow_pv;
  score_pv_ = saved_score_pv;

  return score;
}

bool Search::root_move_repeats_position(const int move) {
  bool repeats{ };

  if(make_move(move)) {
    repeats = board_.repetition_count() > 1;
    unmake_move();
  }

  return repeats;
}

// Weaker skill levels: avoids steering into a repetition when a non-repeating move is
// nearly as good.
int Search::select_non_repeating_root_move(const int best_move) {
  if(!root_move_repeats_position(best_move))
    return best_move;

  const int best_verified_score = verify_root_candidate_score(best_move);
  int fallback_move{ };
  int fallback_verified_score = -infinity;

  for(int index{ }; index < root_moves_.count; ++index) {
    const int candidate_move = root_moves_.moves[index];
    if(candidate_move == best_move || root_move_repeats_position(candidate_move))
      continue;

    const int verified_score = verify_root_candidate_score(candidate_move);
    if(verified_score > fallback_verified_score) {
      fallback_verified_score = verified_score;
      fallback_move = candidate_move;
    }
  }

  if(fallback_move != 0 && fallback_verified_score >= best_verified_score - engine_.search_config.anti_repeat_margin)
    return fallback_move;

  return best_move;
}

int Search::first_legal_move() {
  MoveList moves_list;
  board_.generate_moves(moves_list);
  sort_moves(moves_list);
  for(const int move : moves_list) {
    if(!make_move(move))
      continue;
    unmake_move();
    return move;
  }
  return 0;
}

int Search::select_root_move() {
  if(root_moves_.count == 0)
    return 0;

  root_moves_.sort();

  const SearchConfig& config = engine_.search_config;

  // Full strength plays what the search found: it scores repetitions as draws itself, and
  // a replacement chosen by a one-ply search gave up draws and dropped pieces.
  if(config.skill_level >= SearchConfig::max_skill)
    return root_moves_.moves[0];

  const int best_move = select_non_repeating_root_move(root_moves_.moves[0]);
  const bool in_opening = board_.repetition_index < config.opening_variety_plies;
  return in_opening ? select_varied_root_move(best_move) : best_move;
}

int Search::select_varied_root_move(const int best_move) {
  const SearchConfig& config = engine_.search_config;

  // the moves scoring within the margin of the best one, among the first candidates
  const int candidate_limit = std::min(config.weak_move_candidates, root_moves_.count);
  const int lowest_score = root_moves_.scores[0] - config.weak_move_margin_cp;
  int near_best_count{ 1 };
  while(near_best_count < candidate_limit && root_moves_.scores[near_best_count] >= lowest_score)
    ++near_best_count;

  if(near_best_count == 1)
    return best_move;

  // of those, the ones that hold up in a fresh search
  std::array<int, Limits::max_moves> candidates;
  int candidate_count{ 1 };
  candidates[0] = best_move;

  const int lowest_verified_score = verify_root_candidate_score(best_move) - config.tactical_margin;
  for(int index{ 1 }; index < near_best_count; ++index) {
    const int move = root_moves_.moves[index];
    if(verify_root_candidate_score(move) >= lowest_verified_score)
      candidates[candidate_count++] = move;
  }

  if(candidate_count == 1)
    return best_move;

  // every other candidate has one ticket in the draw, the best move skill_level + 1
  const auto tickets = static_cast<unsigned int>(candidate_count + config.skill_level);
  const int drawn = static_cast<int>(engine_.random.next_u32() % tickets);
  return drawn < candidate_count ? candidates[drawn] : best_move;
}

} // namespace maharajah
