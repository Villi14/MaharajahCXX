#pragma once

#include "Constants.h"
#include "MoveList.h"

#include <algorithm>
#include <array>
#include <span>

namespace maharajah {

// The best line the search has found, kept as a triangular table: row `ply` is the best
// line from that ply on. The next iteration follows it: as long as it is on the line, its
// moves are searched first.
class PrincipalVariation {
  public:
  // a node at `ply` begins: no line from there yet
  void start_node(const int ply) {
    ends_[ply] = ply;
  }

  // the best line from `ply` is now `move` followed by the best line of the child
  void update(const int ply, const Move move) {
    const auto& child = lines_[ply + 1];
    auto& line = lines_[ply];
    line[ply] = move;
    for(int next{ ply + 1 }; next < ends_[ply + 1]; ++next)
      line[next] = child[next];
    ends_[ply] = ends_[ply + 1];
  }

  // the best line from the root
  [[nodiscard]] std::span<const Move> line() const {
    return std::span(lines_[0]).first(static_cast<std::size_t>(ends_[0]));
  }

  // at the root of an iteration: whether to follow the line of the one before
  void follow(const bool following) {
    following_ = following;
  }

  // The line's move at `ply` if the search is still on the line and `moves` has it, else
  // no_move, and the search has left the line.
  Move followed_move(const int ply, const MoveList& moves) {
    if(!following_)
      return no_move;
    const Move move = lines_[0][ply];
    following_ = std::find(moves.begin(), moves.end(), move) != moves.end();
    return following_ ? move : no_move;
  }

  private:
  // one past the last ply of each row's line
  std::array<int, Limits::max_ply + 1> ends_{ };
  std::array<std::array<Move, Limits::max_ply + 1>, Limits::max_ply + 1> lines_{ };
  bool following_{ };
};

} // namespace maharajah
