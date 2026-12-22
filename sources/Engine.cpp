#include "../headers/Engine.h"
#include "../headers/Bitboard.h"
#include "../headers/Clock.h"

#include <random>

namespace maharajah {

void TimeControl::set_movetime(const int movetime_ms) {
  reset();
  if(movetime_ms <= 0)
    return;

  starttime = now_ms();
  stoptime = starttime + movetime_ms;
  timeset = true;
}

unsigned int Random::entropy_seed() {
  std::random_device device;
  const unsigned int entropy = device();
  // xorshift never leaves the zero state
  return entropy ? entropy : seed;
}

Engine::Engine() {
  // weaker skill levels pick among near-best moves with this stream; seeding it
  // from the system makes a fresh engine (an app start, a site page load) vary
  // its first game. Tools that need repeatable games set the state themselves.
  random.state = Random::entropy_seed();
  (void)board.parse_fen(Fen::start_position);
  nnue.load_default_weights();
}

std::expected<void, std::string_view> Engine::set_position(const std::string_view fen) {
  if(const auto parsed = board.parse_fen(fen); !parsed)
    return parsed;

  // every search path locates the kings, so exactly one per side is required
  if(count_bits(board.state.bitboards[K]) != 1 || count_bits(board.state.bitboards[k]) != 1) {
    (void)board.parse_fen(Fen::start_position);
    return std::unexpected("invalid position: each side needs exactly one king");
  }

  return { };
}

bool Engine::apply_move(const std::string_view move) {
  const Move parsed = board.parse_move(move);
  if(!parsed)
    return false;

  board.remember_position();
  if(!board.make_move(parsed, TypeMove::all_moves)) {
    board.forget_position();
    return false;
  }

  return true;
}

} // namespace maharajah
