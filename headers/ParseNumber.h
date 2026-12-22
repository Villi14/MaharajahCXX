#pragma once

#include <algorithm>
#include <charconv>
#include <string_view>

namespace maharajah {

// The number at the start of `text` after any spaces; 0 when there is none, as atoi.
template <typename Number = int>
[[nodiscard]] Number parse_number(std::string_view text) {
  text.remove_prefix(std::min(text.find_first_not_of(' '), text.size()));
  Number value{ };
  std::from_chars(text.data(), text.data() + text.size(), value);
  return value;
}

} // namespace maharajah
