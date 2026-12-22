#pragma once

#include "Board.h"

#include <array>
#include <cstdlib>

namespace maharajah {

// Building blocks of the start position generators (CustomSetup.h, TrainingSetup.h). They
// draw from std::rand, so the order of the draws is part of what a seed gives.
//
// Ranks are counted from the army's own side here: depth 0 is its home rank, depth 3 the
// farthest rank of its half.

// an army costs exactly this many points
inline constexpr int army_points{ 39 };
inline constexpr int army_ranks{ 4 };
// a side's own half has 31 squares beside the king
inline constexpr int max_army_men{ 31 };

// One number per kind of man, indexed by the white pieces P, N, B, R, Q, A, C, M.
using ArmyCounts = std::array<int, 8>;

inline constexpr ArmyCounts piece_points{ 1, 3, 3, 5, 9, 6, 8, 13 };

// every kind but the pawn
inline constexpr std::array<Pieces, 7> army_officers{ N, B, R, Q, A, C, M };
inline constexpr int cheapest_officer_points{ 3 };

// 0 .. count - 1
[[nodiscard]] inline int random_below(const int count) {
  return std::rand() % count;
}

// true once in `count` times
[[nodiscard]] inline bool one_in(const int count) {
  return random_below(count) == 0;
}

[[nodiscard]] inline Colors random_side() {
  return static_cast<Colors>(random_below(2));
}

// the free squares of the army's rank at `depth`
[[nodiscard]] u64 free_squares(const BoardState& state, Colors player, int depth);
// puts a man of the white kind `kind` on the board for `player`
void put_man(BoardState& state, Colors player, Pieces kind, Squares square);

// The board both armies are put on: the kings on e1 and e8, nothing else.
void set_up_kings(Board& board);
// Finishes a position whose men are placed: `side` moves first, every pawn is unmoved and
// an army promotes to the compound pieces only if it starts with one. False if the side to
// move is in check or has no move.
[[nodiscard]] bool start_game(Board& board, Colors side);

} // namespace maharajah
