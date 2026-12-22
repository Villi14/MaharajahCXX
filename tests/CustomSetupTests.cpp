// Generated-army constraints, ported from MaharajahC's custom_setup_smoke.c.

#include "../headers/Bitboard.h"
#include "../headers/CustomSetup.h"
#include "../headers/Engine.h"
#include "../headers/Move.h"
#include "../headers/TrainingSetup.h"
#include "gtest/gtest.h"

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <utility>

using namespace std;
using namespace maharajah;

namespace {

// The budget and piece costs published in docs/ui/game_rules.md section 5. Kept
// here on purpose rather than read from the generator, so a silent edit of the
// generator's table fails this test.
constexpr int army_budget{ 39 };
constexpr array<pair<Pieces, int>, 8> white_piece_costs{ {
    { P, 1 },
    { N, 3 },
    { B, 3 },
    { R, 5 },
    { Q, 9 },
    { A, 6 },
    { C, 8 },
    { M, 13 },
} };
constexpr int minimum_pawns{ 4 };

int count(const Board& board, const Pieces white_piece, const Colors side) {
  return count_bits(board.state.bitboards[white_piece + (side == white ? 0 : PieceCount::per_side)]);
}

int army_weight(const Board& board, const Colors side) {
  int weight{ };
  for(const auto& [piece, cost] : white_piece_costs)
    weight += count(board, piece, side) * cost;
  return weight;
}

} // namespace

// Armies used to be spent almost entirely on the home rank (0.9 pawns on average,
// 41% without any). Every army now needs a pawn wall and, since the position is
// variant on both sides, at least one compound piece.
TEST(custom_setup_test, generated_armies_spend_the_budget_with_a_pawn_wall_and_a_compound_piece) {
  Engine engine;
  Board& board = engine.board;
  for(unsigned int seed{ 1 }; seed <= 200U; ++seed) {
    ASSERT_TRUE(generate_custom_position(board, white, seed)) << "seed " << seed;

    for(const Colors side : { white, black }) {
      SCOPED_TRACE(testing::Message() << "seed " << seed << (side == white ? " white" : " black"));
      EXPECT_EQ(count(board, K, side), 1);
      EXPECT_EQ(army_weight(board, side), army_budget);
      EXPECT_GE(count(board, P, side), minimum_pawns);
      EXPECT_GE(count(board, A, side) + count(board, C, side) + count(board, M, side), 1);
    }
  }
}

namespace {

// a custom army never castles; the orthodox army starts with both rights
bool is_variant_army(const Board& board, const Colors side) {
  return !(board.state.castle & (side == white ? (wk | wq) : (bk | bq)));
}

// every piece of `side` stands on its own half (white ranks 1-4, black ranks 5-8)
bool army_on_own_half(const Board& board, const Colors side) {
  u64 own_half{ };
  for(int square{ }; square < 64; ++square) {
    const bool white_half = square / 8 >= 4;
    if(white_half == (side == white))
      set_bit(own_half, to_square(square));
  }
  return (board.state.occupancies[side] & ~own_half) == zero;
}

bool is_orthodox_army(const Board& board, const Colors side) {
  const array<pair<Pieces, int>, 6> orthodox{ { { P, 8 }, { N, 2 }, { B, 2 }, { R, 2 }, { Q, 1 }, { K, 1 } } };
  for(const auto& [piece, number] : orthodox) {
    if(count(board, piece, side) != number)
      return false;
  }
  return count(board, A, side) + count(board, C, side) + count(board, M, side) == 0;
}

} // namespace

