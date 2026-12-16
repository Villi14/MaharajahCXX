#pragma once

#include "Types.h"

#include <array>
#include <string_view>

namespace maharajah {

struct BoardGeometry {
  static constexpr int squares{ 0x40 };
  static constexpr int ranks{ 0x8 };
  static constexpr int files{ 0x8 };
};

// The square one rank behind `square` as seen by `side`: square 0 is a8, so white
// pawns advance towards lower indices. Behind a pawn's double step lies the en passant
// square, behind the en passant square the pawn that can be taken.
[[nodiscard]] inline Squares square_behind(const Squares square, const Colors side) {
  return side == white ? square + BoardGeometry::ranks : square - BoardGeometry::ranks;
}

struct Limits {
  // deepest search ply; also the depth used for "search until stopped"
  static constexpr int max_ply{ 0x40 };
  static constexpr int max_moves{ 0x100 };
  // positions remembered for repetition detection (game moves + search line)
  static constexpr int max_game_plies{ 10000 };
};

struct Scores {
  static constexpr int infinity{ 50000 };
  static constexpr int mate_value{ 49000 };
  // scores beyond +-mate_score are mate scores
  static constexpr int mate_score{ 48000 };

  // Moves (not plies) to mate in UCI's "score mate" sense: > 0 the side to move
  // mates, < 0 it is mated, 0 for a score that is not a mate. A mate found at ply
  // n scores mate_value - n: odd n for the side to move, even n against it.
  [[nodiscard]] static constexpr int mate_in_moves(const int score) {
    if(score > mate_score && score < mate_value)
      return (mate_value - score + 1) / 2;
    if(score < -mate_score && score > -mate_value)
      return -(mate_value + score) / 2;
    return 0;
  }
};

struct FileMask {
  static constexpr u64 not_a_file{ 0xFEFEFEFEFEFEFEFE };
  static constexpr u64 not_h_file{ 0x7F7F7F7F7F7F7F7F };
  static constexpr u64 not_gh_file{ 0x3F3F3F3F3F3F3F3F };
  static constexpr u64 not_ab_file{ 0xFCFCFCFCFCFCFCFC };
};

struct Fen {
  static constexpr std::string_view start_position{ "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1" };
  // FEN characters indexed by Pieces
  static constexpr std::string_view piece_chars{ "PNBRQACMKpnbrqacmk" };
};

} // namespace maharajah
