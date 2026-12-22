#include "../headers/Move.h"
#include "gtest/gtest.h"

#include <type_traits>

using namespace std;
using namespace maharajah;

namespace {

struct Flags {
  bool capture{ };
  bool double_push{ };
  bool en_passant{ };
  bool castling{ };
};

void expect_move(const Move move, const Squares source, const Squares target, const Pieces piece, const Pieces promoted, const Flags flags) {
  EXPECT_EQ(move.source(), source);
  EXPECT_EQ(move.target(), target);
  EXPECT_EQ(move.piece(), piece);
  EXPECT_EQ(move.promoted(), promoted);
  EXPECT_EQ(move.is_promotion(), promoted != no_pieces);
  EXPECT_EQ(move.is_capture(), flags.capture);
  EXPECT_EQ(move.is_double_push(), flags.double_push);
  EXPECT_EQ(move.is_en_passant(), flags.en_passant);
  EXPECT_EQ(move.is_castling(), flags.castling);
  EXPECT_TRUE(move);
  EXPECT_EQ(Move::from_bits(move.bits()), move);
}

} // namespace

TEST(move_test, every_kind_of_move_keeps_its_parts) {
  expect_move(Move::quiet_move(g1, f3, N), g1, f3, N, no_pieces, { });
  expect_move(Move::capture_move(d8, d1, q), d8, d1, q, no_pieces, { .capture = true });
  expect_move(Move::double_push_move(e2, e4, P), e2, e4, P, no_pieces, { .double_push = true });
  expect_move(Move::en_passant_move(d4, e3, p), d4, e3, p, no_pieces, { .capture = true, .en_passant = true });
  expect_move(Move::castling_move(e8, h8, k), e8, h8, k, no_pieces, { .castling = true });
  expect_move(Move::promotion_move(a7, a8, P, M, false), a7, a8, P, M, { });
  expect_move(Move::promotion_move(h2, g1, p, m, true), h2, g1, p, m, { .capture = true });
}

TEST(move_test, every_square_and_piece_fits) {
  for(int square{ }; square < 64; ++square) {
    const Squares source = to_square(square);
    const Squares target = to_square(63 - square);
    for(Pieces piece{ P }; piece <= k; ++piece) {
      expect_move(Move::capture_move(source, target, piece), source, target, piece, no_pieces, { .capture = true });
      expect_move(Move::promotion_move(source, target, P, piece, false), source, target, P, piece, { });
    }
  }
}

// the hash table stores the bits, 26 of them
TEST(move_test, bit_layout) {
  constexpr int without_promotion = no_pieces << 17;
  EXPECT_EQ(Move::promotion_move(a8, a8, P, P, false).bits(), 0);
  EXPECT_EQ(Move::promotion_move(h1, a8, P, P, false).bits(), 0x3f);
  EXPECT_EQ(Move::promotion_move(a8, h1, P, P, false).bits(), 0xfc0);
  EXPECT_EQ(Move::promotion_move(a8, a8, k, P, false).bits(), 0x11000);
  EXPECT_EQ(Move::promotion_move(a8, a8, P, q, false).bits(), 0x1a0000);
  EXPECT_EQ(Move::promotion_move(a8, a8, P, P, true).bits(), 0x400000);
  EXPECT_EQ(Move::double_push_move(a8, a8, P).bits(), 0x800000 | without_promotion);
  EXPECT_EQ(Move::en_passant_move(a8, a8, P).bits(), 0x1400000 | without_promotion);
  EXPECT_EQ(Move::castling_move(a8, a8, P).bits(), 0x2000000 | without_promotion);
}

TEST(move_test, no_move_is_false_and_equals_no_real_move) {
  EXPECT_FALSE(no_move);
  EXPECT_EQ(Move{ }, no_move);
  EXPECT_NE(Move::quiet_move(a8, a8, P), no_move);
  // a move list must not pay for clearing its moves
  EXPECT_TRUE(is_trivially_default_constructible_v<Move>);
}
