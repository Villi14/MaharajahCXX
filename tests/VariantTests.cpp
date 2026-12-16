#include "../headers/Bitboard.h"
#include "../headers/CustomSetup.h"
#include "../headers/Engine.h"
#include "../headers/Move.h"
#include "../headers/Zobrist.h"
#include "../headers/ffi/maharajah_ffi.h"
#include "TestNetwork.h"
#include "gtest/gtest.h"

#include <array>
#include <sstream>
#include <string>
#include <vector>

using namespace std;
using namespace maharajah;

namespace {

bool has_move(const Board& board, const string& move) {
  return board.parse_move(move) != 0;
}

} // namespace

class variant_test_fixture : public testing::Test {
  public:
  Engine engine{ };
  Board& board = engine.board;
};

TEST_F(variant_test_fixture, compound_pieces_combine_their_components) {
  ASSERT_TRUE(board.parse_fen("4k3/8/8/8/3A4/8/8/4K3 w - - 0 1"));
  EXPECT_TRUE(has_move(board, "d4a7")); // diagonal
  EXPECT_TRUE(has_move(board, "d4e6")); // knight hop
  EXPECT_FALSE(has_move(board, "d4d7")); // no file move

  ASSERT_TRUE(board.parse_fen("4k3/8/8/8/3C4/8/8/4K3 w - - 0 1"));
  EXPECT_TRUE(has_move(board, "d4d8"));
  EXPECT_TRUE(has_move(board, "d4c6"));
  EXPECT_FALSE(has_move(board, "d4e5"));

  ASSERT_TRUE(board.parse_fen("4k3/8/8/8/3M4/8/8/4K3 w - - 0 1"));
  EXPECT_TRUE(has_move(board, "d4h8"));
  EXPECT_TRUE(has_move(board, "d4d1"));
  EXPECT_TRUE(has_move(board, "d4f5"));
}

TEST_F(variant_test_fixture, compound_pieces_give_check) {
  ASSERT_TRUE(board.parse_fen("4k3/8/3a4/8/8/8/8/4K3 w - - 0 1"));
  // the archbishop's knight move covers e4... and its diagonal covers f4
  EXPECT_TRUE(board.is_square_attacked(e4, black));
  EXPECT_TRUE(board.is_square_attacked(f4, black));
  EXPECT_FALSE(board.is_square_attacked(d1, black));
}

