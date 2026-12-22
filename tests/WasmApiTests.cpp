// The browser adapters (mah_wasm_*), built natively: they must return what the
// buffer-filling C interface (mah_*) writes.

#include "../headers/ffi/maharajah_ffi.h"
#include "../headers/wasm/maharajah_wasm.h"
#include "gtest/gtest.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <string>

using namespace std;

namespace {

constexpr auto start_fen{ "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1" };

class WasmApi : public ::testing::Test {
  protected:
  void SetUp() override {
    ASSERT_EQ(mah_wasm_init(), 1);
  }
};

TEST_F(WasmApi, GetFenMatchesFfi) {
  ASSERT_EQ(mah_wasm_set_position_fen(start_fen), 1);
  ASSERT_EQ(mah_wasm_apply_move("e2e4"), 1);

  array<char, 256> expected{ };
  ASSERT_EQ(mah_get_fen(expected.data(), static_cast<int>(expected.size()), 1), 1);
  EXPECT_EQ(string{ mah_wasm_get_fen(1) }, string{ expected.data() });
  EXPECT_EQ(string{ mah_wasm_get_fen(1) }.substr(0, 20), "rnbqkbnr/pppppppp/8/");
}

TEST_F(WasmApi, RejectsBadInput) {
  EXPECT_EQ(mah_wasm_set_position_fen("8/8/8/8/8/8/8/8 w - - 0 1"), 0);
  EXPECT_EQ(mah_wasm_set_position_fen("not a fen"), 0);
  EXPECT_EQ(mah_wasm_apply_move("e2e5"), 0);
  EXPECT_EQ(mah_wasm_apply_move(""), 0);
}

TEST_F(WasmApi, BestMoveDepthMatchesFfi) {
  const char* fens[]{
    start_fen,
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
  };
  for(const char* fen : fens) {
    ASSERT_EQ(mah_set_position_fen(fen), 1);
    array<char, 8> expected{ };
    ASSERT_EQ(mah_best_move_depth(4, expected.data(), static_cast<int>(expected.size())), 1);

    ASSERT_EQ(mah_wasm_set_position_fen(fen), 1);
    EXPECT_EQ(string{ mah_wasm_best_move_depth(4) }, string{ expected.data() }) << fen;
  }
}

TEST_F(WasmApi, BestMoveTimeReturnsLegalMove) {
  ASSERT_EQ(mah_wasm_set_position_fen(start_fen), 1);
  const string move{ mah_wasm_best_move_time(50) };
  ASSERT_GE(move.size(), 4u);
  EXPECT_EQ(mah_wasm_apply_move(move.c_str()), 1);
}

TEST_F(WasmApi, AnalyzeTimeReportsMoveScoreMateAndDepth) {
  // White Kg6, Rb1, black Kg8: Rb8 mates
  ASSERT_EQ(mah_wasm_set_position_fen("6k1/8/6K1/8/8/8/8/1R6 w - - 0 1"), 1);
  const string analysis{ mah_wasm_analyze_time(100, 0) };
  char move[8]{ };
  int score{ }, mate{ }, depth{ };
  ASSERT_EQ(std::sscanf(analysis.c_str(), "%7s %d %d %d", move, &score, &mate, &depth), 4) << analysis;
  EXPECT_EQ(string{ move }, "b1b8");
  EXPECT_EQ(score, 48000);
  EXPECT_EQ(mate, 1);
  EXPECT_GE(depth, 1);

  // checkmated: no move, no analysis
  ASSERT_EQ(mah_wasm_set_position_fen("1R4k1/8/6K1/8/8/8/8/8 b - - 0 1"), 1);
  EXPECT_EQ(string{ mah_wasm_analyze_time(50, 0) }, "");

  // the depth cap ends the search however much time is left
  ASSERT_EQ(mah_wasm_set_position_fen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"), 1);
  const string capped{ mah_wasm_analyze_time(60000, 3) };
  ASSERT_EQ(std::sscanf(capped.c_str(), "%7s %d %d %d", move, &score, &mate, &depth), 4) << capped;
  EXPECT_EQ(depth, 3);
}

TEST_F(WasmApi, DifficultyLevelLimitsTheMoveSearchButNotTheAnalysis) {
  // level 1 stops at its depth cap long before a minute is up; level 5 would
  // think the whole minute
  ASSERT_EQ(mah_wasm_set_difficulty_level(1), 1);
  ASSERT_EQ(mah_wasm_set_position_fen(start_fen), 1);
  const auto started = chrono::steady_clock::now();
  const string move{ mah_wasm_best_move_time(60000) };
  EXPECT_LT(chrono::steady_clock::now() - started, chrono::seconds{ 10 });
  ASSERT_GE(move.size(), 4u);
  EXPECT_EQ(mah_wasm_apply_move(move.c_str()), 1);

  // the analysis stays at full strength: it reaches the depth asked for
  ASSERT_EQ(mah_wasm_set_position_fen(start_fen), 1);
  const string capped{ mah_wasm_analyze_time(60000, 4) };
  char best[8]{ };
  int score{ }, mate{ }, depth{ };
  ASSERT_EQ(std::sscanf(capped.c_str(), "%7s %d %d %d", best, &score, &mate, &depth), 4) << capped;
  EXPECT_EQ(depth, 4);
}

TEST_F(WasmApi, GameStatusAndNoMove) {
  // fool's mate: white is checkmated
  ASSERT_EQ(mah_wasm_set_position_fen("rnb1kbnr/pppp1ppp/8/4p3/6Pq/5P2/PPPPP2P/RNBQKBNR w KQkq - 1 3"), 1);
  EXPECT_EQ(mah_wasm_game_status(), mah_status_checkmate);
  EXPECT_EQ(string{ mah_wasm_best_move_depth(3) }, "");

  ASSERT_EQ(mah_wasm_set_position_fen("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1"), 1);
  EXPECT_EQ(mah_wasm_game_status(), mah_status_stalemate);

  ASSERT_EQ(mah_wasm_set_position_fen(start_fen), 1);
  EXPECT_EQ(mah_wasm_game_status(), mah_status_ongoing);
}

} // namespace
