#!/usr/bin/env sh
set -eu

engine_path="$1"

# Run a command with a wall-clock bound. Prefer coreutils `timeout`/`gtimeout`,
# but fall back to a POSIX watchdog because stock macOS ships neither, which
# used to make the EOF check below fail spuriously ("command not found").
if command -v timeout >/dev/null 2>&1; then
  timeout_cmd=timeout
elif command -v gtimeout >/dev/null 2>&1; then
  timeout_cmd=gtimeout
else
  timeout_cmd=
fi

run_bounded() {
  secs="$1"
  shift
  if [ -n "$timeout_cmd" ]; then
    "$timeout_cmd" "$secs" "$@"
    return $?
  fi
  # A background command of a non-interactive shell reads /dev/null unless its input is
  # redirected: hand it the caller's stdin (the pipe of commands) through fd 3.
  exec 3<&0
  "$@" <&3 3<&- &
  cmd_pid=$!
  exec 3<&-
  ( sleep "$secs"; kill "$cmd_pid" 2>/dev/null ) &
  watcher_pid=$!
  if wait "$cmd_pid" 2>/dev/null; then
    status=0
  else
    status=$?
  fi
  kill "$watcher_pid" 2>/dev/null || true
  wait "$watcher_pid" 2>/dev/null || true
  return "$status"
}
output="$(printf 'uci\nisready\nposition startpos\ngo depth 1\nquit\n' | "$engine_path")"
perft_output="$(printf 'position startpos\ngo perft 3\nquit\n' | "$engine_path")"
stalemate_output="$(printf 'uci\nisready\nposition fen k7/2Q5/1K6/8/8/8/8/8 b - - 0 1\ngo depth 1\nquit\n' | "$engine_path")"

printf '%s\n' "$output" | grep -q '^id name Maharajah '
printf '%s\n' "$output" | grep -q '^id author '
printf '%s\n' "$output" | grep -q '^uciok$'
printf '%s\n' "$output" | grep -q '^readyok$'
printf '%s\n' "$output" | grep -q '^bestmove '
printf '%s\n' "$stalemate_output" | grep -q '^bestmove (none)$'
printf '%s\n' "$perft_output" | grep -q '^e2e4: 600$'
printf '%s\n' "$perft_output" | grep -q '^Nodes searched: 8902$'

if printf '%s\n' "$output" | grep -q 'Hash table is initial'; then
  echo "uci_smoke failed: unexpected non-UCI log line in stdout" >&2
  exit 1
fi

if printf '%s\n' "$stalemate_output" | grep -q 'Hash table is initial'; then
  echo "uci_smoke failed: unexpected non-UCI log line in stalemate stdout" >&2
  exit 1
fi

# EOF on stdin without an explicit "quit" must terminate the engine (it used
# to busy-loop on the closed pipe at 100% CPU).
if ! printf 'uci\nisready\n' | run_bounded 5 "$engine_path" >/dev/null 2>&1; then
  echo "uci_smoke failed: engine did not exit on stdin EOF" >&2
  exit 1
fi

# "isready" during a search is answered without stopping it, and "go infinite" holds
# its move until "stop": king against king is searched out at once, yet "readyok"
# comes before "bestmove".
infinite_output="$( (printf 'position fen 8/8/8/4k3/8/8/4K3/8 w - - 0 1\ngo infinite\n'; sleep 1; printf 'isready\n'; sleep 1; printf 'stop\nquit\n') | "$engine_path")"
infinite_order="$(printf '%s\n' "$infinite_output" | grep -E '^(readyok|bestmove )' | cut -c1-8 | tr '\n' ' ')"
if [ "$infinite_order" != "readyok bestmove " ]; then
  echo "uci_smoke failed: go infinite / isready gave '$infinite_order'" >&2
  exit 1
fi

# A nonzero Seed repeats a weak level's choices; without it every engine seeds itself
# from the system (EngineConfigTests: fresh_engines_seed_their_random_stream_differently).
printf '%s\n' "$output" | grep -q '^option name Seed '
seeded_moves() {
  { printf 'setoption name Skill Level value 1\nsetoption name Seed value 7\n'
    i=0; while [ $i -lt 8 ]; do printf 'position startpos\ngo depth 3\n'; i=$((i + 1)); done
    printf 'quit\n'; } | "$engine_path" | grep '^bestmove ' | tr '\n' ' '
}
if [ "$(seeded_moves)" != "$(seeded_moves)" ]; then
  echo "uci_smoke failed: the same Seed gave different moves" >&2
  exit 1
fi

if printf '%s\n' "$output" | grep -q '^bestmove a8a8$'; then
  echo "uci_smoke failed: invalid null bestmove from non-terminal position" >&2
  exit 1
fi

# xboard: the handshake, a game move, and "?" / EOF on a real stdin
xboard_output="$(printf 'xboard\nprotover 2\nnew\nsd 2\nusermove e2e4\nping 1\nquit\n' | "$engine_path")"
printf '%s\n' "$xboard_output" | grep -q '^feature .*done=1'
printf '%s\n' "$xboard_output" | grep -q '^move '
printf '%s\n' "$xboard_output" | grep -q '^pong 1$'

move_now_output="$( (printf 'xboard\nprotover 2\nnew\nforce\ngo\n'; sleep 1; printf '?\n'; sleep 1; printf 'quit\n') | run_bounded 5 "$engine_path")"
if ! printf '%s\n' "$move_now_output" | grep -q '^move '; then
  echo "uci_smoke failed: xboard '?' did not make the engine move" >&2
  exit 1
fi

# EOF while the engine thinks (40 moves in 5 minutes: seconds per move) ends it
if ! printf 'xboard\nprotover 2\nnew\nforce\ngo\n' | run_bounded 5 "$engine_path" >/dev/null 2>&1; then
  echo "uci_smoke failed: xboard engine did not exit on stdin EOF during a search" >&2
  exit 1
fi
