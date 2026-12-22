#pragma once

#include "BoardState.h"
#include "Constants.h"

namespace maharajah {

// xorshift32 generator. Hash keys and the skill-level move choice both draw from
// it, in the same order as MaharajahC, so the keys
// of pieces, castling, en passant and side are the same in both engines.
struct Random {
  static constexpr unsigned int seed{ 1804289383 };

  unsigned int state{ seed };

  // a nonzero seed from the system's entropy source (Engine.cpp)
  static unsigned int entropy_seed();

  unsigned int next_u32() {
    unsigned int number = state;
    number ^= number << 0xD;
    number ^= number >> 0x11;
    number ^= number << 0x5;
    state = number;
    return number;
  }

  u64 next_u64() {
    const u64 n1 = static_cast<u64>(next_u32()) & 0xFFFF;
    const u64 n2 = static_cast<u64>(next_u32()) & 0xFFFF;
    const u64 n3 = static_cast<u64>(next_u32()) & 0xFFFF;
    const u64 n4 = static_cast<u64>(next_u32()) & 0xFFFF;
    return n1 | (n2 << 0x10) | (n3 << 0x20) | (n4 << 0x30);
  }
};

struct ZobristKeys {
  std::array<std::array<u64, BoardGeometry::squares>, PieceCount::all> piece{ };
  std::array<u64, BoardGeometry::squares> en_passant{ };
  std::array<u64, 16> castle{ };
  u64 side{ };
  // pawns that may still double-step (after the keys above, which stay MaharajahC's)
  std::array<u64, BoardGeometry::squares> pawn_unmoved{ };

  [[nodiscard]] static const ZobristKeys& get();
};

// The en passant part of the hash key: 0 unless a pawn of the side to move attacks the en
// passant square. Without one the position is the same as without the square, and has to
// count as its repetition.
[[nodiscard]] u64 en_passant_key(const BoardState& state);
[[nodiscard]] u64 generate_hash_key(const BoardState& state);

} // namespace maharajah
