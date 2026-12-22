// The text pictures of Game: the board, bitboards and move lists, for "play debug" and for
// calls from a debugger.

#include "../headers/Bitboard.h"
#include "../headers/Game.h"
#include "../headers/Move.h"
#include "../headers/Notation.h"

#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

using namespace std;

namespace maharajah {

namespace {

// the board seen from white's side, with coordinates; `symbol(square)` is what stands there
template <typename Symbol>
string draw_board(const Symbol& symbol) {
  stringstream ss;
  for(int rank{ }; rank < BoardGeometry::ranks; ++rank) {
    ss << " " << BoardGeometry::ranks - rank << " ";
    for(int file{ }; file < BoardGeometry::files; ++file)
      ss << " " << symbol(to_square(rank * BoardGeometry::files + file));
    ss << "\n";
  }
  ss << "\n    a b c d e f g h\n";
  return ss.str();
}

} // namespace

string Game::print_bitboard(const u64 bitboard, const bool print_to_console) {
  stringstream ss;
  if(print_to_console) {
    ss << "0x" << hex << bitboard << ",";
    cout << ss.str() << '\n';
    return ss.str();
  }

  ss << draw_board([&](const Squares square) { return get_bit(bitboard, square) ? '1' : '0'; });
  ss << "    Bitboard: 0x" << hex << bitboard << '\n';
  return ss.str();
}

string Game::print_board(const bool print_to_console) const {
  const BoardState& state = engine_.board.state;
  const auto right = [&](const Castling flag, const char letter) { return state.castle & flag ? letter : '-'; };

  stringstream ss;
  ss << "\n"
     << draw_board([&](const Squares square) {
          const Pieces piece = state.piece_on(square);
          return piece == no_pieces ? "." : Notation::display_pieces[piece];
        });
  ss << "\n    Side:     " << (state.side == black ? "black" : "white") << "\n";
  ss << "    En passant:  " << (state.en_passant == no_square ? "no" : Notation::square_to_coordinates[state.en_passant]) << "\n";
  ss << "    Castling:  " << right(wk, 'K') << right(wq, 'Q') << right(bk, 'k') << right(bq, 'q') << "\n\n";

  if(print_to_console)
    cout << ss.str();
  return ss.str();
}

void Game::print_attacked_squares(const Colors side) const {
  cout << draw_board([&](const Squares square) { return engine_.board.is_square_attacked(square, side) ? '1' : '0'; }) << "\n";
}

void Game::print_move(const int move) {
  cout << Board::move_to_string(move) << '\n';
}

void Game::print_move_list() const {
  MoveList moves_list;
  engine_.board.generate_moves(moves_list);
  stringstream ss;

  if(moves_list.size() == 0) {
    ss << "\n     No move in the move list!\n";
    cout << ss.str();
    return;
  }

  ss << "\n     move    piece     capture   double    enpass    castling\n\n";

  for(const int move : moves_list) {
    // clang-format off
    ss << "      " << left << setw(5) << Board::move_to_string(move) << right
       << "   " << Notation::display_pieces[Move::piece_of(move)]
       << "         " << (Move::is_capture(move) ? 1 : 0)
       << "         " << (Move::is_double_push(move) ? 1 : 0)
       << "         " << (Move::is_en_passant(move) ? 1 : 0)
       << "         " << (Move::is_castling(move) ? 1 : 0) << "\n";
    // clang-format on
  }

  ss << "\n\n     Total number of moves: " << moves_list.size() << "\n\n";

  cout << ss.str();
}

} // namespace maharajah
