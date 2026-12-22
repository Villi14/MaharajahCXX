#include "../headers/ConsoleInput.h"

#include <iostream>
#include <streambuf>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <sys/select.h>
#  include <unistd.h>
#endif

using namespace std;

namespace maharajah {

namespace {

// the console input buffer, before any redirection (tests swap std::cin's buffer)
streambuf* const console_input = cin.rdbuf();

} // namespace

bool input_waiting() {
  streambuf* const input = cin.rdbuf();
  if(input->in_avail() > 0)
    return true;
  if(input != console_input)
    return false;

#if defined(_WIN32)
  static const HANDLE handle = GetStdHandle(STD_INPUT_HANDLE);
  static DWORD mode{ };
  static const bool pipe = !GetConsoleMode(handle, &mode);
  DWORD available{ };
  if(pipe)
    return !PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr) || available > 0;
  GetNumberOfConsoleInputEvents(handle, &available);
  return available > 1;
#else
  fd_set read_fds;
  FD_ZERO(&read_fds);
  FD_SET(STDIN_FILENO, &read_fds);
  timeval timeout{ };
  select(STDIN_FILENO + 1, &read_fds, nullptr, nullptr, &timeout);
  return FD_ISSET(STDIN_FILENO, &read_fds);
#endif
}

} // namespace maharajah
