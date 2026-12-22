// Start positions for the network's training data; what each kind holds is described in
// TrainingSetup.h.

#include "../headers/TrainingSetup.h"
#include "../headers/Army.h"
#include "../headers/Bitboard.h"
#include "../headers/CustomSetup.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace maharajah {

namespace {

constexpr int max_attempts{ 5000 };

// --- placing an army ------------------------------------------------------

enum class PlacementOrder { pieces_first, shuffled, pawns_first };

// pieces behind the pawns 11 times in 20, all mixed 5, pawns on the home rank 4
PlacementOrder random_order() {
  const int roll = random_below(20);
  return roll < 11 ? PlacementOrder::pieces_first : roll < 16 ? PlacementOrder::shuffled : PlacementOrder::pawns_first;
}

int count_men(const ArmyCounts& counts) {
  return std::accumulate(counts.begin(), counts.end(), 0);
}

void shuffle(std::vector<Pieces>& men) {
  for(int last = static_cast<int>(men.size()) - 1; last > 0; --last)
    std::swap(men[static_cast<std::size_t>(last)], men[static_cast<std::size_t>(random_below(last + 1))]);
}

// the army's men in the order they are placed
std::vector<Pieces> line_up(const ArmyCounts& counts, const PlacementOrder order) {
  std::vector<Pieces> men;
  for(const Pieces kind : army_officers)
    men.insert(men.end(), static_cast<std::size_t>(counts[kind]), kind);
  shuffle(men);

  const auto pawns_at = order == PlacementOrder::pawns_first ? men.begin() : men.end();
  men.insert(pawns_at, static_cast<std::size_t>(counts[P]), P);
  if(order == PlacementOrder::shuffled)
    shuffle(men);
  return men;
}

// a random free square of the nearest rank with room, no_square if the half is full
Squares random_nearest_square(const BoardState& state, const Colors player) {
  for(int depth{ }; depth < army_ranks; ++depth) {
    u64 squares = free_squares(state, player, depth);
    if(!squares)
      continue;
    for(int skip = random_below(count_bits(squares)); skip > 0; --skip)
      pop_ls1b(squares);
    return pop_ls1b(squares);
  }
  return no_square;
}

// The players' placement rule (docs/ui/game_rules.md section 6): ranks are filled from
// the home rank outward, a farther rank only once the nearer ones are full. The men go
// in `order`, each to a random free file of the nearest rank with room.
bool place_army(BoardState& state, const Colors player, const ArmyCounts& counts, const PlacementOrder order) {
  for(const Pieces kind : line_up(counts, order)) {
    const Squares square = random_nearest_square(state, player);
    if(square == no_square)
      return false;
    state.put_piece(colored(kind, player), square);
  }
  return true;
}

// --- choosing an army -----------------------------------------------------

// An army while it is chosen: `pawns` pawns first, the rest of the points for pieces.
struct ArmyDraft {
  ArmyCounts counts{ };
  int points_left{ army_points };

  explicit ArmyDraft(const int pawns) {
    counts[P] = pawns;
    points_left -= pawns;
  }

  [[nodiscard]] bool affords(const Pieces kind) const {
    return piece_points[kind] <= points_left;
  }

  [[nodiscard]] bool affords_any_piece() const {
    return points_left >= cheapest_officer_points;
  }

  void add(const Pieces kind) {
    ++counts[kind];
    points_left -= piece_points[kind];
  }

