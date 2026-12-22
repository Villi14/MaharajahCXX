#pragma once

#include <chrono>
#include <cstdint>

namespace maharajah {

// Milliseconds since the first call. 64-bit: an int would overflow after 24.8 days of a
// running server.
[[nodiscard]] inline std::int64_t now_ms() {
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  return duration_cast<milliseconds>(steady_clock::now() - start).count();
}

} // namespace maharajah