// The players' generator draws one shape of army, so the training data had no pawn
// swarms, no knight armies, no armies without a compound piece and no orthodox army
// against a variant one. The training starts cover them, and stay valid 39-point armies.
TEST(custom_setup_test, wide_training_armies_cover_the_shapes_players_build) {
  Engine engine;
  Board& board = engine.board;
  int swarms{ }, nearly_pawnless{ }, without_compound{ }, knight_armies{ }, several_queens{ };
  constexpr unsigned int positions{ 400 };

  for(unsigned int seed{ 1 }; seed <= positions; ++seed) {
    ASSERT_TRUE(generate_training_position(board, TrainingStart::wide, seed)) << "seed " << seed;
    const string fen = board.to_fen();
    Board reparsed;
    ASSERT_TRUE(reparsed.parse_fen(fen)) << fen;
    EXPECT_EQ(reparsed.to_fen(), fen);

    for(const Colors side : { white, black }) {
      SCOPED_TRACE(testing::Message() << fen << (side == white ? " white" : " black"));
      EXPECT_TRUE(is_variant_army(board, side));
      EXPECT_EQ(count(board, K, side), 1);
      EXPECT_EQ(army_weight(board, side), army_budget);
      EXPECT_TRUE(army_on_own_half(board, side));

      const int pawns = count(board, P, side);
      swarms += pawns >= 20;
      nearly_pawnless += pawns <= 2;
      without_compound += count(board, A, side) + count(board, C, side) + count(board, M, side) == 0;
      knight_armies += count(board, N, side) >= 5;
      several_queens += count(board, Q, side) >= 2;
    }
  }

  // 800 armies. std::rand differs between C libraries (glibc drew 66 nearly pawnless
  // armies where macOS drew 82), so the floors sit about five standard deviations under
  // the means of 40000 seeds: swarms 216, nearly pawnless 85, without compound 165,
  // knight armies 30, several queens 56.
  EXPECT_GE(swarms, 80);
  EXPECT_GE(nearly_pawnless, 40);
  EXPECT_GE(without_compound, 80);
  EXPECT_GE(knight_armies, 8);
  EXPECT_GE(several_queens, 20);
}

TEST(custom_setup_test, mixed_training_starts_put_the_orthodox_army_against_a_variant_one) {
  Engine engine;
  Board& board = engine.board;
  int orthodox_white{ }, orthodox_black{ };
  constexpr unsigned int positions{ 200 };

  for(unsigned int seed{ 1 }; seed <= positions; ++seed) {
    ASSERT_TRUE(generate_training_position(board, TrainingStart::mixed, seed)) << "seed " << seed;
    const string fen = board.to_fen();
    SCOPED_TRACE(fen);
    Board reparsed;
    ASSERT_TRUE(reparsed.parse_fen(fen));
    EXPECT_EQ(reparsed.to_fen(), fen);

    const Colors orthodox = is_variant_army(board, white) ? black : white;
    const Colors variant = orthodox == white ? black : white;
    (orthodox == white ? orthodox_white : orthodox_black) += 1;

    EXPECT_FALSE(is_variant_army(board, orthodox));
    EXPECT_TRUE(is_variant_army(board, variant));
    EXPECT_TRUE(is_orthodox_army(board, orthodox));
    EXPECT_EQ(army_weight(board, variant), army_budget);
    EXPECT_TRUE(army_on_own_half(board, variant));
    // only the orthodox side castles, both ways
    EXPECT_EQ(reparsed.state.castle, orthodox == white ? (wk | wq) : (bk | bq));
    // every pawn is unmoved; the variant army promotes to M, C, A only if it holds one
    EXPECT_EQ(reparsed.state.pawn_unmoved, board.state.bitboards[P] | board.state.bitboards[p]);
    EXPECT_FALSE(reparsed.state.compound_promotion[orthodox]);
    EXPECT_EQ(reparsed.state.compound_promotion[variant], board.state.has_compound_pieces(variant));
  }

  EXPECT_GE(orthodox_white, 60);
  EXPECT_GE(orthodox_black, 60);
}

