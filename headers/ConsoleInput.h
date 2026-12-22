#pragma once

namespace maharajah {

// true when a line of input (std::cin) is waiting, so a running search can react to "stop"
[[nodiscard]] bool input_waiting();

} // namespace maharajah