// without field 7 a side promotes to M, C, A only if it holds a compound piece; castling
// follows the castling field
TEST_F(variant_test_fixture, fen_without_field_seven_derives_promotion_from_compound_material) {
  ASSERT_TRUE(board.parse_fen("r3k2r/8/8/8/8/8/8/R2AK2R w KQkq - 0 1"));
  EXPECT_FALSE(board.state.standard_rules);
  EXPECT_TRUE(board.state.compound_promotion[white]);
  EXPECT_FALSE(board.state.compound_promotion[black]);
  EXPECT_EQ(board.state.castle, wk | wq | bk | bq);

  ASSERT_TRUE(board.parse_fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"));
  EXPECT_FALSE(board.state.compound_promotion[white]);
  EXPECT_FALSE(board.state.compound_promotion[black]);
  EXPECT_EQ(board.state.castle, wk | wq | bk | bq);
}

// K / Q take the outermost rook on that side of a king on any file (X-FEN); a right
// without its rook is dropped; a right off the orthodox squares is written as the
// rook's file (Shredder-FEN)
TEST_F(variant_test_fixture, fen_castling_rights_for_a_king_on_any_file) {
  ASSERT_TRUE(board.parse_fen("r3k3/8/8/8/8/8/8/R4K1R w KQkq - 0 1"));
  EXPECT_EQ(board.state.castle, wk | wq | bq);
  EXPECT_TRUE(has_move(board, "f1h1"));
  EXPECT_TRUE(has_move(board, "f1a1"));
  EXPECT_EQ(board.to_fen(1), "r3k3/8/8/8/8/8/8/R4K1R w HAq - 0 1");

  ASSERT_TRUE(board.parse_fen("4k3/8/8/8/8/8/8/4K3 w KQkq - 0 1"));
  EXPECT_EQ(board.state.castle, 0);
  EXPECT_EQ(board.to_fen(1), "4k3/8/8/8/8/8/8/4K3 w - - 0 1");

  // a file letter names the rook; an inner rook is not the outermost one
  ASSERT_TRUE(board.parse_fen("rr2k3/8/8/8/8/8/8/RR2K3 w Bb - 0 1"));
  EXPECT_EQ(board.state.castle, wq | bq);
  EXPECT_EQ(board.to_fen(1), "rr2k3/8/8/8/8/8/8/RR2K3 w Bb - 0 1");
  ASSERT_TRUE(board.parse_fen("rr2k3/8/8/8/8/8/8/RR2K3 w Qq - 0 1"));
  EXPECT_EQ(board.to_fen(1), "rr2k3/8/8/8/8/8/8/RR2K3 w Qq - 0 1");

  EXPECT_FALSE(board.parse_fen("4k3/8/8/8/8/8/8/4K3 w X - 0 1"));
}

// Chess960 castling: the king and the rook land on g1 / f1 or c1 / d1, written as the
// king onto its rook; the orthodox squares keep e1g1 unless chess960_notation is on
TEST_F(variant_test_fixture, chess960_castling_moves_and_notation) {
  ASSERT_TRUE(board.parse_fen("1r2k3/8/8/8/8/8/8/1RK3R1 w GBb - 0 1"));
  int move = board.parse_move("c1g1");
  ASSERT_NE(move, 0);
  EXPECT_TRUE(Move::get_move_castling(move));
  EXPECT_EQ(Board::move_to_string(move), "c1g1");
  ASSERT_TRUE(board.make_move(move, TypeMove::all_moves));
  EXPECT_EQ(board.to_fen(1), "1r2k3/8/8/8/8/8/8/1R3RK1 b b - 1 1");
  board.pop_state();

  // O-O-O: king c1 stays, the rook b1 goes to d1
  move = board.parse_move("c1b1");
  ASSERT_NE(move, 0);
  ASSERT_TRUE(board.make_move(move, TypeMove::all_moves));
  EXPECT_EQ(board.to_fen(1), "1r2k3/8/8/8/8/8/8/2KR2R1 b b - 1 1");
  board.pop_state();

  // a move of the g1 rook ends only that right; black's b8 rook move ends black's
  ASSERT_TRUE(board.make_move(board.parse_move("g1g2"), TypeMove::all_moves));
  EXPECT_EQ(board.state.castle, wq | bq);
  ASSERT_TRUE(board.make_move(board.parse_move("b8a8"), TypeMove::all_moves));
  EXPECT_EQ(board.state.castle, wq);
  EXPECT_EQ(board.to_fen(1), "r3k3/8/8/8/8/8/6R1/1RK5 w B - 2 1");

  // orthodox squares: e1g1 both ways, e1h1 under chess960_notation
  ASSERT_TRUE(board.parse_fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"));
  move = board.parse_move("e1g1");
  ASSERT_NE(move, 0);
  EXPECT_EQ(board.parse_move("e1h1"), move);
  EXPECT_EQ(Board::move_to_string(move), "e1g1");
  Board::chess960_notation = true;
  EXPECT_EQ(Board::move_to_string(move), "e1h1");
  Board::chess960_notation = false;
  EXPECT_EQ(Board::move_to_string(board.parse_move("e1c1")), "e1c1");
}

// the first form: a 'v' side plays the old variant rules, compound promotion and no castling
TEST_F(variant_test_fixture, fen_field_seven_sets_rules_per_side) {
  ASSERT_TRUE(board.parse_fen("r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1 v"));
  EXPECT_FALSE(board.state.compound_promotion[white]);
  EXPECT_TRUE(board.state.compound_promotion[black]);
  EXPECT_EQ(board.state.castle, wk | wq);
  EXPECT_TRUE(has_move(board, "e1g1"));
  // the classic side's home-rank pawns are unmoved; the variant side has no field 8
  EXPECT_EQ(board.state.pawn_unmoved, board.state.bitboards[P]);
  EXPECT_EQ(board.to_fen(1), "r3k2r/pppppppp/8/8/8/8/DDDDDDDD/R3K2R w KQ - 0 1 QRBNqrbnmca");
}

TEST_F(variant_test_fixture, variant_pawns_double_step_from_any_rank) {
  ASSERT_TRUE(board.parse_fen("4k3/8/8/8/8/3P4/8/4K3 w - - 0 1 V d3"));
  EXPECT_TRUE(has_move(board, "d3d5"));
  ASSERT_TRUE(board.parse_fen("4k3/8/8/8/8/3P4/8/4K3 w - - 0 1 -"));
  EXPECT_FALSE(has_move(board, "d3d5"));
}

TEST_F(variant_test_fixture, fen_field_eight_tracks_unmoved_pawns) {
  ASSERT_TRUE(board.parse_fen("4k3/8/8/8/8/2P1P3/8/4K3 w - - 0 1 V c3"));
  EXPECT_TRUE(has_move(board, "c3c5"));
  EXPECT_FALSE(has_move(board, "e3e5"));

  ASSERT_TRUE(engine.apply_move("c3c4"));
  EXPECT_FALSE(get_bit(board.state.pawn_unmoved, c4));
}

// D / d (H. G. Muller's notation): a pawn that may still double-step
TEST_F(variant_test_fixture, fen_double_step_letter_marks_unmoved_pawns) {
  // in the first form a D counts like a square of field 8
  ASSERT_TRUE(board.parse_fen("4k3/8/8/8/8/2D1P3/8/4K3 w - - 0 1 V"));
  EXPECT_TRUE(has_move(board, "c3c5"));
  EXPECT_FALSE(has_move(board, "e3e5"));
  EXPECT_TRUE(get_bit(board.state.bitboards[P], c3));
  EXPECT_TRUE(get_bit(board.state.bitboards[P], e3));
  EXPECT_EQ(board.to_fen(1), "4k3/8/8/8/8/2D1P3/8/4K3 w - - 0 1 QRBNMCAqrbn");

  // the Wall start with no field 7: White's D pawns double-step, Black's home-rank pawns
  // by rank; no compound piece, so nobody promotes to M, C, A
  ASSERT_TRUE(board.parse_fen("rnbqkbnr/pppppppp/8/8/DDDDDDDD/DDDDDDDD/DDDDDDDD/DNNDKNND w kq - 0 1"));
  EXPECT_FALSE(board.state.compound_promotion[white]);
  EXPECT_FALSE(board.state.compound_promotion[black]);
  EXPECT_EQ(board.state.pawn_unmoved, board.state.bitboards[P] | board.state.bitboards[p]);
  EXPECT_TRUE(has_move(board, "a4a6"));
  EXPECT_EQ(board.to_fen(1), "rnbqkbnr/dddddddd/8/8/DDDDDDDD/DDDDDDDD/DDDDDDDD/DNNDKNND w kq - 0 1 QRBNqrbn");

  // the same position in the first form has the same pawns and hash, and the old rights
  const BoardState from_letters = board.state;
  ASSERT_TRUE(board.parse_fen("rnbqkbnr/pppppppp/8/8/PPPPPPPP/PPPPPPPP/PPPPPPPP/PNNPKNNP w kq - 0 1 V "
                              "a4b4c4d4e4f4g4h4a3b3c3d3e3f3g3h3a2b2c2d2e2f2g2h2a1d1h1"));
  EXPECT_EQ(board.state.pawn_unmoved, from_letters.pawn_unmoved);
  EXPECT_EQ(board.state.hash_key, from_letters.hash_key);
  EXPECT_TRUE(board.state.compound_promotion[white]);
  EXPECT_EQ(board.to_fen(1), "rnbqkbnr/dddddddd/8/8/DDDDDDDD/DDDDDDDD/DDDDDDDD/DNNDKNND w kq - 0 1 QRBNMCAqrbn");

  // d for Black; a D on a side that field 7 makes classic is a plain pawn
  ASSERT_TRUE(board.parse_fen("4k3/8/2d5/8/8/3D4/8/4K3 b - - 0 1 v"));
  EXPECT_TRUE(has_move(board, "c6c4"));
  EXPECT_FALSE(get_bit(board.state.pawn_unmoved, d3));
}

// the second form: the list in field 7 alone gives M, C, A, the letter D / d alone the double
// step, the castling field alone castling
TEST_F(variant_test_fixture, fen_field_seven_reads_the_promotion_list) {
  struct Case { const char* field; bool white_compound; bool black_compound; };
  for(const Case c : { Case{ "QRBNMCAqrbn", true, false }, Case{ "QRBNqrbnmca", false, true },
                       Case{ "MCAQRBNmcaqrbn", true, true }, Case{ "QRBNqrbn", false, false },
                       Case{ "NBRQ", false, false }, Case{ "qrbnmca", false, true } }) {
    ASSERT_TRUE(board.parse_fen(string("r3k2r/pppppppp/8/8/8/8/PPPPPPPP/R3K2R w KQkq - 0 1 ") + c.field)) << c.field;
    EXPECT_EQ(board.state.compound_promotion[white], c.white_compound) << c.field;
    EXPECT_EQ(board.state.compound_promotion[black], c.black_compound) << c.field;
    EXPECT_EQ(board.state.castle, wk | wq | bk | bq) << c.field;
    // no D / d: no pawn may double-step
    EXPECT_EQ(board.state.pawn_unmoved, zero) << c.field;
    EXPECT_FALSE(has_move(board, "e2e4")) << c.field;
  }

  // a side listing M, C, A promotes to them, another does not
  ASSERT_TRUE(board.parse_fen("4k3/1P6/8/8/8/8/6p1/4K3 w - - 0 1 QRBNMCAqrbn"));
  EXPECT_TRUE(has_move(board, "b7b8m"));
  ASSERT_TRUE(board.parse_fen("4k3/1P6/8/8/8/8/6p1/4K3 b - - 0 1 QRBNMCAqrbn"));
  EXPECT_TRUE(has_move(board, "g2g1q"));
  EXPECT_FALSE(has_move(board, "g2g1m"));

  // an army of orthodox pieces off the orthodox array: double step from any rank, Q R B N
  ASSERT_TRUE(board.parse_fen("4k3/1P6/8/8/8/3D4/8/4K3 w - - 0 1 QRBNqrbn"));
  EXPECT_TRUE(has_move(board, "d3d5"));
  EXPECT_TRUE(has_move(board, "b7b8q"));
  EXPECT_FALSE(has_move(board, "b7b8m"));
  EXPECT_FALSE(has_move(board, "b7b8a"));

  // sets that are not part of the game, repeats and mixed forms are rejected, and so is
  // field 8 after a list
  for(const char* field : { "QRBNM", "QRB", "QQRBN", "VQRBN", "QRBN-", "QRBNK", "QRBNqrbn -", "QRBNqrbn d3" })
    EXPECT_FALSE(board.parse_fen(string("4k3/8/8/8/8/3D4/8/4K3 w - - 0 1 ") + field)) << field;
}

TEST_F(variant_test_fixture, fen_round_trips_all_fields) {
  for(const string fen : { "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1",
                           "4k3/2m5/8/8/8/2D1P3/8/1A2K3 w - - 7 31 QRBNMCAqrbnmca",
                           "r3k2r/dddddddd/8/8/8/8/PPPPPPPP/R3K2R w KQ - 0 12 QRBNqrbn",
                           "rnbqkbnr/dddddddd/8/8/DDDDDDDD/DDDDDDDD/DDDDDDDD/DNNDKNND w kq - 0 1 QRBNqrbn" }) {
    ASSERT_TRUE(board.parse_fen(fen));
    istringstream fields(fen);
    string skipped;
    int fullmove{ };
    fields >> skipped >> skipped >> skipped >> skipped >> skipped >> fullmove;
    EXPECT_EQ(board.to_fen(fullmove), fen);
  }

  // the first form is read and written in the second
  struct Case { const char* first; string_view second; };
  for(const Case c : { Case{ "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 -", Fen::start_position },
                       Case{ "4k3/2m5/8/8/8/2P1P3/8/1A2K3 w - - 7 1 Vv c3", "4k3/2m5/8/8/8/2D1P3/8/1A2K3 w - - 7 1 QRBNMCAqrbnmca" },
                       // field 8 lists only the variant side's pawns: a classic side's go by rank
                       Case{ "rnbqkanr/ppppp3/8/8/8/8/PPPPPPPP/RNBQKBNR w KQ - 0 1 v a7b7c7d7e7a2b2",
                             "rnbqkanr/ddddd3/8/8/8/8/DDDDDDDD/RNBQKBNR w KQ - 0 1 QRBNqrbnmca" },
                       Case{ "rnbqkanr/ppppp3/8/8/8/8/PPPPPPPP/RNBQKBNR w KQ - 0 1 v",
                             "rnbqkanr/ppppp3/8/8/8/8/DDDDDDDD/RNBQKBNR w KQ - 0 1 QRBNqrbnmca" } }) {
    ASSERT_TRUE(board.parse_fen(c.first)) << c.first;
    EXPECT_EQ(board.to_fen(1), c.second) << c.first;
  }
}

TEST_F(variant_test_fixture, incremental_hash_matches_a_fresh_hash) {
  ASSERT_TRUE(board.parse_fen("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"));
  for(const char* move : { "e1g1", "b4c3", "d2c3", "e8c8", "a2a4", "c7c5", "d5c6" }) {
    ASSERT_TRUE(engine.apply_move(move)) << move;
    EXPECT_EQ(board.state.hash_key, generate_hash_key(board.state)) << move;
  }

  ASSERT_TRUE(board.parse_fen("4k3/1P6/8/8/8/8/8/4K3 w - - 0 1 V"));
  ASSERT_TRUE(engine.apply_move("b7b8m"));
  EXPECT_EQ(board.state.hash_key, generate_hash_key(board.state));
}

TEST_F(variant_test_fixture, custom_positions_are_reproducible_and_valid) {
  Board other{ };
  for(unsigned int seed{ 1 }; seed <= 20; ++seed) {
    ASSERT_TRUE(generate_custom_position(board, static_cast<int>(seed % 2), seed));
    ASSERT_TRUE(generate_custom_position(other, static_cast<int>(seed % 2), seed));
    const string fen = custom_position_fen(board);
    EXPECT_EQ(fen, custom_position_fen(other));
    // every pawn is D / d: none of them has moved; every army holds a compound piece
    EXPECT_TRUE(fen.ends_with(" - - 0 1 QRBNMCAqrbnmca")) << fen;
    EXPECT_EQ(fen.substr(0, fen.find(' ')).find_first_of("Pp"), string::npos) << fen;
    EXPECT_EQ(board.state.pawn_unmoved, board.state.bitboards[P] | board.state.bitboards[p]) << fen;
    EXPECT_EQ(count_bits(board.state.bitboards[K]), 1);
    EXPECT_EQ(count_bits(board.state.bitboards[k]), 1);
    EXPECT_FALSE(board.in_check()) << fen;
    EXPECT_TRUE(board.has_legal_move()) << fen;
  }
}

// every army spends exactly its 39 points, keeps a pawn wall in front of a king that
// never castles, and holds a compound piece (both sides play variant rules)
TEST_F(variant_test_fixture, custom_armies_have_a_pawn_wall_and_a_compound_piece) {
  constexpr array<int, 8> weights{ 1, 3, 3, 5, 9, 6, 8, 13 };
  constexpr array<Pieces, 8> white_pieces{ P, N, B, R, Q, A, C, M };
  constexpr array<Pieces, 8> black_pieces{ p, n, b, r, q, a, c, m };

  for(unsigned int seed{ 1 }; seed <= 200; ++seed) {
    ASSERT_TRUE(generate_custom_position(board, white, seed));
    const string fen = custom_position_fen(board);

    for(const auto& pieces : { white_pieces, black_pieces }) {
      int army_weight{ };
      for(size_t index{ }; index < pieces.size(); ++index)
        army_weight += count_bits(board.state.bitboards[pieces[index]]) * weights[index];

      EXPECT_EQ(army_weight, 39) << fen;
      EXPECT_GE(count_bits(board.state.bitboards[pieces[0]]), 4) << fen;
      EXPECT_GE(count_bits(board.state.bitboards[pieces[5]] | board.state.bitboards[pieces[6]] | board.state.bitboards[pieces[7]]), 1) << fen;
    }
  }
}

class ffi_test_fixture : public testing::Test {
  protected:
  void SetUp() override {
    ASSERT_EQ(mah_init(), 1);
  }

  void TearDown() override {
    mah_shutdown();
  }
};

TEST_F(ffi_test_fixture, plays_moves_and_reports_the_fen) {
  char fen[160]{ };
  EXPECT_EQ(mah_apply_move("e2e4"), 1);
  EXPECT_EQ(mah_apply_move("e2e4"), 0);
  ASSERT_EQ(mah_get_fen(fen, sizeof(fen), 1), 1);
  EXPECT_STREQ(fen, "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1");
  EXPECT_EQ(mah_get_fen(fen, 10, 1), 0);
}

TEST_F(ffi_test_fixture, rejects_positions_without_both_kings) {
  EXPECT_EQ(mah_set_position_fen("8/8/8/8/8/8/8/4K3 w - - 0 1"), 0);
  EXPECT_EQ(mah_set_position_fen("not a fen"), 0);
  EXPECT_EQ(mah_set_position_fen(nullptr), 0);
  // the start position is left behind
  char fen[160]{ };
  ASSERT_EQ(mah_get_fen(fen, sizeof(fen), 1), 1);
  EXPECT_EQ(string(fen), string(Fen::start_position));
}

TEST_F(ffi_test_fixture, classifies_terminal_positions) {
  ASSERT_EQ(mah_set_position_fen("R5k1/5ppp/8/8/8/8/8/4K3 b - - 0 1"), 1);
  EXPECT_EQ(mah_game_status(), mah_status_checkmate);
  ASSERT_EQ(mah_set_position_fen("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1"), 1);
  EXPECT_EQ(mah_game_status(), mah_status_stalemate);
  ASSERT_EQ(mah_set_position_startpos(), 1);
  EXPECT_EQ(mah_game_status(), mah_status_ongoing);
}

TEST_F(ffi_test_fixture, finds_best_moves) {
  char move[8]{ };
  ASSERT_EQ(mah_set_position_fen("6k1/5ppp/8/8/8/8/8/R3K3 w - - 0 1"), 1);
  ASSERT_EQ(mah_best_move_depth(3, move, sizeof(move)), 1);
  EXPECT_STREQ(move, "a1a8");
  ASSERT_EQ(mah_best_move_time(50, move, sizeof(move)), 1);
  EXPECT_STREQ(move, "a1a8");
  EXPECT_EQ(mah_best_move_depth(3, move, 4), 0);
}

TEST_F(ffi_test_fixture, rules_profile_pins_variant_rules) {
  char move[8]{ };
  ASSERT_EQ(mah_set_position_fen_with_rules("k7/2P5/1K6/8/8/8/8/8 w - - 0 1", mah_rules_variant), 1);
  EXPECT_EQ(mah_apply_move("c7c8m"), 1);
  ASSERT_EQ(mah_set_position_fen_with_rules("k7/2P5/1K6/8/8/8/8/8 w - - 0 1", mah_rules_standard), 1);
  EXPECT_EQ(mah_apply_move("c7c8m"), 0);
  EXPECT_EQ(mah_best_move_depth(2, move, sizeof(move)), 1);
}

TEST_F(ffi_test_fixture, generates_custom_positions) {
  char first[128]{ }, second[128]{ };
  ASSERT_EQ(mah_generate_custom_position_fen(0, 42, first, sizeof(first)), 1);
  ASSERT_EQ(mah_generate_custom_position_fen(0, 42, second, sizeof(second)), 1);
  EXPECT_STREQ(first, second);
  EXPECT_EQ(mah_set_position_fen(first), 1);
  EXPECT_EQ(mah_game_status(), mah_status_ongoing);
}

TEST_F(ffi_test_fixture, reports_strength_and_eval_status) {
  char status[64]{ }, info[512]{ };
  // the built-in network
  ASSERT_EQ(mah_get_eval_status(status, sizeof(status)), 1);
  EXPECT_STREQ(status, "nnue_ready");

  ASSERT_EQ(mah_set_difficulty_level(2), 1);
  ASSERT_EQ(mah_set_eval_mode(1), 1);
  const unsigned char junk[]{ 1, 2, 3 };
  EXPECT_EQ(mah_load_weights_from_bytes(junk, 3, "junk"), 0);
  const vector<unsigned char> weights = random_network_bytes(5);
  ASSERT_EQ(mah_load_weights_from_bytes(weights.data(), static_cast<int>(weights.size()), "test-net"), 1);
  ASSERT_EQ(mah_get_eval_status(status, sizeof(status)), 1);
  EXPECT_STREQ(status, "nnue_ready");

  ASSERT_EQ(mah_get_nnue_info(info, sizeof(info)), 1);
  const string json{ info };
  EXPECT_NE(json.find("\"requestedEvalMode\":\"nnue\""), string::npos);
  EXPECT_NE(json.find("\"activeEvalMode\":\"nnue\""), string::npos);
  EXPECT_NE(json.find("\"weightsVersion\":\"test-net\""), string::npos);
  EXPECT_NE(json.find("\"uiDifficulty\":2"), string::npos);
  EXPECT_NE(json.find("\"skillLevel\":4"), string::npos);

  EXPECT_EQ(mah_load_weights("/nonexistent/weights.bin"), 0);
  EXPECT_EQ(mah_unload_weights(), 1);
}