// Neither the players' generator nor the wide armies put a pawn wall and a swarm of one
// minor piece type into the same army often. The wall starts do, against the orthodox
// army, another wall (closed positions) or any variant army.
TEST(custom_setup_test, wall_training_starts_put_a_swarm_behind_a_pawn_wall) {
  Engine engine;
  Board& board = engine.board;
  int walls{ }, minor_swarms_behind_walls{ }, against_orthodox{ }, locked_starts{ };
  constexpr unsigned int positions{ 300 };

  for(unsigned int seed{ 1 }; seed <= positions; ++seed) {
    ASSERT_TRUE(generate_training_position(board, TrainingStart::wall, seed)) << "seed " << seed;
    const string fen = board.to_fen();
    SCOPED_TRACE(fen);
    Board reparsed;
    ASSERT_TRUE(reparsed.parse_fen(fen));
    EXPECT_EQ(reparsed.to_fen(), fen);

    for(const Colors side : { white, black }) {
      EXPECT_EQ(count(board, K, side), 1);
      if(!is_variant_army(board, side)) {
        EXPECT_TRUE(is_orthodox_army(board, side));
        EXPECT_EQ(reparsed.state.castle, side == white ? (wk | wq) : (bk | bq));
        ++against_orthodox;
        continue;
      }
      EXPECT_EQ(army_weight(board, side), army_budget);
      EXPECT_TRUE(army_on_own_half(board, side));
      const int pawns = count(board, P, side);
      walls += pawns >= 8;
      minor_swarms_behind_walls += pawns >= 12 && (count(board, N, side) >= 3 || count(board, B, side) >= 3);
    }
    // a white pawn with a black pawn right in front of it
    locked_starts += (board.state.bitboards[P] & (board.state.bitboards[p] << 8)) != zero;
  }

  // per start over 20000 seeds (glibc / MSVC std::rand): 1.52 / 1.53 walls, 0.87 / 0.88
  // swarms behind walls, 0.34 / 0.33 orthodox armies, 15.4 / 16.1 % locked starts. Seeds
  // 1-300 gave 50 locked starts on glibc and 39 on MSVC (floor 40, CI 2026-11-19); the
  // floors now sit about four standard deviations under the means.
  EXPECT_GE(walls, 300);
  EXPECT_GE(minor_swarms_behind_walls, 200);
  EXPECT_GE(against_orthodox, 60);
  EXPECT_GE(locked_starts, 20);
}

namespace {

// the players' placement rule (docs/ui/game_rules.md section 6): no man of the side on a
// farther rank while a nearer rank of its half still has an empty square
bool placed_by_players_rule(const Board& board, const Colors side) {
  bool hole{ };
  for(int depth{ }; depth < 4; ++depth) {
    const int row = side == white ? 7 - depth : depth;
    int men{ };
    for(int file{ }; file < 8; ++file)
      men += get_bit(board.state.occupancies[side], to_square(row * 8 + file)) ? 1 : 0;
    if(hole && men > 0)
      return false;
    hole = hole || men < 8;
  }
  return true;
}

} // namespace

TEST(custom_setup_test, every_training_army_is_placed_by_the_players_rule) {
  Engine engine;
  Board& board = engine.board;
  for(const TrainingStart start : { TrainingStart::wide, TrainingStart::mixed, TrainingStart::wall, TrainingStart::any, TrainingStart::classic }) {
    for(unsigned int seed{ 1 }; seed <= 200U; ++seed) {
      ASSERT_TRUE(generate_training_position(board, start, seed)) << "seed " << seed;
      for(const Colors side : { white, black }) {
        if(is_variant_army(board, side)) {
          EXPECT_TRUE(placed_by_players_rule(board, side)) << board.to_fen();
        }
      }
    }
  }
}

