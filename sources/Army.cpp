#include "../headers/Army.h"
#include "../headers/Bitboard.h"
#include "../headers/Zobrist.h"

#include <algorithm>

namespace maharajah {

static_assert(cheapest_officer_points == *std::min_element(piece_points.begin() + 1, piece_points.end()));

u64 free_squares(const BoardState& state, const Colors player, const int depth) {
  const int row = player == white ? 7 - depth : depth;
  return (u64{ 0xFF } << (row * BoardGeometry::files)) & ~state.occupancies[both];
}

void put_man(BoardState& state, const Colors player, const Pieces kind, const Squares square) {
  set_bit(state.bitboards[colored(kind, player)], square);
  set_bit(state.occupancies[player], square);
  set_bit(state.occupancies[both], square);
}

void set_up_kings(Board& board) {
  (void)board.parse_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1");
}

bool start_game(Board& board, const Colors side) {
  BoardState& state = board.state;
  state.side = side;
  state.en_passant = no_square;
  state.halfmove = 0;
  state.standard_rules = !state.has_compound_pieces();
  state.compound_promotion = { state.has_compound_pieces(white), state.has_compound_pieces(black) };
  state.pawn_unmoved = state.bitboards[P] | state.bitboards[p];
  state.hash_key = generate_hash_key(state);

  return !board.in_check() && board.has_legal_move();
}

} // namespace maharajah
