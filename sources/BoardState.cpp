#include "../headers/BoardState.h"
#include "../headers/Board.h"

namespace maharajah {

void BoardState::play_castling(const CastlingPath& path) {
  const Pieces king = colored(K, side);
  const Pieces rook = colored(R, side);
  // both leave before they land: in Chess960 one's castled square may be the other's start
  // square
  remove_piece(king, path.king_from);
  remove_piece(rook, path.rook_from);
  put_piece(king, path.king_to);
  put_piece(rook, path.rook_to);
}

void BoardState::update_occupancies() {
  occupancies.fill(zero);
  for(Pieces piece{ P }; piece <= k; ++piece)
    occupancies[piece_color(piece)] |= bitboards[piece];
  occupancies[both] = occupancies[white] | occupancies[black];
}

} // namespace maharajah