// Any army a player can build turns up: several maharajahs and queens, pawnless armies,
// mirror images; always variant against variant, so the gen shares fix the kind of game.
TEST(custom_setup_test, any_training_starts_reach_the_armies_no_other_start_draws) {
  Engine engine;
  Board& board = engine.board;
  int three_maharajahs{ }, four_queens{ }, pawnless{ }, mirrors{ }, against_orthodox{ };
  constexpr unsigned int positions{ 1000 };

  for(unsigned int seed{ 1 }; seed <= positions; ++seed) {
    ASSERT_TRUE(generate_training_position(board, TrainingStart::any, seed)) << "seed " << seed;
    const string fen = board.to_fen();
    SCOPED_TRACE(fen);
    Board reparsed;
    ASSERT_TRUE(reparsed.parse_fen(fen));
    EXPECT_EQ(reparsed.to_fen(), fen);

    bool same_material{ true };
    for(const Pieces piece : { P, N, B, R, Q, A, C, M })
      same_material = same_material && count(board, piece, white) == count(board, piece, black);
    mirrors += same_material;

    for(const Colors side : { white, black }) {
      EXPECT_EQ(count(board, K, side), 1);
      against_orthodox += !is_variant_army(board, side);
      EXPECT_EQ(army_weight(board, side), army_budget);
      EXPECT_TRUE(army_on_own_half(board, side));
      three_maharajahs += count(board, M, side) == 3;
      four_queens += count(board, Q, side) == 4;
      pawnless += count(board, P, side) == 0;
    }
  }

  // means of 20 runs of 1000 seeds (lowest in brackets): 3 maharajahs 21 (12), 4 queens
  // 21 (10), pawnless 187 (162), equal armies 255 (232); std::rand differs between C
  // libraries, so the floors sit well under the lowest
  EXPECT_GE(three_maharajahs, 6);
  EXPECT_GE(four_queens, 5);
  EXPECT_GE(pawnless, 120);
  EXPECT_GE(mirrors, 190);
  EXPECT_EQ(against_orthodox, 0);
}

// Classic starts: variant against variant without a maharajah, chancellor or archbishop,
// so neither side may ever promote to one.
TEST(custom_setup_test, classic_training_starts_hold_no_compound_piece) {
  Board board;
  int mirrors{ }, several_queens{ }, pawnless{ };
  constexpr unsigned int positions{ 1000 };

  for(unsigned int seed{ 1 }; seed <= positions; ++seed) {
    ASSERT_TRUE(generate_training_position(board, TrainingStart::classic, seed)) << "seed " << seed;
    const string fen = board.to_fen();
    SCOPED_TRACE(fen);
    Board reparsed;
    ASSERT_TRUE(reparsed.parse_fen(fen));
    EXPECT_EQ(reparsed.to_fen(), fen);
    EXPECT_FALSE(reparsed.state.has_compound_pieces());

    bool same_material{ true };
    for(const Pieces piece : { P, N, B, R, Q })
      same_material = same_material && count(board, piece, white) == count(board, piece, black);
    mirrors += same_material;

    for(const Colors side : { white, black }) {
      EXPECT_EQ(count(board, K, side), 1);
      EXPECT_EQ(army_weight(board, side), army_budget);
      EXPECT_TRUE(army_on_own_half(board, side));
      EXPECT_FALSE(reparsed.state.compound_promotion[side]);
      several_queens += count(board, Q, side) >= 2;
      pawnless += count(board, P, side) == 0;
    }
  }

  // a quarter are mirror images; the other floors only show that such armies come up
  EXPECT_GE(mirrors, 190);
  EXPECT_LE(mirrors, 400);
  EXPECT_GE(several_queens, 50);
  EXPECT_GE(pawnless, 20);
}

