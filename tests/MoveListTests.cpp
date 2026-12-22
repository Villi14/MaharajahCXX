#include "../headers/MoveList.h"
#include "gtest/gtest.h"

using namespace std;
using namespace maharajah;

class move_list_test_fixture : public testing::Test {
  public:
  MoveList moveList;
};

TEST_F(move_list_test_fixture, add_increases_size_and_stores_moves) {
  EXPECT_EQ(moveList.size(), 0);

  moveList.add(Move::from_bits(42));
  moveList.add(Move::from_bits(123));

  EXPECT_EQ(moveList.size(), 2);
  EXPECT_EQ(moveList[0], Move::from_bits(42));
  EXPECT_EQ(moveList[1], Move::from_bits(123));
}

TEST_F(move_list_test_fixture, clear_empties_the_list_for_reuse) {
  moveList.add(Move::from_bits(7));
  moveList.add(Move::from_bits(9));
  EXPECT_EQ(moveList.size(), 2);

  moveList.clear();
  EXPECT_EQ(moveList.size(), 0);

  moveList.add(Move::from_bits(11));
  EXPECT_EQ(moveList.size(), 1);
  EXPECT_EQ(moveList[0], Move::from_bits(11));
}

TEST_F(move_list_test_fixture, operator_index_read_write) {
  moveList.add(Move::from_bits(1));
  moveList.add(Move::from_bits(2));

  moveList[0] = Move::from_bits(100);
  moveList[1] = Move::from_bits(200);

  EXPECT_EQ(moveList[0], Move::from_bits(100));
  EXPECT_EQ(moveList[1], Move::from_bits(200));
}
