#include "../headers/Evaluator.h"
#include "../headers/Bitboard.h"
#include "../headers/Evaluation.h"

#include <algorithm>
#include <cstddef>

namespace maharajah {

namespace {

struct EvalMasks {
  std::array<u64, 64> file{ };
  std::array<u64, 64> isolated{ };
  // squares in front of a pawn on its own and the adjacent files
  std::array<std::array<u64, 64>, 2> passed{ };
};

constexpr u64 file_mask(const int file) {
  u64 mask{ };
  if(file < 0 || file > 7)
    return mask;
  for(int row{ }; row < 8; ++row)
    mask |= one << (row * 8 + file);
  return mask;
}

constexpr u64 row_mask(const int row) {
  return u64{ 0xFF } << (row * 8);
}

constexpr EvalMasks make_eval_masks() {
  EvalMasks masks{ };

  for(int row{ }; row < 8; ++row) {
    for(int file{ }; file < 8; ++file) {
      const int square = row * 8 + file;
      const u64 neighbours = file_mask(file - 1) | file_mask(file + 1);

      masks.file[square] = file_mask(file);
      masks.isolated[square] = neighbours;
      masks.passed[white][square] = neighbours | file_mask(file);
      masks.passed[black][square] = neighbours | file_mask(file);

      // white pawns advance towards row 0, black pawns towards row 7
      for(int other{ row }; other < 8; ++other)
        masks.passed[white][square] &= ~row_mask(other);
      for(int other{ 0 }; other <= row; ++other)
        masks.passed[black][square] &= ~row_mask(other);
    }
  }

  return masks;
}

constexpr EvalMasks eval_masks = make_eval_masks();

int piece_material_value(const Pieces piece) {
  return Evaluation::piece_value[piece];
}

int attacker_count_on_square(const BoardState& state, const Squares square, const Colors side) {
  const u64 occupancy = state.occupancies[both];
  const AttackerGroups attackers(state.bitboards, side);

  // the groups' attack sets never overlap, so a compound piece reaching the square is
  // counted once, in the set its move falls in
  return count_bits(attack_tables.pawn[opponent(side)][square] & attackers.pawns) + count_bits(attack_tables.knight[square] & attackers.knight_movers) +
         count_bits(get_bishop_attacks(square, occupancy) & attackers.diagonal_movers) +
         count_bits(get_rook_attacks(square, occupancy) & attackers.line_movers) + count_bits(attack_tables.king[square] & attackers.king);
}

int least_attacker_value_on_square(const BoardState& state, const Squares square, const Colors side) {
  const auto& bb = state.bitboards;
  const u64 occupancy = state.occupancies[both];

  if(attack_tables.pawn[opponent(side)][square] & bb[colored(P, side)])
    return piece_material_value(P);
  // cheapest first: N < B < A < R < C < Q < M < K
  for(const Pieces piece : { N, B, A, R, C, Q, M, K }) {
    const Pieces own = colored(piece, side);
    if(get_piece_attacks(own, square, occupancy) & bb[own])
      return piece_material_value(own);
  }

  return 0;
}

// Pieces with the same material class share the penalty divisors.
enum class SafetyClass { heavy, rook, minor, pawn };

// The piece safety penalty of a class, as divisors of the piece's material value.
struct SafetyDivisors {
  // base penalty for an attacked piece
  int defended;
  int undefended;
  // per attacker more than defenders
  int outnumbered;
  // the penalty is capped at value * cap_numerator / cap_denominator
  int cap_numerator;
  int cap_denominator;
};

// indexed by SafetyClass
constexpr std::array<SafetyDivisors, 4> safety_divisors{ {
    { 10, 4, 14, 2, 5 }, // heavy
    { 12, 5, 18, 1, 3 }, // rook
    { 14, 6, 18, 1, 4 }, // minor
    { 18, 10, 18, 1, 5 }, // pawn
} };

SafetyClass safety_class(const Pieces piece) {
  switch(piece) {
  case Q:
  case q:
  case M:
  case m:
    return SafetyClass::heavy;
  case R:
  case r:
  case C:
  case c:
    return SafetyClass::rook;
  case P:
  case p:
    return SafetyClass::pawn;
  default:
    return SafetyClass::minor;
  }
}

} // namespace

int Evaluator::piece_safety_penalty(const BoardState& state, const Pieces piece, const Squares square) {
  if(piece == K || piece == k)
    return 0;

  const Colors own_side = piece_color(piece);
  const Colors enemy_side = opponent(own_side);
  const int enemy_attackers = attacker_count_on_square(state, square, enemy_side);

  if(enemy_attackers == 0)
    return 0;

  const int own_defenders = attacker_count_on_square(state, square, own_side);
  const bool defended = own_defenders > 0;
  const int material_value = piece_material_value(piece);
  const int least_attacker_value = least_attacker_value_on_square(state, square, enemy_side);
  const SafetyDivisors& divisors = safety_divisors[static_cast<std::size_t>(safety_class(piece))];

  int penalty = material_value / (defended ? divisors.defended : divisors.undefended);

  if(enemy_attackers > own_defenders)
    penalty += (material_value * (enemy_attackers - own_defenders)) / divisors.outnumbered;

  if(!defended)
    penalty += material_value / 12;

  // attacked by a cheaper piece, which would win material by capturing
  if(least_attacker_value > 0 && least_attacker_value < material_value) {
    const int exchange_gain = material_value - least_attacker_value;
    penalty += exchange_gain / 10;

    if(!defended)
      penalty += exchange_gain / 12;
    else if(enemy_attackers >= own_defenders)
      penalty += exchange_gain / 16;
  }

  return std::min(penalty, material_value * divisors.cap_numerator / divisors.cap_denominator);
}

int Evaluator::game_phase_score(const BoardState& state) {
  int score{ };

  for(const Pieces piece : { N, B, R, Q, A, C, M }) {
    score += (count_bits(state.bitboards[piece]) + count_bits(state.bitboards[colored(piece, black)])) * Evaluation::piece_value[piece];
  }

  return score;
}

namespace {

constexpr auto opening_flat = flat_weights(opening);
constexpr auto endgame_flat = flat_weights(endgame);

// position of `weight`, a member of the opening weights, in the flat array
std::size_t weight_index(const int& weight) {
  const auto offset = reinterpret_cast<const std::byte*>(&weight) - reinterpret_cast<const std::byte*>(&Evaluation::weights[opening]);
  return static_cast<std::size_t>(offset) / sizeof(int);
}

// +1 for white, -1 for black: the score is white's
constexpr int sign_of(const Colors color) {
  return color == white ? 1 : -1;
}

// Adds up the terms of one piece, from its owner's point of view. With `traced`, also
// counts how often each weight enters white's score (see EvalTrace).
template <bool traced>
struct PieceTerms {
  int sign;
  EvalTrace* trace;
  int opening_score{ };
  int endgame_score{ };