// Chess960 starts: both armies on the same home rank, bishops on both colours, the king
// between the rooks, castling both ways under ordinary rules; every rank turns up. Moves
// go through their text in the generator, so the text must lead back to the same move.
TEST(custom_setup_test, chess960_training_starts_are_the_960_start_positions) {
  Board board;
  set<string> ranks;

  for(unsigned int seed{ 1 }; seed <= 15000U; ++seed) {
    ASSERT_TRUE(generate_training_position(board, TrainingStart::chess960, seed)) << "seed " << seed;
    const string fen = board.to_fen();
    const string rank = fen.substr(0, 8);
    if(!ranks.insert(rank).second)
      continue;
    SCOPED_TRACE(fen);

    string sorted = rank, white_rank = rank;
    ranges::sort(sorted);
    EXPECT_EQ(sorted, "bbknnqrr");
    for(char& piece : white_rank)
      piece = static_cast<char>(piece - 'a' + 'A');
    EXPECT_EQ(fen.substr(0, fen.find(' ') + 2), rank + "/pppppppp/8/8/8/8/PPPPPPPP/" + white_rank + " w");
    EXPECT_NE(rank.find('b') % 2, rank.rfind('b') % 2);
    EXPECT_LT(rank.find('r'), rank.find('k'));
    EXPECT_LT(rank.find('k'), rank.rfind('r'));

    EXPECT_EQ(board.state.castle, wk | wq | bk | bq);
    EXPECT_TRUE(board.state.standard_rules);
    EXPECT_FALSE(board.state.compound_promotion[white]);
    EXPECT_FALSE(board.state.compound_promotion[black]);
    Board reparsed;
    ASSERT_TRUE(reparsed.parse_fen(fen));
    EXPECT_EQ(reparsed.to_fen(), fen);

    // the home rank without the pieces that stand between king and rooks: castling is
    // there, unless the other rook stands on a square it ends on (c1, d1 or f1, g1)
    string open_rank = white_rank;
    for(char& piece : open_rank) {
      if(piece != 'K' && piece != 'R')
        piece = '1';
    }
    ASSERT_TRUE(reparsed.parse_fen("4k3/8/8/8/8/8/8/" + open_rank + " w KQ - 0 1"));
    MoveList moves;
    reparsed.generate_moves(moves);
    int castlings{ };
    for(const int move : moves) {
      castlings += Move::is_castling(move) != 0;
      EXPECT_EQ(reparsed.parse_move(Board::move_to_string(move)), move) << Board::move_to_string(move);
    }
    const size_t left_rook = rank.find('r'), right_rook = rank.rfind('r');
    const int possible = (right_rook != 2 && right_rook != 3) + (left_rook != 5 && left_rook != 6);
    EXPECT_EQ(castlings, possible);
  }

  // 15000 draws miss one of 960 equally likely ranks with a chance of about 1 in 6000
  EXPECT_EQ(ranks.size(), 960U);
}

// The orthodox army against an army of Q, R, B, N and pawns, and such an army against one
// with a compound piece: who holds what, and who may castle or promote to M, C, A.
TEST(custom_setup_test, classic_armies_meet_the_orthodox_army_and_variant_armies) {
  Board board;
  for(const TrainingStart start : { TrainingStart::classic_mixed, TrainingStart::variant_classic }) {
    int white_first_kind{ }, many_pawns{ };
    for(unsigned int seed{ 1 }; seed <= 500U; ++seed) {
      ASSERT_TRUE(generate_training_position(board, start, seed)) << "seed " << seed;
      const string fen = board.to_fen();
      SCOPED_TRACE(fen);
      Board reparsed;
      ASSERT_TRUE(reparsed.parse_fen(fen));
      EXPECT_EQ(reparsed.to_fen(), fen);

      // the side with the orthodox army, or with the compound pieces
      const bool mixed = start == TrainingStart::classic_mixed;
      const Colors first = (mixed ? (board.state.castle & (wk | wq)) != 0 : board.state.has_compound_pieces(white)) ? white : black;
      const Colors classic = first == white ? black : white;
      white_first_kind += first == white;
      for(const Colors side : { white, black }) {
        EXPECT_EQ(count(board, K, side), 1);
        EXPECT_EQ(army_weight(board, side), army_budget);
        EXPECT_TRUE(army_on_own_half(board, side));
      }
      EXPECT_FALSE(reparsed.state.has_compound_pieces(classic));
      EXPECT_FALSE(reparsed.state.compound_promotion[classic]);
      EXPECT_TRUE(placed_by_players_rule(board, classic));
      EXPECT_EQ(reparsed.state.has_compound_pieces(first), !mixed);
      EXPECT_EQ(reparsed.state.compound_promotion[first], !mixed);
      EXPECT_EQ(reparsed.state.castle, !mixed ? 0 : first == white ? (wk | wq) : (bk | bq));
      if(mixed) {
        EXPECT_TRUE(is_orthodox_army(board, first));
      }
      many_pawns += count(board, P, classic) >= 24;
    }
    EXPECT_GE(white_first_kind, 180);
    EXPECT_LE(white_first_kind, 320);
    // walls of pawns with a piece or two behind them
    EXPECT_GE(many_pawns, 10);
  }
}

