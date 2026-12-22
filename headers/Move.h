#pragma once

#include "Types.h"

namespace maharajah {

/*  A move, packed into one int:

    0000 0000 0000 0000 0000 0011 1111    source square       0x3f
    0000 0000 0000 0000 1111 1100 0000    target square       0xfc0
    0000 0000 0001 1111 0000 0000 0000    piece               0x1f000
    0000 0011 1110 0000 0000 0000 0000    promoted piece      0x3e0000
    0000 0100 0000 0000 0000 0000 0000    capture flag        0x400000
    0000 1000 0000 0000 0000 0000 0000    double push flag    0x800000
    0001 0000 0000 0000 0000 0000 0000    en passant flag     0x1000000
    0010 0000 0000 0000 0000 0000 0000    castling flag       0x2000000

    A move without promotion stores no_pieces as the promoted piece, so no real move is
    all zeros: that is no_move, and a Move is true unless it is no_move.
*/
class Move {
  public:
  // Move{ } is no_move; a plain `Move move;` is uninitialized like an int, so that a move
  // list costs nothing to create
  Move() = default;

  static constexpr Move quiet_move(const Squares source, const Squares target, const Pieces piece) {
    return Move(source, target, piece, no_pieces, no_flags);
  }

  static constexpr Move capture_move(const Squares source, const Squares target, const Pieces piece) {
    return Move(source, target, piece, no_pieces, capture_flag);
  }

  static constexpr Move double_push_move(const Squares source, const Squares target, const Pieces pawn) {
    return Move(source, target, pawn, no_pieces, double_push_flag);
  }

  // `target` is the square the pawn moves to, not the square of the pawn it takes
  static constexpr Move en_passant_move(const Squares source, const Squares target, const Pieces pawn) {
    return Move(source, target, pawn, no_pieces, capture_flag | en_passant_flag);
  }

  // Castling is stored as the king's square and its rook's square (Chess960 style);
  // Board::make_move puts both on their castled squares.
  static constexpr Move castling_move(const Squares king_square, const Squares rook_square, const Pieces king) {
    return Move(king_square, rook_square, king, no_pieces, castling_flag);
  }

  static constexpr Move promotion_move(const Squares source, const Squares target, const Pieces pawn, const Pieces promoted, const bool capture) {
    return Move(source, target, pawn, promoted, capture ? capture_flag : no_flags);
  }

  // the packed form, for the hash table
  static constexpr Move from_bits(const int bits) {
    return Move(bits);
  }

  [[nodiscard]] constexpr int bits() const {
    return bits_;
  }

  [[nodiscard]] constexpr Squares source() const {
    return to_square(bits_ & square_mask);
  }

  [[nodiscard]] constexpr Squares target() const {
    return to_square((bits_ >> target_shift) & square_mask);
  }

  // the piece that moves; for a promotion the pawn
  [[nodiscard]] constexpr Pieces piece() const {
    return to_piece((bits_ >> piece_shift) & piece_mask);
  }

  // the piece a pawn becomes, or no_pieces
  [[nodiscard]] constexpr Pieces promoted() const {
    return to_piece((bits_ >> promoted_shift) & piece_mask);
  }

  [[nodiscard]] constexpr bool is_promotion() const {
    return promoted() != no_pieces;
  }

  // en passant included
  [[nodiscard]] constexpr bool is_capture() const {
    return (bits_ & capture_flag) != 0;
  }

  [[nodiscard]] constexpr bool is_double_push() const {
    return (bits_ & double_push_flag) != 0;
  }

  [[nodiscard]] constexpr bool is_en_passant() const {
    return (bits_ & en_passant_flag) != 0;
  }

  [[nodiscard]] constexpr bool is_castling() const {
    return (bits_ & castling_flag) != 0;
  }

  explicit constexpr operator bool() const {
    return bits_ != 0;
  }

  friend constexpr bool operator==(Move, Move) = default;

  private:
  // what kind of move it is; en passant is also a capture
  enum Flag : int {
    no_flags = 0,
    capture_flag = 1 << 22,
    double_push_flag = 1 << 23,
    en_passant_flag = 1 << 24,
    castling_flag = 1 << 25,
  };

  static constexpr int square_mask{ 0x3f };
  static constexpr int piece_mask{ 0x1f };
  static constexpr int target_shift{ 6 };
  static constexpr int piece_shift{ 12 };
  static constexpr int promoted_shift{ 17 };

  explicit constexpr Move(const int bits)
      : bits_(bits) { }

  constexpr Move(const Squares source, const Squares target, const Pieces piece, const Pieces promoted, const int flags)
      : bits_(source | (target << target_shift) | (piece << piece_shift) | (promoted << promoted_shift) | flags) { }

  int bits_;
};

static_assert(sizeof(Move) == sizeof(int));

inline constexpr Move no_move{ };

} // namespace maharajah
