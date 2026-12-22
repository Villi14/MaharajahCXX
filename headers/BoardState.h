#pragma once

#include "Types.h"

#include <array>

namespace maharajah {

// The piece among `first`..`last` standing on `square`, or no_pieces.
[[nodiscard]] inline Pieces find_piece(const std::array<u64, PieceCount::all>& bitboards, const Squares square, const Pieces first = P, const Pieces last = k) {
  const u64 mask = one << square;
  for(Pieces piece{ first }; piece <= last; ++piece) {
    if(bitboards[piece] & mask)
      return piece;
  }
  return no_pieces;
}

struct BoardState {
  Colors side{ white };
  int en_passant{ no_square };
  int castle{ };
  std::array<u64, PieceCount::all> bitboards{ };
  std::array<u64, 3> occupancies{ };
  int halfmove{ };
  // board-wide rules for the draw clocks (fifty-move rule, insufficient material);
  // off as soon as compound pieces are on the board
  bool standard_rules{ true };
  // Per side, indexed by colour: whether its pawns may also promote to the compound
  // pieces (A/C/M). Carried by the promotion list in FEN field 7.
  std::array<bool, 2> compound_promotion{ };
  // Squares of the pawns, of either side, that have never moved: the only source of a
  // pawn's double step, since an army's pawns may start on any rank of its half. A
  // classic army's pawns are those on its home rank (FEN: D / d).
  u64 pawn_unmoved{ };
  u64 hash_key{ };

  // Same position for repetition purposes (ignores the halfmove clock).
  [[nodiscard]] bool same_position(const BoardState& other) const {
    return side == other.side && castle == other.castle && en_passant == other.en_passant && pawn_unmoved == other.pawn_unmoved && bitboards == other.bitboards;
  }

  // the pawns standing on their side's home rank (rank 2 / rank 7)
  [[nodiscard]] u64 home_rank_pawns() const {
    return (bitboards[P] & 0x00FF000000000000ULL) | (bitboards[p] & 0x000000000000FF00ULL);
  }

  [[nodiscard]] bool has_compound_pieces() const {
    return has_compound_pieces(white) || has_compound_pieces(black);
  }

  [[nodiscard]] bool has_compound_pieces(const Colors color) const {
    return bitboards[colored(A, color)] || bitboards[colored(C, color)] || bitboards[colored(M, color)];
  }

  // the piece on `square`, or no_pieces
  [[nodiscard]] Pieces piece_on(const Squares square) const {
    return find_piece(bitboards, square);
  }

  // the piece of `color` on `square`, or no_pieces
  [[nodiscard]] Pieces piece_on(const Squares square, const Colors color) const {
    return find_piece(bitboards, square, colored(P, color), colored(K, color));
  }

  // the side's pieces other than its pawns and king
  [[nodiscard]] u64 non_pawn_pieces(const Colors color) const {
    return occupancies[color] & ~(bitboards[colored(P, color)] | bitboards[colored(K, color)]);
  }
};

} // namespace maharajah
