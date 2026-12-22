#pragma once

#include "Constants.h"
#include "Move.h"

#include <array>
#include <cassert>

namespace maharajah {

struct MoveList {
  int count{ };
  // left uninitialized: only the first `count` are moves, and a node of the search
  // should not clear the rest
  std::array<Move, Limits::max_moves> moves;

  void clear() {
    count = 0;
  }

  void add(const Move move) {
    assert(count < Limits::max_moves);
    moves[count++] = move;
  }

  [[nodiscard]] std::size_t size() const {
    return count;
  }

  Move operator[](const std::size_t index) const {
    return moves[index];
  }

  Move& operator[](const std::size_t index) {
    return moves[index];
  }

  // the generated moves, for range-for
  [[nodiscard]] const Move* begin() const {
    return moves.data();
  }

  [[nodiscard]] const Move* end() const {
    return moves.data() + count;
  }
};

} // namespace maharajah
