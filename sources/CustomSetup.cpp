// The players' start positions. The training data's start positions are in TrainingSetup.cpp.

#include "../headers/CustomSetup.h"
#include "../headers/Army.h"
#include "../headers/Bitboard.h"

#include <cstdlib>
#include <vector>

namespace maharajah {

namespace {

// more men of a kind than this make further ones less likely
constexpr ArmyCounts preferred_counts{ 8, 2, 2, 2, 1, 1, 1, 1 };

// how well each kind suits a rank, by depth
constexpr std::array<std::array<int, army_ranks>, 8> placement_scores{ {
    { 2, 8, 16, 22 }, // pawn
    { 12, 16, 12, 7 }, // knight
    { 12, 15, 11, 6 }, // bishop
    { 18, 11, 5, 2 }, // rook
    { 17, 9, 3, 1 }, // queen
    { 15, 11, 6, 2 }, // archbishop
    { 16, 10, 4, 1 }, // chancellor
    { 14, 8, 2, 1 }, // maharajah
} };

constexpr int max_attempts{ 5000 };

// An army while it is bought and placed man by man, always on the nearest rank with room.
struct ArmyInProgress {
  ArmyCounts counts{ };
  int points_left{ army_points };
  // pawns this army wants before it spends anything past its home rank
  int pawn_target{ };
  // the rank being filled, and the free squares on it and in the whole half
  int depth{ };
  u64 rank_squares{ };
  int free_in_half{ };

  // moves on to the nearest rank with room; false if the half is full
  bool find_open_rank(const BoardState& state, const Colors player) {
    rank_squares = 0;
    free_in_half = 0;
    for(int each{ army_ranks - 1 }; each >= 0; --each) {
      const u64 squares = free_squares(state, player, each);
      free_in_half += count_bits(squares);
      if(squares) {
        depth = each;
        rank_squares = squares;
      }
    }
    return rank_squares != 0;
  }

  // The points are spent home rank first, and a piece there outscores a pawn by roughly
  // eight to one, so without a reserve all of them burn on the back rank and the army
  // starts nearly pawnless. Two rules keep a pawn wall:
  //   - on the home rank a piece may be bought only while the points left still cover the
  //     pawns this army still wants plus the cheapest piece for every home square still
  //     empty;
  //   - past the home rank only pawns are bought until the army holds `pawn_target`.
  // Pawns are always allowed, so there is always something to buy.
  [[nodiscard]] bool may_buy(const Pieces kind) const {
    const int points_after = points_left - piece_points[kind];

    // the man must be affordable, and the points left must fit the free squares
    if(points_after < 0 || points_after > free_in_half - 1)
      return false;

    if(kind == P)
      return true;

    if(depth == 0) {
      const int pawns_wanted = std::max(pawn_target - counts[P], 0);
      return points_after >= pawns_wanted + cheapest_officer_points * (count_bits(rank_squares) - 1);
    }

    return counts[P] >= pawn_target;
  }

  // the weight of `kind` on `file` of the current rank in the draw, at least 1
  [[nodiscard]] int score(const Pieces kind, const int file) const {
    const int points_after = points_left - piece_points[kind];
    int score = placement_scores[kind][depth];

    if(counts[kind] >= preferred_counts[kind])
      score -= 8 * (counts[kind] - preferred_counts[kind] + 1);

    if(depth == 0 && file != 4)
      score += 2;

    // these like the centre
    if(kind == N || kind == B || kind == A)
      score += 3 - std::abs(3 - file);

    // fill the last squares with pawns
    if(kind == P && free_in_half <= 6)
      score += 4;

    // spend the points exactly; 1 or 2 left over buy only pawns
    if(points_after == 0)
      score += 10;
    else if(points_after < 3 && kind != P)
      score -= 5;

    return std::max(score, 1);
  }
};

struct Purchase {
  Pieces kind;
  Squares square;
  int score;
};

// every man the army may buy now, on every free square of its current rank
std::vector<Purchase> possible_purchases(const ArmyInProgress& army) {
  std::vector<Purchase> purchases;
  for(u64 squares = army.rank_squares; squares;) {
    const Squares square = pop_ls1b(squares);
    for(Pieces kind{ P }; kind <= M; ++kind) {
      if(army.may_buy(kind))
        purchases.push_back({ kind, square, army.score(kind, square % BoardGeometry::files) });
    }
  }
  return purchases;
}

// one of `purchases` (not empty), each as likely as its score says
Purchase draw_purchase(const std::vector<Purchase>& purchases) {
  int total{ };
  for(const Purchase& purchase : purchases)
    total += purchase.score;

  int roll = random_below(total);
  for(const Purchase& purchase : purchases) {
    if(roll < purchase.score)
      return purchase;
    roll -= purchase.score;
  }
  return purchases.back();
}

} // namespace

bool add_players_army(BoardState& state, const Colors player) {
  ArmyInProgress army;
  army.pawn_target = 5 + random_below(4);

  while(army.points_left > 0) {
    if(!army.find_open_rank(state, player))
      return false;

    const std::vector<Purchase> purchases = possible_purchases(army);
    if(purchases.empty())
      return false;

    const Purchase bought = draw_purchase(purchases);
    state.put_piece(colored(bought.kind, player), bought.square);
    ++army.counts[bought.kind];
    army.points_left -= piece_points[bought.kind];
  }

  // a custom army gives up castling; without a compound piece it would also promote to
  // Q, R, B, N only and carry that handicap for nothing, so reject it and draw again
  return state.has_compound_pieces(player);
}

bool generate_custom_position(Board& board, const int side_to_move, const unsigned int seed) {
  std::srand(seed);

  const bool side_given = side_to_move == white || side_to_move == black;
  const Colors side = side_given ? static_cast<Colors>(side_to_move) : random_side();

  for(int attempt{ }; attempt < max_attempts; ++attempt) {
    set_up_kings(board);
    if(add_players_army(board.state, white) && add_players_army(board.state, black) && start_game(board, side))
      return true;
  }

  return false;
}

std::string custom_position_fen(const Board& board) {
  return board.to_fen();
}

} // namespace maharajah
