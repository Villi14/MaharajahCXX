#pragma once

#include "BoardState.h"
#include "MoveList.h"

#include <array>
#include <cassert>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace maharajah {

// One castling right's move (wk, wq, bk, bq): where the king and the rook stand and
// land, the squares that must be empty apart from those two, and the squares the king
// starts on, passes and lands on, none of which may be attacked. In Chess960 the king
// and the rook start anywhere on the home rank, the king between the rooks; they always
// land as in chess (king g / c, rook f / d).
struct CastlingPath {
  Squares king_from{ no_square };
  Squares king_to{ no_square };
  Squares rook_from{ no_square };
  Squares rook_to{ no_square };
  u64 empty{ };
  u64 king_path{ };
};

// The castling paths of a game, fixed by the start position (the FEN's castling field),
// and per square the rights a move from or to it removes.
struct CastlingSetup {
  std::array<CastlingPath, 4> paths{ };
  std::array<int, 64> rights_kept{ };

  // the orthodox paths: king e1 / e8, rooks a and h
  [[nodiscard]] static CastlingSetup orthodox();
  // the path of a king on `king_from` and a rook on `rook_from` (same home rank);
  // the side of the king the rook stands on decides king- or queenside
  [[nodiscard]] static CastlingPath path(Squares king_from, Squares rook_from);
  void set(int right_index, const CastlingPath& path);
  // the path of the king and the rook on these squares, nullptr if they may never castle
  [[nodiscard]] const CastlingPath* find(Squares king_from, Squares rook_from) const;
};

struct Board {
  // Moves are written in Chess960 coordinates: castling as the king onto its own rook
  // ("e1h1"). Off (the default), a castling move with the orthodox king and rook squares
  // is written as the king's two-square move ("e1g1") as UCI expects; any other castling
  // move is the king onto its rook either way. The UCI option UCI_Chess960 sets it.
  inline static bool chess960_notation{ };

  int ply{ };
  BoardState state{ };
  // castling paths of this game, set by parse_fen
  CastlingSetup castling{ CastlingSetup::orthodox() };
  // states saved by make_move, restored by pop_state; history[ply - 1] is the
  // position before the last move
  std::vector<BoardState> history{ };

  // Hash keys of earlier positions for repetition detection: entry i holds the key
  // of the position before the i-th move of the game (or of the search line).
  // Entry 0 is never written.
  std::vector<u64> repetition_table{ 0 };
  int repetition_index{ };

  void push_state() {
    if(ply < static_cast<int>(history.size()))
      history[ply] = state;
    else
      history.push_back(state);
    ++ply;
  }

  void pop_state() {
    assert(ply > 0);
    state = history[--ply];
  }

  // records the current position before a move is made on top of it
  void remember_position() {
    ++repetition_index;
    if(repetition_index >= static_cast<int>(repetition_table.size()))
      repetition_table.resize(repetition_index + 1);
    repetition_table[repetition_index] = state.hash_key;
  }

  void forget_position() {
    --repetition_index;
  }

  // Occurrences of the current position, counting itself.
  [[nodiscard]] int repetition_count() const;
  // Repetition as the search sees it: the current position has occurred once since
  // entry `search_start` of the repetition table (inside the line being searched, where
  // the side that could repeat can do so again), or twice before. Only the positions
  // since the last capture or pawn move, with the same side to move, are compared.
  [[nodiscard]] bool is_search_repetition(int search_start) const;
  // Draw by repetition, the fifty/seventy-five move rules or insufficient material.
  [[nodiscard]] bool is_draw() const;
  [[nodiscard]] bool is_insufficient_material() const;

  [[nodiscard]] bool is_square_attacked(Squares square, Colors side) const;
  [[nodiscard]] bool in_check() const;
  // Saves the state and plays `move`; false (with the state restored) if it is illegal
  // or, with only_captures, not a capture. pop_state takes a made move back.
  bool make_move(Move move, TypeMove type_move);
  // Saves the state and passes the turn (for null-move pruning); pop_state undoes it.
  void make_null_move();
  void update_occupancies();
  // pseudo-legal moves; with only_captures, just the captures (promotions included)
  void generate_moves(MoveList& out_moves, TypeMove type_move = TypeMove::all_moves) const;
  // true when the side to move has at least one legal move
  [[nodiscard]] bool has_legal_move();

  // Loads a FEN. Castling rights: K Q k q (the outermost rook on that side of the king,
  // X-FEN) or the rook's file, A-H / a-h (Shredder-FEN), for a king anywhere on its home
  // rank between the rook and the other side (Chess960). Pawns that may still double-step may be written D / d, and field 7 may
  // carry the promotion list (H. G. Muller's form, "QRBNMCAqrbn"). The older form is
  // read too: field 7 'V' / 'v' / '-' (sides playing variant rules) and field 8
  // (unmoved pawn squares of the variant sides, e.g. "e3d6" or '-').
  // A malformed FEN leaves the board untouched; the error says what is wrong with it
  // ("invalid fen: castling rights").
  std::expected<void, std::string_view> parse_fen(std::string_view fen);
  // Serializes the position: six fields for ordinary chess, otherwise D / d for the
  // unmoved pawns and the promotion list of both sides in field 7. A castling right is
  // K Q k q when king and rook stand on their orthodox squares, else the rook's file
  // letter (Shredder-FEN, e.g. "HBhb").
  [[nodiscard]] std::string to_fen(int fullmove_number = 1) const;
  // Parses a move in coordinate notation ("e2e4", "e7e8q"); returns no_move if it matches
  // no pseudo-legal move. Anything after the first whitespace is ignored. Castling is the
  // king onto its own rook ("e1h1", "b1a1"); with the orthodox king and rook squares the
  // king's two-square move ("e1g1") is read too.
  [[nodiscard]] Move parse_move(std::string_view move_string) const;
  // Coordinate notation; castling as described at chess960_notation. A castling move is
  // stored as the king's square and its rook's square.
  [[nodiscard]] static std::string move_to_string(Move move);
};

} // namespace maharajah