  // the 1-2 points no piece fits become pawns
  void spend_rest_on_pawns() {
    counts[P] += points_left;
    points_left = 0;
  }
};

Pieces random_officer() {
  return army_officers[static_cast<std::size_t>(random_below(static_cast<int>(army_officers.size())))];
}

// one of the pieces the draft affords (at least one), each equally likely
Pieces random_affordable_officer(const ArmyDraft& draft) {
  std::vector<Pieces> affordable;
  std::ranges::copy_if(army_officers, std::back_inserter(affordable), [&](const Pieces kind) { return draft.affords(kind); });
  return affordable[static_cast<std::size_t>(random_below(static_cast<int>(affordable.size())))];
}

// half the armies draw 0-27 pawns evenly, a quarter 0-4, a quarter 16-27
int wide_pawn_count() {
  switch(random_below(4)) {
  case 0:
    return random_below(5);
  case 1:
    return 16 + random_below(12);
  default:
    return random_below(28);
  }
}

// An army of any shape: the pawn count first, then pieces until the points are spent,
// half the time with one favourite piece type taken on four draws of five while it
// fits (knight swarms, several queens).
bool add_wide_army(BoardState& state, const Colors player) {
  ArmyDraft draft{ wide_pawn_count() };
  const Pieces favourite = one_in(2) ? random_officer() : no_pieces;

  while(draft.affords_any_piece()) {
    const bool take_favourite = favourite != no_pieces && draft.affords(favourite) && !one_in(5);
    draft.add(take_favourite ? favourite : random_affordable_officer(draft));
  }
  draft.spend_rest_on_pawns();

  return count_men(draft.counts) <= max_army_men && place_army(state, player, draft.counts, random_order());
}

// The one or two piece types of a wall army's swarm: knights 35 %, bishops 35 %, knights
// and bishops 15 %, rooks 10 %, queens 5 %.
std::array<Pieces, 2> random_swarm() {
  const int roll = random_below(20);
  if(roll < 7)
    return { N, N };
  if(roll < 14)
    return { B, B };
  if(roll < 17)
    return { N, B };
  if(roll < 19)
    return { R, R };
  return { Q, Q };
}

// A pawn wall with a swarm of one piece type behind it: 1-3 solid pawn ranks (8-27 pawns)
// and the rest of the points on the swarm. Pieces take the home rank, the pawns fill the
// rest of it and the ranks in front rank by rank (the players' rule).
bool add_wall_army(BoardState& state, const Colors player) {
  const int full_ranks = 1 + random_below(3);
  ArmyDraft draft{ std::min(8 * full_ranks + random_below(8), 27) };
  const std::array<Pieces, 2> swarm = random_swarm();

  while(draft.affords_any_piece()) {
    Pieces kind = swarm[static_cast<std::size_t>(random_below(2))];
    // one piece in six is another type, so a swarm is not always pure
    if(one_in(6))
      kind = random_officer();
    // too expensive: the swarm's own type, or a knight. A mixed swarm's two cost the same.
    if(!draft.affords(kind))
      kind = draft.affords(swarm[0]) ? swarm[0] : N;
    draft.add(kind);
  }
  draft.spend_rest_on_pawns();

  return count_men(draft.counts) <= max_army_men && place_army(state, player, draft.counts, PlacementOrder::pieces_first);
}

// appends every army that completes `counts` with pieces from army_officers[officer] on
// and pawns for the rest of the points
void append_armies(std::vector<ArmyCounts>& armies, ArmyCounts counts, const std::size_t officer, const int points_left) {
  if(officer == army_officers.size()) {
    counts[P] = points_left;
    if(count_men(counts) <= max_army_men)
      armies.push_back(counts);
    return;
  }

  const Pieces kind = army_officers[officer];
  for(int copies{ }; copies * piece_points[kind] <= points_left; ++copies) {
    counts[kind] = copies;
    append_armies(armies, counts, officer + 1, points_left - copies * piece_points[kind]);
  }
}

// Every army a player can build: 39 points, at most 31 men besides the king. 2580 of
// them, 313 without pawns; the most copies are 13 knights or bishops, 7 rooks, 6
// archbishops, 4 chancellors, 4 queens, 3 maharajahs.
const std::vector<ArmyCounts>& all_armies() {
  static const std::vector<ArmyCounts> armies = [] {
    std::vector<ArmyCounts> list;
    append_armies(list, ArmyCounts{ }, 0, army_points);
    return list;
  }();
  return armies;
}

// Half the time any of the 2580 armies, evenly. Otherwise one type (pawns or a piece)
// and a number of it, both even, then an army with that number: 3 maharajahs or 4
// queens are single armies among 2580 and come up as often as 1 maharajah. A piece
// type takes 1 or more copies; pawns take any number, 0 included.
const ArmyCounts& random_army() {
  const std::vector<ArmyCounts>& armies = all_armies();
  if(one_in(2))
    return armies[static_cast<std::size_t>(random_below(static_cast<int>(armies.size())))];

  const auto kind = static_cast<std::size_t>(random_below(static_cast<int>(piece_points.size())));
  const auto copies_in = [kind](const ArmyCounts& army) { return army[kind]; };

  // pawn numbers 0..most all occur; so does every piece number up to its maximum
  const int least = kind == P ? 0 : 1;
  const int most = std::ranges::max(armies, { }, copies_in)[kind];
  const int copies = least + random_below(most - least + 1);

  int skip = random_below(static_cast<int>(std::ranges::count(armies, copies, copies_in)));
  return *std::ranges::find_if(armies, [&](const ArmyCounts& army) { return army[kind] == copies && skip-- == 0; });
}

// any army a player can build, placed by the players' rule in a random order
bool add_any_army(BoardState& state, const Colors player) {
  const ArmyCounts& counts = random_army();
  return place_army(state, player, counts, random_order());
}

// a quarter a players' army, the rest any shape
bool add_unbalanced_army(BoardState& state, const Colors player) {
  return one_in(4) ? add_players_army(state, player) : add_wide_army(state, player);
}

// The variant army of the balanced starts (any, mixed): any of the 2580 armies half the
// time, a pawn wall with a swarm a fifth, a wide army and a players' army the rest, so
// every army comes up and the shapes players really build come up more often.
bool add_balanced_army(BoardState& state, const Colors player) {
  const int roll = random_below(20);
  if(roll < 10)
    return add_any_army(state, player);
  if(roll < 14)
    return add_wall_army(state, player);
  return roll < 17 ? add_wide_army(state, player) : add_players_army(state, player);
}

// a balanced army drawn again until it holds a compound piece, or until it holds none
bool add_balanced_army_with(BoardState& state, const Colors player, const bool compound_pieces) {
  const BoardState before = state;
  for(int attempt{ }; attempt < max_attempts; ++attempt) {
    state = before;
    if(add_balanced_army(state, player) && state.has_compound_pieces(player) == compound_pieces)
      return true;
  }
  return false;
}

// A variant army of Q, R, B, N and pawns only. Drawn per side, so that a mirror image is
// as likely as in the `any` starts. (A players' army always holds a compound piece, so
// those never come up.)
bool add_classic_army(BoardState& state, const Colors player) {
  return add_balanced_army_with(state, player, false);
}

// without a compound piece the game would belong to the starts with classic armies
bool add_compound_army(BoardState& state, const Colors player) {
  return add_balanced_army_with(state, player, true);
}

// the orthodox army around the king on e1 / e8, with both castling rights
void add_orthodox_army(BoardState& state, const Colors player) {
  constexpr std::array<Pieces, 8> home_rank{ R, N, B, Q, K, B, N, R };
  const int home = player == white ? a1 : a8;
  const int pawns = player == white ? a2 : a7;
  for(int file{ }; file < BoardGeometry::files; ++file) {
    if(home_rank[static_cast<std::size_t>(file)] != K)
      state.put_piece(colored(home_rank[static_cast<std::size_t>(file)], player), to_square(home + file));
    state.put_piece(colored(P, player), to_square(pawns + file));
  }
  state.castle = player == white ? (wk | wq) : (bk | bq);
}

// the same army for the other side, mirrored across the middle of the board
void add_mirror_image(BoardState& state, const Colors from) {
  for(Pieces kind{ P }; kind <= M; ++kind) {
    for(u64 men = state.bitboards[colored(kind, from)]; men;)
      state.put_piece(colored(kind, opponent(from)), to_square(pop_ls1b(men) ^ a1));
  }
}

// One of the 960 Chess960 home ranks, each equally likely: a bishop on each colour, the
// queen and the knights on any free squares, then rook, king, rook from left to right.
std::string random_chess960_rank() {
  std::string rank(8, ' ');
  rank[static_cast<std::size_t>(random_below(4) * 2)] = 'b';
  rank[static_cast<std::size_t>(random_below(4) * 2 + 1)] = 'b';
  // the piece goes to the nth free square
  const auto place = [&](const char piece, int nth) {
    for(char& square : rank) {
      if(square == ' ' && nth-- == 0) {
        square = piece;
        return;
      }
    }
  };
  place('q', random_below(6));
  place('n', random_below(5));
  place('n', random_below(4));
  for(const char piece : { 'r', 'k', 'r' })
    place(piece, 0);
  return rank;
}

std::string upper_case(std::string rank) {
  for(char& piece : rank)
    piece = static_cast<char>(piece - 'a' + 'A');
  return rank;
}

// --- the kinds of game ----------------------------------------------------
// Each adds both armies to a board with only the kings; false if a draw failed, and the
// next attempt starts afresh.

using AddArmy = bool (*)(BoardState&, Colors);

// two armies of one kind, or one and its mirror image (equal armies) a quarter of the time
bool add_equal_kinds(BoardState& state, const AddArmy add_army) {
  if(!add_army(state, white))
    return false;
  if(!one_in(4))
    return add_army(state, black);
  add_mirror_image(state, white);
  return true;
}

// a wall army against the orthodox army, another wall army (closed positions) or a
// variant army of any kind, a third each
bool add_wall_game(BoardState& state) {
  const Colors wall_side = random_side();
  const Colors other = opponent(wall_side);
  if(!add_wall_army(state, wall_side))
    return false;

  switch(random_below(3)) {
  case 0:
    add_orthodox_army(state, other);
    return true;
  case 1:
    return add_wall_army(state, other);
  default:
    return add_unbalanced_army(state, other);
  }
}

bool add_orthodox_game(BoardState& state, const AddArmy add_army) {
  const Colors orthodox = random_side();
  add_orthodox_army(state, orthodox);
  return add_army(state, opponent(orthodox));
}

bool add_variant_classic_game(BoardState& state) {
  const Colors compound = random_side();
  return add_compound_army(state, compound) && add_classic_army(state, opponent(compound));
}

// the orthodox army comes by FEN, which also sets the castling squares of its home rank
bool add_chess960_mixed_game(Board& board) {
  const Colors orthodox = random_side();
  const std::string rank = random_chess960_rank();
  const std::string fen = orthodox == white ? "4k3/8/8/8/8/8/PPPPPPPP/" + upper_case(rank) + " w KQ - 0 1" : rank + "/pppppppp/8/8/8/8/8/4K3 w kq - 0 1";
  return board.parse_fen(fen) && add_compound_army(board.state, opponent(orthodox));
}

bool add_armies(Board& board, const TrainingStart start) {
  BoardState& state = board.state;
  switch(start) {
  case TrainingStart::any:
    return add_equal_kinds(state, add_balanced_army);
  case TrainingStart::classic:
    return add_equal_kinds(state, add_classic_army);
  case TrainingStart::wide:
    return add_unbalanced_army(state, white) && add_unbalanced_army(state, black);
  case TrainingStart::wall:
    return add_wall_game(state);
  case TrainingStart::mixed:
    return add_orthodox_game(state, add_balanced_army);
  case TrainingStart::classic_mixed:
    return add_orthodox_game(state, add_classic_army);
  case TrainingStart::variant_classic:
    return add_variant_classic_game(state);
  case TrainingStart::chess960_mixed:
    return add_chess960_mixed_game(board);
  case TrainingStart::chess960:
    break; // a whole position by FEN, see set_up_chess960
  }
  return false;
}

bool set_up_chess960(Board& board) {
  const std::string rank = random_chess960_rank();
  return board.parse_fen(rank + "/pppppppp/8/8/8/8/PPPPPPPP/" + upper_case(rank) + " w KQkq - 0 1").has_value();
}

} // namespace

bool generate_training_position(Board& board, const TrainingStart start, const unsigned int seed) {
  std::srand(seed);

  if(start == TrainingStart::chess960)
    return set_up_chess960(board);

  for(int attempt{ }; attempt < max_attempts; ++attempt) {
    set_up_kings(board);
    if(add_armies(board, start) && start_game(board, random_side()))
      return true;
  }

  return false;
}

} // namespace maharajah
