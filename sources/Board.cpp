#include "../headers/Board.h"
#include "../headers/Bitboard.h"
#include "../headers/Move.h"
#include "../headers/Notation.h"
#include "../headers/Zobrist.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <sstream>

using namespace std;

namespace maharajah {

namespace {

// the pieces other than pawns whose moves are generated generically, white kinds,
// in generation order (the king comes last, after castling)
constexpr array<Pieces, 7> officers{ N, B, R, Q, A, C, M };

// white kinds, in generation order
constexpr array<Pieces, 4> promotions{ Q, R, B, N };
constexpr array<Pieces, 3> compound_promotions{ A, C, M };

// Castling rights, indexed like CastlingSetup::paths.
constexpr array<Castling, 4> castling_rights{ wk, wq, bk, bq };

constexpr Colors castling_side(const int right_index) {
  return right_index < 2 ? white : black;
}

constexpr int file_of(const Squares square) {
  return square % BoardGeometry::files;
}

// the squares from `from` to `to`, both included, on one rank
u64 rank_span(const Squares from, const Squares to) {
  const int low = min(from, to);
  const int high = max(from, to);
  u64 mask{ };
  for(int square{ low }; square <= high; ++square)
    mask |= one << square;
  return mask;
}

void add_promotions(MoveList& moves_list, const BoardState& state, const Squares source, const Squares target, const Pieces pawn, const bool capture) {
  for(const Pieces promoted : promotions)
    moves_list.add(Move::promotion_move(source, target, pawn, colored(promoted, state.side), capture));

  // compound promotions exist only for a side whose army started with a compound piece
  if(state.compound_promotion[state.side]) {
    for(const Pieces promoted : compound_promotions)
      moves_list.add(Move::promotion_move(source, target, pawn, colored(promoted, state.side), capture));
  }
}

Squares parse_square(const string_view text) {
  if(text.size() != 2 || text[0] < 'a' || text[0] > 'h' || text[1] < '1' || text[1] > '8')
    return no_square;
  return to_square((BoardGeometry::ranks - (text[1] - '0')) * BoardGeometry::ranks + (text[0] - 'a'));
}

// Field 7 in either form.
struct VariantField {
  // the second form: a promotion list rather than V / v
  bool promotion_list{ };
  // first form: the sides playing variant rules; second form: the sides that list M, C, A
  array<bool, 2> compound{ };
};

// - first form, "V" / "v" / "Vv" / "-": the sides playing the old variant rules
//   (compound promotion, double step by field 8, no castling);
// - second form, the promotion pieces, uppercase for White and lowercase for Black (e.g.
//   "QRBNMCAqrbn"): a side lists Q, R, B, N, or those and M, C, A; a side listed with no
//   letters promotes to Q, R, B, N. Other sets are not part of the game.
optional<VariantField> parse_variant_field(const string_view field) {
  if(field.find_first_not_of("Vv-") == string_view::npos)
    return VariantField{ false, { field.find('V') != string_view::npos, field.find('v') != string_view::npos } };

  constexpr string_view classic{ "QRBN" };
  constexpr string_view variant{ "QRBNACM" };
  array<string, 2> listed{ };
  for(const char ch : field) {
    const char upper = static_cast<char>(ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch);
    string& side = listed[ch == upper ? white : black];
    if(variant.find(upper) == string_view::npos || side.find(upper) != string::npos)
      return nullopt;
    side += upper;
  }

  VariantField parsed{ true, { } };
  for(const Colors color : { white, black }) {
    const string& side = listed[color];
    if(side.empty() || (side.size() == classic.size() && side.find_first_not_of(classic) == string::npos))
      parsed.compound[color] = false;
    else if(side.size() == variant.size())
      parsed.compound[color] = true;
    else
      return nullopt;
  }
  return parsed;
}

// the side that just moved has a pawn behind the en passant square, and both that square
// and the one the pawn came from are empty (an army's pawns may start on any rank)
bool en_passant_possible(const BoardState& state) {
  const Colors mover = opponent(state.side);
  const Squares passed = to_square(state.en_passant);
  const Squares pawn = square_behind(passed, state.side);
  const Squares start = square_behind(passed, mover);
  if(pawn == no_square || start == no_square)
    return false;
  u64 occupied{ };
  for(const u64 bitboard : state.bitboards)
    occupied |= bitboard;
  return get_bit(state.bitboards[colored(P, mover)], pawn) && !get_bit(occupied, passed) && !get_bit(occupied, start);
}

// The steps of Board::parse_fen, in the order it takes them. Each reads one field into
// `state`; an error is the message for the user.
using FenResult = expected<void, string_view>;

// D / d is a pawn that may still double-step (H. G. Muller's notation): it goes into
// pawn_unmoved, like a square of field 8.
FenResult parse_placement(const string_view field, BoardState& state) {
  constexpr string_view error{ "invalid fen: piece placement" };
  int rank{ }, file{ };
  for(const char ch : field) {
    if(ch == '/') {
      if(file != BoardGeometry::files || ++rank >= BoardGeometry::ranks)
        return unexpected(error);
      file = 0;
    } else if(ch >= '1' && ch <= '8') {
      file += ch - '0';
      if(file > BoardGeometry::files)
        return unexpected(error);
    } else {
      const bool double_step = ch == 'D' || ch == 'd';
      const char piece_char = double_step ? (ch == 'D' ? 'P' : 'p') : ch;
      const auto piece = Fen::piece_chars.find(piece_char);
      if(piece == string_view::npos || file >= BoardGeometry::files)
        return unexpected(error);
      const Squares square = to_square(rank * BoardGeometry::ranks + file);
      set_bit(state.bitboards[piece], square);
      if(double_step)
        set_bit(state.pawn_unmoved, square);
      ++file;
    }
  }
  if(rank != BoardGeometry::ranks - 1 || file != BoardGeometry::files)
    return unexpected(error);
  return { };
}

FenResult parse_side(const string_view field, BoardState& state) {
  if(field != "w" && field != "b")
    return unexpected("invalid fen: side to move");
  state.side = field == "w" ? white : black;
  return { };
}

// The rook an (uppercase) castling letter means for the king on `king`: K / Q the outermost
// one on that side of it, A-H the one on that file; no_square without such a rook.
Squares castling_rook(const char letter, const Squares king, const u64 rooks) {
  const int king_file = file_of(king);
  const int home = king - king_file;
  if(letter == 'K') {
    for(int file{ BoardGeometry::files - 1 }; file > king_file; --file) {
      if(get_bit(rooks, to_square(home + file)))
        return to_square(home + file);
    }
    return no_square;
  }
  if(letter == 'Q') {
    for(int file{ }; file < king_file; ++file) {
      if(get_bit(rooks, to_square(home + file)))
        return to_square(home + file);
    }
    return no_square;
  }
  const Squares square = to_square(home + letter - 'A');
  return square != king && get_bit(rooks, square) ? square : no_square;
}

// Sets the rights in `state` and returns their paths. A right without its king and rook on
// the home rank is dropped.
expected<CastlingSetup, string_view> parse_castling(const string_view field, BoardState& state) {
  CastlingSetup setup = CastlingSetup::orthodox();
  if(field == "-")
    return setup;

  array<bool, 2> side_listed{ };
  for(const char ch : field) {
    const bool upper = ch >= 'A' && ch <= 'Z';
    const char letter = static_cast<char>(upper ? ch : ch - 'a' + 'A');
    if(letter != 'K' && letter != 'Q' && (letter < 'A' || letter > 'H'))
      return unexpected("invalid fen: castling rights");

    const Colors color = upper ? white : black;
    const u64 home_rank = color == white ? rank_span(a1, h1) : rank_span(a8, h8);
    const u64 kings = state.bitboards[colored(K, color)] & home_rank;
    if(!kings)
      continue;
    const Squares king = get_ls1b_index(kings);
    const Squares rook = castling_rook(letter, king, state.bitboards[colored(R, color)]);
    if(rook == no_square)
      continue;

    // the first right named for a side replaces that side's orthodox paths
    if(!side_listed[color]) {
      side_listed[color] = true;
      setup.set(color * 2, CastlingPath{ });
      setup.set(color * 2 + 1, CastlingPath{ });
    }
    const int index = color * 2 + (rook > king ? 0 : 1);
    setup.set(index, CastlingSetup::path(king, rook));
    state.castle |= castling_rights[index];
  }
  return setup;
}

// Requires the pieces and the side to move. Like a castling right without its rook, a square
// no pawn can have just passed over is dropped: capturing there would take a piece of its own
// side or nothing at all.
FenResult parse_en_passant(const string_view field, BoardState& state) {
  if(field == "-")
    return { };
  state.en_passant = parse_square(field);
  if(state.en_passant == no_square)
    return unexpected("invalid fen: en passant square");
  if(!en_passant_possible(state))
    state.en_passant = no_square;
  return { };
}

// field 8, e.g. "e3d6"; empty or "-" for none
FenResult parse_unmoved_pawns(const string_view field, BoardState& state) {
  constexpr string_view error{ "invalid fen: unmoved pawns" };
  if(field.empty() || field == "-")
    return { };
  if(field.size() % 2 != 0)
    return unexpected(error);
  for(size_t i{ }; i < field.size(); i += 2) {
    const Squares square = parse_square(field.substr(i, 2));
    if(square == no_square)
      return unexpected(error);
    set_bit(state.pawn_unmoved, square);
  }
  return { };
}

// No field 7: a side marking its pawns D / d double-steps by them, another by rank; a side
// holding a compound piece promotes to the compound pieces.
void apply_rules_by_pieces(BoardState& state) {
  const u64 home = state.home_rank_pawns();
  for(const Colors color : { white, black }) {
    const u64 pawns = state.bitboards[colored(P, color)];
    state.compound_promotion[color] = state.has_compound_pieces(color);
    if(!(state.pawn_unmoved & pawns))
      state.pawn_unmoved |= home & pawns;
  }
}

// The first form of field 7: a variant side's pawns double-step by field 8 (or D / d), a
// classic side's by rank; a variant side promotes to the compound pieces and never castles.
void apply_rules_by_side(const array<bool, 2>& side_variant, BoardState& state) {
  const u64 home = state.home_rank_pawns();
  state.compound_promotion = side_variant;
  for(const Colors color : { white, black }) {
    const u64 pawns = state.bitboards[colored(P, color)];
    if(side_variant[color])
      state.castle &= color == white ? ~(wk | wq) : ~(bk | bq);
    else
      state.pawn_unmoved = (state.pawn_unmoved & ~pawns) | (home & pawns);
  }
}

// Fields 7 and 8 (empty when absent): how each side's pawns double-step and promote.
FenResult parse_rules(const string_view variant_field, const string_view pawn_field, BoardState& state) {
  if(const auto pawns = parse_unmoved_pawns(pawn_field, state); !pawns)
    return pawns;
  state.standard_rules = !state.has_compound_pieces();

  if(variant_field.empty()) {
    apply_rules_by_pieces(state);
  } else {
    const auto variant = parse_variant_field(variant_field);
    if(!variant)
      return unexpected("invalid fen: variant rules");
    if(!variant->promotion_list) {
      apply_rules_by_side(variant->compound, state);
    } else {
      // second form: D / d alone gives the double step, the list alone the promotions
      if(!pawn_field.empty())
        return unexpected("invalid fen: unmoved pawns");
      state.compound_promotion = variant->compound;
    }
  }

  // squares of field 8 without a pawn
  state.pawn_unmoved &= state.bitboards[P] | state.bitboards[p];
  return { };
}

} // namespace

CastlingPath CastlingSetup::path(const Squares king_from, const Squares rook_from) {
  const bool kingside = file_of(rook_from) > file_of(king_from);
  const int home = king_from - file_of(king_from);
  CastlingPath path{ };
  path.king_from = king_from;
  path.rook_from = rook_from;
  path.king_to = to_square(home + (kingside ? 6 : 2));
  path.rook_to = to_square(home + (kingside ? 5 : 3));
  const u64 king_and_rook = (one << king_from) | (one << rook_from);
  path.empty = (rank_span(king_from, path.king_to) | rank_span(rook_from, path.rook_to)) & ~king_and_rook;
  path.king_path = rank_span(king_from, path.king_to);
  return path;
}

void CastlingSetup::set(const int right_index, const CastlingPath& castling_path) {
  // an empty path (no_square) takes the right's path away
  paths[right_index] = castling_path;
  rights_kept.fill(wk | wq | bk | bq);
  for(int index{ }; index < 4; ++index) {
    const CastlingPath& each = paths[index];
    if(each.king_from == no_square)
      continue;
    // the king's move ends both rights of its side, a rook's move (or capture) its own
    const int side_rights = castling_side(index) == white ? (wk | wq) : (bk | bq);
    rights_kept[each.king_from] &= ~side_rights;
    rights_kept[each.rook_from] &= ~castling_rights[index];
  }
}

const CastlingPath* CastlingSetup::find(const Squares king_from, const Squares rook_from) const {
  for(const CastlingPath& path : paths) {
    if(path.king_from == king_from && path.rook_from == rook_from)
      return &path;
  }
  return nullptr;
}

CastlingSetup CastlingSetup::orthodox() {
  CastlingSetup setup{ };
  setup.set(0, path(e1, h1));
  setup.set(1, path(e1, a1));
  setup.set(2, path(e8, h8));
  setup.set(3, path(e8, a8));
  return setup;
}

int Board::repetition_count() const {
  int count = 1;

  for(int index{ }; index < repetition_index; ++index) {
    if(repetition_table[index] == state.hash_key)
      ++count;
  }

  return count;
}

bool Board::is_search_repetition(const int search_start) const {
  // the position j plies ago is entry repetition_index - j + 1
  const int first = max(1, repetition_index - state.halfmove + 1);
  int earlier{ };

  for(int index{ repetition_index - 1 }; index >= first; index -= 2) {
    if(repetition_table[index] == state.hash_key && (index > search_start || ++earlier == 2))
      return true;
  }

  return false;
}

bool Board::is_draw() const {
  // threefold and fivefold repetition, fifty and seventy-five move rules
  return repetition_count() >= 3 || (state.standard_rules && state.halfmove >= 100) || is_insufficient_material();
}

bool Board::is_insufficient_material() const {
  if(!state.standard_rules)
    return false;

  const auto count = [&](const Pieces piece) { return count_bits(state.bitboards[piece]); };

  for(const Pieces piece : { P, p, R, r, Q, q, A, a, C, c, M, m }) {
    if(count(piece))
      return false;
  }

  const int white_knights = count(N);
  const int black_knights = count(n);
  const int white_bishops = count(B);
  const int black_bishops = count(b);
  const int white_minors = white_knights + white_bishops;
  const int black_minors = black_knights + black_bishops;

  // Dead positions only: K vs K, K + single minor vs K, and KB vs KB with both
  // bishops on the same square colour. KNN vs K, KN vs KN and KB vs KN are not dead.
  if(white_minors == 0 && black_minors == 0)
    return true;

  if(white_minors + black_minors == 1)
    return true;

  if(white_knights == 0 && black_knights == 0 && white_bishops == 1 && black_bishops == 1) {
    const int white_square = get_ls1b_index(state.bitboards[B]);
    const int black_square = get_ls1b_index(state.bitboards[b]);
    // square colour is the parity of rank + file
    return (((white_square >> 3) ^ white_square) & 1) == (((black_square >> 3) ^ black_square) & 1);
  }

  return false;
}

bool Board::is_square_attacked(const Squares square, const Colors side) const {
  const u64 occupancy = state.occupancies[both];
  const AttackerGroups attackers(state.bitboards, side);

  // a pawn of `side` attacks the square if a pawn of the other colour on the square
  // would attack it back
  return (attack_tables.pawn[opponent(side)][square] & attackers.pawns) || (attack_tables.knight[square] & attackers.knight_movers) ||
         (get_bishop_attacks(square, occupancy) & attackers.diagonal_movers) || (get_rook_attacks(square, occupancy) & attackers.line_movers) ||
         (attack_tables.king[square] & attackers.king);
}

bool Board::in_check() const {
  const u64 king = state.bitboards[colored(K, state.side)];
  return king && is_square_attacked(get_ls1b_index(king), opponent(state.side));
}

void Board::update_occupancies() {
  state.occupancies.fill(zero);

  for(Pieces piece{ P }; piece <= K; ++piece)
    state.occupancies[white] |= state.bitboards[piece];

  for(Pieces piece{ p }; piece <= k; ++piece)
    state.occupancies[black] |= state.bitboards[piece];

  state.occupancies[both] = state.occupancies[white] | state.occupancies[black];
}

namespace {

// The changes make_move puts together. Each keeps the bitboards, the side's occupancy and
// the hash key in step; occupancies[both] is left to make_move, once per move.

void put_piece(BoardState& state, const Pieces piece, const Squares square) {
  set_bit(state.bitboards[piece], square);
  set_bit(state.occupancies[piece_color(piece)], square);
  state.hash_key ^= ZobristKeys::get().piece[piece][square];
}

void remove_piece(BoardState& state, const Pieces piece, const Squares square) {
  pop_bit(state.bitboards[piece], square);
  pop_bit(state.occupancies[piece_color(piece)], square);
  state.hash_key ^= ZobristKeys::get().piece[piece][square];
}

// The king and its rook both leave before they land: in Chess960 one's castled square may
// be the other's start square.
void castle(BoardState& state, const CastlingPath& path) {
  const Pieces king = colored(K, state.side);
  const Pieces rook = colored(R, state.side);
  remove_piece(state, king, path.king_from);
  remove_piece(state, rook, path.rook_from);
  put_piece(state, king, path.king_to);
  put_piece(state, rook, path.rook_to);
}

// Pawns on `squares` lose their double step: they have moved or been captured.
void clear_unmoved_pawns(BoardState& state, const u64 squares) {
  u64 cleared = state.pawn_unmoved & squares;
  state.pawn_unmoved ^= cleared;
  while(cleared)
    state.hash_key ^= ZobristKeys::get().pawn_unmoved[pop_ls1b(cleared)];
}

void keep_castling_rights(BoardState& state, const int rights) {
  const ZobristKeys& keys = ZobristKeys::get();
  state.hash_key ^= keys.castle[state.castle];
  state.castle &= rights;
  state.hash_key ^= keys.castle[state.castle];
}

// Call it before any piece moves: the square's key depends on the pawns that attack it.
void clear_en_passant(BoardState& state) {
  state.hash_key ^= en_passant_key(state);
  state.en_passant = no_square;
}

// Gives the turn to the other side, which may capture en passant on `en_passant` (or
// no_square). Call it once the pieces stand as they will.
void pass_turn(BoardState& state, const Squares en_passant) {
  state.side = opponent(state.side);
  state.hash_key ^= ZobristKeys::get().side;
  state.en_passant = en_passant;
  state.hash_key ^= en_passant_key(state);
}

} // namespace

bool Board::make_move(const int move, const TypeMove type_move) {
  const bool capture = Move::is_capture(move);
  if(type_move == TypeMove::only_captures && !capture)
    return false;

  const Squares source = Move::source_of(move);
  const Squares target = Move::target_of(move);
  const Pieces piece = Move::piece_of(move);
  const Pieces promoted = Move::promoted_of(move);
  const Colors side = state.side;
  const Colors enemy = opponent(side);

  // en passant takes a pawn that is not on the target square
  const Squares captured_square = Move::is_en_passant(move) ? square_behind(target, side) : target;
  const Pieces victim = capture ? state.piece_on(captured_square, enemy) : no_pieces;

  // capturing a king is never legal
  if(victim == colored(K, enemy))
    return false;

  push_state();
  clear_en_passant(state);

  // the halfmove clock counts the moves since the last capture or pawn move
  const bool pawn_move = piece == colored(P, side);
  state.halfmove = capture || pawn_move ? 0 : state.halfmove + 1;

  if(victim != no_pieces)
    remove_piece(state, victim, captured_square);

  if(Move::is_castling(move)) {
    // a castling move is the king's square and its rook's square
    if(const CastlingPath* path = castling.find(source, target))
      castle(state, *path);
  } else {
    remove_piece(state, piece, source);
    put_piece(state, promoted == no_pieces ? piece : promoted, target);
  }

  state.occupancies[both] = state.occupancies[white] | state.occupancies[black];

  clear_unmoved_pawns(state, (one << source) | (one << captured_square));
  keep_castling_rights(state, castling.rights_kept[source] & castling.rights_kept[target]);
  pass_turn(state, Move::is_double_push(move) ? square_behind(target, side) : no_square);

  // the move may not leave the mover's own king in check (a position without that king
  // cannot be in check)
  const u64 mover_king = state.bitboards[colored(K, side)];
  if(mover_king && is_square_attacked(get_ls1b_index(mover_king), enemy)) {
    pop_state();
    return false;
  }

  return true;
}

bool Board::has_legal_move() {
  MoveList list;
  generate_moves(list);

  for(const int move : list) {
    if(make_move(move, TypeMove::all_moves)) {
      pop_state();
      return true;
    }
  }

  return false;
}

void Board::make_null_move() {
  push_state();
  clear_en_passant(state);
  pass_turn(state, no_square);
}

namespace {

// White pawns move towards row 0 (the 8th rank), black pawns towards row 7.
constexpr int pawn_step(const Colors side) {
  return side == white ? -BoardGeometry::files : BoardGeometry::files;
}

// true for a pawn whose next step promotes: on row 1 (white) or 6 (black)
constexpr bool is_about_to_promote(const Squares square, const Colors side) {
  return square / BoardGeometry::files == (side == white ? 1 : 6);
}

// One step forward, or two for a pawn that has never moved: an army may start on any rank
// of its half; a classic army's unmoved pawns are its home-rank pawns.
void add_pawn_pushes(MoveList& moves, const BoardState& state, const Squares source) {
  const Pieces pawn = colored(P, state.side);
  const u64 occupancy = state.occupancies[both];
  const auto is_free = [&](const Squares square) { return square != no_square && !get_bit(occupancy, square); };

  const Squares target = source + pawn_step(state.side);
  if(!is_free(target))
    return;

  if(is_about_to_promote(source, state.side)) {
    add_promotions(moves, state, source, target, pawn, false);
    return;
  }

  moves.add(Move::quiet_move(source, target, pawn));

  const Squares double_target = target + pawn_step(state.side);
  if(get_bit(state.pawn_unmoved, source) && is_free(double_target))
    moves.add(Move::double_push_move(source, double_target, pawn));
}

void add_pawn_captures(MoveList& moves, const BoardState& state, const Squares source) {
  const Pieces pawn = colored(P, state.side);
  const u64 attacked = attack_tables.pawn[state.side][source];
  const bool promotes = is_about_to_promote(source, state.side);

  for(u64 targets = attacked & state.occupancies[opponent(state.side)]; targets;) {
    const Squares target = pop_ls1b(targets);
    if(promotes)
      add_promotions(moves, state, source, target, pawn, true);
    else
      moves.add(Move::capture_move(source, target, pawn));
  }

  if(state.en_passant != no_square && get_bit(attacked, to_square(state.en_passant)))
    moves.add(Move::en_passant_move(source, to_square(state.en_passant), pawn));
}

void add_pawn_moves(MoveList& moves, const BoardState& state, const bool captures_only) {
  for(u64 pawns = state.bitboards[colored(P, state.side)]; pawns;) {
    const Squares source = pop_ls1b(pawns);
    if(!captures_only)
      add_pawn_pushes(moves, state, source);
    add_pawn_captures(moves, state, source);
  }
}

// the moves of every `piece` (not a pawn) on the board, without castling
void add_piece_moves(MoveList& moves, const BoardState& state, const Pieces piece, const bool captures_only) {
  const u64 own = state.occupancies[state.side];
  const u64 enemy = state.occupancies[opponent(state.side)];
  const u64 allowed = captures_only ? enemy : ~own;

  for(u64 pieces = state.bitboards[piece]; pieces;) {
    const Squares source = pop_ls1b(pieces);

    for(u64 targets = get_piece_attacks(piece, source, state.occupancies[both]) & allowed; targets;) {
      const Squares target = pop_ls1b(targets);
      moves.add(get_bit(enemy, target) ? Move::capture_move(source, target, piece) : Move::quiet_move(source, target, piece));
    }
  }
}

// The rights alone decide who may castle (an army that may not has none). The way must be
// free, and the king may not start on, pass or land on an attacked square.
void add_castling_moves(MoveList& moves, const Board& board) {
  const BoardState& state = board.state;
  const auto any_attacked = [&](u64 squares) {
    while(squares) {
      if(board.is_square_attacked(pop_ls1b(squares), opponent(state.side)))
        return true;
    }
    return false;
  };

  for(int index{ }; index < 4; ++index) {
    const bool has_right = castling_side(index) == state.side && (state.castle & castling_rights[index]);
    const CastlingPath& path = board.castling.paths[index];
    if(has_right && !(state.occupancies[both] & path.empty) && !any_attacked(path.king_path))
      moves.add(Move::castling_move(path.king_from, path.rook_from, colored(K, state.side)));
  }
}

} // namespace

void Board::generate_moves(MoveList& out_moves, const TypeMove type_move) const {
  const bool captures_only = type_move == TypeMove::only_captures;
  out_moves.clear();

  // the order counts: the search tries moves with equal scores as they come
  add_pawn_moves(out_moves, state, captures_only);
  for(const Pieces piece : officers)
    add_piece_moves(out_moves, state, colored(piece, state.side), captures_only);
  if(!captures_only)
    add_castling_moves(out_moves, *this);
  add_piece_moves(out_moves, state, colored(K, state.side), captures_only);
}

expected<void, string_view> Board::parse_fen(const string_view fen) {
  string placement, side_field, castle_field, en_passant_field, halfmove_field, fullmove_field, variant_field, pawn_field;
  istringstream fields{ string(fen) };
  if(!(fields >> placement >> side_field >> castle_field >> en_passant_field))
    return unexpected("invalid fen: missing fields");
  // optional: halfmove clock, fullmove number, variant rights, unmoved pawns
  fields >> halfmove_field >> fullmove_field >> variant_field >> pawn_field;

  // parse into a temporary so a malformed FEN leaves the board untouched
  BoardState parsed{ };
  if(const auto placed = parse_placement(placement, parsed); !placed)
    return placed;
  if(const auto side = parse_side(side_field, parsed); !side)
    return side;
  const auto parsed_castling = parse_castling(castle_field, parsed);
  if(!parsed_castling)
    return unexpected(parsed_castling.error());
  if(const auto en_passant = parse_en_passant(en_passant_field, parsed); !en_passant)
    return en_passant;
  if(!halfmove_field.empty())
    from_chars(halfmove_field.data(), halfmove_field.data() + halfmove_field.size(), parsed.halfmove);
  if(const auto rules = parse_rules(variant_field, pawn_field, parsed); !rules)
    return rules;

  state = parsed;
  castling = *parsed_castling;
  update_occupancies();
  state.hash_key = generate_hash_key(state);

  ply = 0;
  repetition_index = 0;
  repetition_table.assign(1, zero);
  return { };
}

string Board::to_fen(int fullmove_number) const {
  // Ordinary chess in six fields: no compound piece or promotion, and exactly the pawns
  // on the home ranks unmoved. Anything else in H. G. Muller's form: D / d for every pawn
  // that may still double-step and the promotion list of both sides in field 7.
  const bool muller_form =
      state.compound_promotion[white] || state.compound_promotion[black] || state.has_compound_pieces() || state.pawn_unmoved != state.home_rank_pawns();
  string fen;

  for(int rank{ }; rank < BoardGeometry::ranks; ++rank) {
    int empty{ };
    for(int file{ }; file < BoardGeometry::files; ++file) {
      const Squares square = to_square(rank * BoardGeometry::ranks + file);
      const Pieces found = state.piece_on(square);

      if(found == no_pieces) {
        ++empty;
        continue;
      }

      if(empty > 0) {
        fen += to_string(empty);
        empty = 0;
      }
      if(muller_form && (found == P || found == p) && get_bit(state.pawn_unmoved, square))
        fen += found == P ? 'D' : 'd';
      else
        fen += Fen::piece_chars[found];
    }

    if(empty > 0)
      fen += to_string(empty);
    if(rank < BoardGeometry::ranks - 1)
      fen += '/';
  }

  fen += state.side == white ? " w " : " b ";

  if(state.castle == 0) {
    fen += '-';
  } else {
    // K Q k q for the orthodox king and rook squares, otherwise the rook's file
    constexpr array<Squares, 4> orthodox_rooks{ h1, a1, h8, a8 };
    for(int index{ }; index < 4; ++index) {
      if(!(state.castle & castling_rights[index]))
        continue;
      const CastlingPath& path = castling.paths[index];
      const bool white_right = castling_side(index) == white;
      const bool orthodox = file_of(path.king_from) == file_of(e1) && path.rook_from == orthodox_rooks[index];
      const char letter = orthodox ? (index % 2 == 0 ? 'K' : 'Q') : static_cast<char>('A' + file_of(path.rook_from));
      fen += white_right ? letter : static_cast<char>(letter - 'A' + 'a');
    }
  }

  fen += ' ';
  fen += (state.en_passant != no_square) ? Notation::square_to_coordinates[state.en_passant] : "-";

  if(fullmove_number < 1)
    fullmove_number = 1;
  fen += ' ' + to_string(state.halfmove) + ' ' + to_string(fullmove_number);

  if(muller_form) {
    fen += ' ';
    fen += state.compound_promotion[white] ? "QRBNMCA" : "QRBN";
    fen += state.compound_promotion[black] ? "qrbnmca" : "qrbn";
  }

  return fen;
}

int Board::parse_move(string_view move_string) const {
  move_string = move_string.substr(0, move_string.find_first_of(" \t\r\n"));
  if(move_string.size() != 4 && move_string.size() != 5)
    return 0;

  const Squares source_square = parse_square(move_string.substr(0, 2));
  const Squares target_square = parse_square(move_string.substr(2, 2));
  if(source_square == no_square || target_square == no_square)
    return 0;

  MoveList move_list;
  generate_moves(move_list);

  for(const int move : move_list) {
    if(source_square != Move::source_of(move))
      continue;
    // castling: the king onto its rook, or the orthodox king's two-square move
    if(Move::is_castling(move)) {
      if(move_string.size() == 4 && (target_square == Move::target_of(move) || move_to_string(move) == move_string))
        return move;
      continue;
    }
    if(target_square != Move::target_of(move))
      continue;

    if(Move::is_promotion(move)) {
      if(move_string.size() == 5 && Notation::promoted_pieces[Move::promoted_of(move)] == move_string[4])
        return move;
      // continue the loop on other promotions (e.g. "e7e8r" when looking at e7e8q)
      continue;
    }

    if(move_string.size() == 4)
      return move;
  }

  // illegal move
  return 0;
}

string Board::move_to_string(const int move) {
  const Squares source = Move::source_of(move);
  Squares target = Move::target_of(move);
  // orthodox castling (king e1 / e8, rook in the corner) as the king's two-square move
  if(Move::is_castling(move) && !chess960_notation && (source == e1 || source == e8) && (file_of(target) == 0 || file_of(target) == 7))
    target = to_square(target + (file_of(target) == 0 ? 2 : -1));
  string text = string(Notation::square_to_coordinates[source]) + Notation::square_to_coordinates[target];
  if(Move::is_promotion(move))
    text += Notation::promoted_pieces[Move::promoted_of(move)];
  return text;
}

} // namespace maharajah
