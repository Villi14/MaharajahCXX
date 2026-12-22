#pragma once

#include "Board.h"

namespace maharajah {

class Perft {
  public:
  explicit Perft(Board& board)
      : board_(board) { }

  static std::int64_t get_time_ms();
  [[nodiscard]] u64 perft(int depth);
  // prints the nodes below each root move; returns their sum
  u64 perft_divide(int depth);
  void perft_test(int depth);

  private:
  [[nodiscard]] u64 perft_rec(int depth);
  Board& board_;
};

} // namespace maharajah
