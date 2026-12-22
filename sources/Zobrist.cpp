#include "../headers/Zobrist.h"
#include "../headers/Bitboard.h"
#include "../headers/BoardState.h"

namespace maharajah {

const ZobristKeys& ZobristKeys::get() {
  static const ZobristKeys keys = [] {
    ZobristKeys generated{ };
    Random random{ };

    for(auto& piece_keys : generated.piece) {
      for(auto& key : piece_keys)
        key = random.next_u64();
    }

    for(auto& key : generated.en_passant)
      key = random.next_u64();

    for(auto& key : generated.castle)
      key = random.next_u64();

    generated.side = random.next_u64();

    for(auto& key : generated.pawn_unmoved)
      key = random.next_u64();
    return generated;
  }();

  return keys;
}

u64 en_passant_key(const BoardState& state) {
  if(state.en_passant == no_square)
    return 0;
  // the squares a pawn of the other side would attack from there
  const u64 capturers = attack_tables.pawn[opponent(state.side)][state.en_passant] & state.bitboards[colored(P, state.side)];
  return capturers ? ZobristKeys::get().en_passant[state.en_passant] : 0;
}

u64 generate_hash_key(const BoardState& state) {
  const ZobristKeys& keys = ZobristKeys::get();
  u64 final_key{ };

  for(Pieces piece{ P }; piece <= k; ++piece) {
    u64 bitboard = state.bitboards[piece];
    while(bitboard)
      final_key ^= keys.piece[piece][pop_ls1b(bitboard)];
  }

  final_key ^= en_passant_key(state);

  for(u64 unmoved = state.pawn_unmoved; unmoved;)
    final_key ^= keys.pawn_unmoved[pop_ls1b(unmoved)];

  final_key ^= keys.castle[state.castle];

  if(state.side == black)
    final_key ^= keys.side;

  return final_key;
}

} // namespace maharajah
