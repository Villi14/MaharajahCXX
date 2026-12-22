#pragma once

#include "Bitboard.h"
#include "Types.h"
#include "Zobrist.h"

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

struct CastlingPath;

// Everything that makes up a position. The functions that change it keep the bitboards, the
// occupancies and the hash key in step; code that sets the fields itself (a FEN, a test)
// has to call update_occupancies and generate_hash_key (Zobrist.h) at the end.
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

  // --- changing the position ---

  // `square` must be empty
  void put_piece(Pieces piece, Squares square);
  // `piece` must stand on `square`
  void remove_piece(Pieces piece, Squares square);
  // moves the king and the rook of the side to move to their castled squares
  void play_castling(const CastlingPath& path);
  // pawns on `squares` lose their double step: they have moved or been captured
  void clear_unmoved_pawns(u64 squares);
  // takes away the castling rights not in `rights`
  void keep_castling_rights(int rights);
  // Call it before any piece moves: the square's key depends on the pawns that attack it.
  void clear_en_passant();
  // Gives the turn to the other side, which may capture en passant on `new_en_passant` (or
  // no_square). Call it once the pieces stand as they will.
  void pass_turn(Squares new_en_passant);
  // the occupancies from the bitboards
  void update_occupancies();
};

// Inline for speed: Board::make_move calls them for every move of the search.

inline void BoardState::put_piece(const Pieces piece, const Squares square) {
  set_bit(bitboards[piece], square);
  set_bit(occupancies[piece_color(piece)], square);
  set_bit(occupancies[both], square);
  hash_key ^= ZobristKeys::get().piece[piece][square];
}

inline void BoardState::remove_piece(const Pieces piece, const Squares square) {
  pop_bit(bitboards[piece], square);
  pop_bit(occupancies[piece_color(piece)], square);
  pop_bit(occupancies[both], square);
  hash_key ^= ZobristKeys::get().piece[piece][square];
}

inline void BoardState::clear_unmoved_pawns(const u64 squares) {
  u64 cleared = pawn_unmoved & squares;
  pawn_unmoved ^= cleared;
  while(cleared)
    hash_key ^= ZobristKeys::get().pawn_unmoved[pop_ls1b(cleared)];
}

inline void BoardState::keep_castling_rights(const int rights) {
  const ZobristKeys& keys = ZobristKeys::get();
  hash_key ^= keys.castle[castle];
  castle &= rights;
  hash_key ^= keys.castle[castle];
}

inline void BoardState::clear_en_passant() {
  hash_key ^= en_passant_key(*this);
  en_passant = no_square;
}

inline void BoardState::pass_turn(const Squares new_en_passant) {
  side = opponent(side);
  hash_key ^= ZobristKeys::get().side;
  en_passant = new_en_passant;
  hash_key ^= en_passant_key(*this);
}

} // namespace maharajah