// An army with a compound piece against the orthodox one on a Chess960 home rank: only the
// latter castles, from its own squares, and its castling moves survive their text form.
TEST(custom_setup_test, chess960_mixed_training_starts_castle_from_the_drawn_home_rank) {
  Board board;
  set<string> ranks;
  int white_orthodox{ };

  for(unsigned int seed{ 1 }; seed <= 1000U; ++seed) {
    ASSERT_TRUE(generate_training_position(board, TrainingStart::chess960_mixed, seed)) << "seed " << seed;
    const string fen = board.to_fen();
    SCOPED_TRACE(fen);
    Board reparsed;
    ASSERT_TRUE(reparsed.parse_fen(fen));
    EXPECT_EQ(reparsed.to_fen(), fen);

    const Colors orthodox = board.state.has_compound_pieces(white) ? black : white;
    const Colors variant = orthodox == white ? black : white;
    white_orthodox += orthodox == white;
    EXPECT_EQ(reparsed.state.castle, orthodox == white ? (wk | wq) : (bk | bq));
    EXPECT_TRUE(board.state.has_compound_pieces(variant));
    EXPECT_FALSE(board.state.has_compound_pieces(orthodox));
    EXPECT_TRUE(reparsed.state.compound_promotion[variant]);
    EXPECT_FALSE(reparsed.state.compound_promotion[orthodox]);
    EXPECT_EQ(army_weight(board, variant), army_budget);
    EXPECT_TRUE(army_on_own_half(board, variant));
    EXPECT_TRUE(placed_by_players_rule(board, variant));

    const string placement = fen.substr(0, fen.find(' '));
    string rank = orthodox == white ? placement.substr(placement.rfind('/') + 1) : placement.substr(0, placement.find('/'));
    ASSERT_EQ(rank.size(), 8U);
    ranks.insert(rank);

    // the same home rank with only king and rooks left on it
    string open_rank = rank;
    for(char& piece : open_rank) {
      if(string("KRkr").find(piece) == string::npos)
        piece = '1';
    }
    ASSERT_TRUE(reparsed.parse_fen(orthodox == white ? "4k3/8/8/8/8/8/8/" + open_rank + " w KQ - 0 1" : open_rank + "/8/8/8/8/8/8/4K3 b kq - 0 1"));
    const CastlingSetup& expected = reparsed.castling;
    const int first = orthodox == white ? 0 : 2;
    for(int path{ first }; path < first + 2; ++path) {
      EXPECT_EQ(board.castling.paths[path].king_from, expected.paths[path].king_from);
      EXPECT_EQ(board.castling.paths[path].rook_from, expected.paths[path].rook_from);
    }
  }

  EXPECT_GE(white_orthodox, 400);
  EXPECT_LE(white_orthodox, 600);
  // 1000 draws of 960 ranks give about 620 different ones
  EXPECT_GE(ranks.size(), 500U);
}
