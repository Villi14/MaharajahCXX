#pragma once

#include "Constants.h"
#include "Move.h"

#include <array>
#include <cstdlib>
#include <span>

namespace maharajah {

// What the search remembers of the quiet moves that caused beta cutoffs, to try them
// earlier elsewhere: the last two at each ply (killer moves), and a score for every piece
// and target square (history).
class MoveHistory {
  public:
  // scores stay within +-limit
  static constexpr int limit{ 7000 };

  // The quiet `move` caused a cutoff at `ply`: it becomes the first killer and gains
  // `bonus`; the quiet moves searched before it lose as much.
  void reward_cutoff(const int ply, const Move move, const int bonus, const std::span<const Move> failed_moves) {
    second_killers_[ply] = first_killers_[ply];
    first_killers_[ply] = move;

    add(move, bonus);
    for(const Move failed_move : failed_moves)
      add(failed_move, -bonus);
  }

  [[nodiscard]] bool is_first_killer(const int ply, const Move move) const {
    return first_killers_[ply] == move;
  }

  [[nodiscard]] bool is_second_killer(const int ply, const Move move) const {
    return second_killers_[ply] == move;
  }

  [[nodiscard]] int score(const Move move) const {
    return scores_[move.piece()][move.target()];
  }

  private:
  // History with gravity: a score moves towards +-limit by a step that shrinks as it gets
  // closer, so it stays bounded.
  void add(const Move move, const int bonus) {
    int& score = scores_[move.piece()][move.target()];
    score += bonus - score * std::abs(bonus) / limit;
  }

  std::array<Move, Limits::max_ply + 1> first_killers_{ };
  std::array<Move, Limits::max_ply + 1> second_killers_{ };
  std::array<std::array<int, BoardGeometry::squares>, PieceCount::all> scores_{ };
};

} // namespace maharajah