  // `weight` is a member of the opening weights; its endgame twin sits at the same offset
  void add(const int& weight, const int count = 1) {
    const std::size_t offset = weight_index(weight);
    opening_score += count * opening_flat[offset];
    endgame_score += count * endgame_flat[offset];
    if constexpr(traced)
      trace->coefficients[offset] += sign * count;
  }

  // a value that is not tuned, the same in both phases
  void add_fixed(const int value) {
    opening_score += value;
    endgame_score += value;
    if constexpr(traced)
      trace->fixed += sign * value;
  }
};

template <bool traced>
void add_piece_terms(PieceTerms<traced>& terms, const BoardState& state, const Pieces piece, const Squares square) {
  const EvalWeights& weights = Evaluation::weights[opening];
  const Colors color = piece_color(piece);
  // the piece as a white one: P, N, B, ...
  const Pieces kind = color == white ? piece : to_piece(piece - PieceCount::per_side);
  // its square seen from its own side
  const int index = color == white ? square : Evaluation::mirror_score[square];

  const u64 occupancy = state.occupancies[both];
  const u64 own_pieces = state.occupancies[color];
  const u64 own_pawns = state.bitboards[colored(P, color)];
  const u64 enemy_pawns = state.bitboards[colored(P, opponent(color))];
  const u64 file = eval_masks.file[square];

  const auto add_positional = [&](const PieceKind table) { terms.add(weights.positional[table][index]); };
  // attacked squares above (or below) the number that scores 0
  const auto add_mobility = [&](const u64 attacks, const int unit, const int& weight) { terms.add(weight, count_bits(attacks) - unit); };
  // semi-open: no own pawn on the piece's file; open: no pawn at all
  const auto add_open_file = [&](const int& semi_open, const int& open) {
    if(!(own_pawns & file))
      terms.add(semi_open);
    if(!((own_pawns | enemy_pawns) & file))
      terms.add(open);
  };

  if(kind == K)
    terms.add_fixed(Evaluation::king_material);
  else
    terms.add(weights.material[static_cast<std::size_t>(kind)]);

  // 0 for a king
  terms.add_fixed(-Evaluator::piece_safety_penalty(state, piece, square));

  switch(kind) {
  case P:
    add_positional(pawn_kind);
    if(const int pawns_on_file = count_bits(own_pawns & file); pawns_on_file > 1)
      terms.add(weights.double_pawn, pawns_on_file - 1);
    if(!(own_pawns & eval_masks.isolated[square]))
      terms.add(weights.isolated_pawn);
    if(!(enemy_pawns & eval_masks.passed[color][square]))
      terms.add(weights.passed_pawn[static_cast<std::size_t>(Evaluation::rank_of(index))]);
    break;
  case N:
    add_positional(knight_kind);
    add_mobility(attack_tables.knight[square] & ~own_pieces, Evaluation::knight_unit, weights.knight_mobility);
    break;
  case B:
    add_positional(bishop_kind);
    add_mobility(get_bishop_attacks(square, occupancy), Evaluation::bishop_unit, weights.bishop_mobility);
    break;
  case R:
    add_positional(rook_kind);
    add_mobility(get_rook_attacks(square, occupancy), Evaluation::rook_unit, weights.rook_mobility);
    add_open_file(weights.rook_semi_open_file, weights.rook_open_file);
    break;
  case Q:
    add_positional(queen_kind);
    add_mobility(get_queen_attacks(square, occupancy), Evaluation::queen_unit, weights.queen_mobility);
    break;
  // compound pieces: the positional value is the sum of their components
  case A:
    add_positional(bishop_kind);
    add_positional(knight_kind);
    add_mobility(get_archbishop_attacks(square, occupancy), Evaluation::bishop_unit + 4, weights.archbishop_mobility);
    break;
  case C:
    add_positional(rook_kind);
    add_positional(knight_kind);
    add_mobility(get_chancellor_attacks(square, occupancy), Evaluation::queen_unit - 1, weights.chancellor_mobility);
    break;
  case M:
    add_positional(queen_kind);
    add_positional(knight_kind);
    add_mobility(get_amazon_attacks(square, occupancy), Evaluation::queen_unit + 4, weights.amazon_mobility);
    break;
  case K:
    add_positional(king_kind);
    add_open_file(weights.king_semi_open_file, weights.king_open_file);
    terms.add(weights.king_shield, count_bits(attack_tables.king[square] & own_pieces));
    break;
  default:
    break;
  }
}

// The classic evaluation from white's point of view, before the tempo bonus. `trace` is
// filled when `traced`, else unused.
template <bool traced>
int white_score(const BoardState& state, EvalTrace* trace) {
  int opening_score{ };
  int endgame_score{ };
  const auto add_to_score = [&](const PieceTerms<traced>& terms) {
    opening_score += terms.sign * terms.opening_score;
    endgame_score += terms.sign * terms.endgame_score;
  };

  for(Pieces piece{ P }; piece <= k; ++piece) {
    for(u64 pieces = state.bitboards[piece]; pieces;) {
      PieceTerms<traced> terms{ .sign = sign_of(piece_color(piece)), .trace = trace };
      add_piece_terms(terms, state, piece, pop_ls1b(pieces));
      add_to_score(terms);
    }
  }

  for(const Colors color : { white, black }) {
    if(count_bits(state.bitboards[colored(B, color)]) < 2)
      continue;
    PieceTerms<traced> terms{ .sign = sign_of(color), .trace = trace };
    terms.add(Evaluation::weights[opening].bishop_pair);
    add_to_score(terms);
  }

  // tapered between the opening and endgame scores by the material on the board
  const int phase = Evaluator::phase(state);
  if constexpr(traced)
    trace->phase = phase;
  return (opening_score * phase + endgame_score * (Evaluator::phase_range - phase)) / Evaluator::phase_range;
}

} // namespace

int Evaluator::phase(const BoardState& state) {
  return std::clamp(game_phase_score(state), Evaluation::endgame_phase_score, Evaluation::opening_phase_score) - Evaluation::endgame_phase_score;
}

int Evaluator::evaluate(const BoardState& state) {
  const int score = white_score<false>(state, nullptr) + (state.side == white ? Evaluation::tempo_bonus : -Evaluation::tempo_bonus);
  return state.side == white ? score : -score;
}

int Evaluator::evaluate_white(const BoardState& state, EvalTrace& trace) {
  trace = EvalTrace{ };
  return white_score<true>(state, &trace);
}

} // namespace maharajah
