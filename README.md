<p align="center">
  <img src="assets/icon.png" alt="Maharajah" width="128" height="128">
</p>

# Maharajah

C++ chess engine with UCI support and a C interface for app integrations, ported from
MaharajahC. The app, the site and the server use a copy of it, `Maharajah_ffi/src` in the
Maharajah monorepo. Besides standard chess it plays **compound (fairy) pieces** throughout move
generation, SEE, evaluation and draw rules.

It is the engine of the game **Maharajah**: chess on the ordinary board in which each
player builds an army from 39 points, with three compound pieces besides the orthodox ones.
Play it at [maharajah.one](https://maharajah.one), see the
[rules](https://maharajah.one/rules.html) and
[why the game has exactly these pieces](https://maharajah.one/piece-geometry.html).

Binaries for Linux, Windows and macOS are on the
[releases page](https://github.com/Villi14/MaharajahCXX/releases). The engine is small: a
single file with the network built in, about 2 MB on Windows and macOS and 4.3 MB on Linux
(statically linked), and no separate network file to download; the network itself is 1.7 MB,
where many NNUE engines carry networks of tens of megabytes. At full strength the
engine plays at about 3075 on the CCRL Blitz scale (version 1.4.0, one thread, the SSE2 `x64`
build; `x64-avx2` is about 18 % faster and somewhat stronger); the levels
and how they were measured are in [STRENGTH.md](STRENGTH.md).
On the official CCRL Blitz list version 1.3.2 is rated **3033** ± 24 after 478 games, one core:
[Maharajah 1.3.2 on CCRL Blitz](https://computerchess.org.uk/404/cgi/engine_details.cgi?print=Details&each_game=1&eng=Maharajah%201.3.2%2064-bit#Maharajah_1_3_2_64-bit).
On CCRL 40/15 version 1.7.0 is rated **3127** ± 25 after 356 games:
[Maharajah 1.7.0 on CCRL 40/15](https://computerchess.org.uk/4040/cgi/engine_details.cgi?print=Details&each_game=0&eng=Maharajah%201.7.0%2064-bit#Maharajah_1_7_0_64-bit).
The [Computer Chess Index](https://computer-chess-index.github.io/cci/EngineDetails.html?engine=Maharajah) tests every release; its figures, on a scale of its own, are in
[RATING_LISTS.md](RATING_LISTS.md).

The compound pieces:

- `A` / `a` — Archbishop (bishop + knight)
- `C` / `c` — Chancellor (rook + knight)
- `M` / `m` — Amazon / "Maharajah" (queen + knight)

Rules are decided per side, and the FEN carries them in H. G. Muller's form (since 1.8.0):

- `D` / `d` in the placement — a pawn that has never moved and so may still double-step,
  from whatever rank its army started on. A plain `P` / `p` may not.
- field 7 — the promotion pieces of both sides, uppercase for White, e.g. `QRBNMCAqrbn`.
  A side listing `QRBNMCA` may promote to A/C/M; a free-placement army does so only if it
  started with at least one of them.
- castling — only the castling field decides (a free-placement army has no rights).

Ordinary chess is written in the usual six fields. Without field 7 a side with `D` / `d`
double-steps by them and a side without by rank 2 / 7; a side promotes to A/C/M if it holds
one of them. The form of 1.7 and earlier is still read: field 7 `V` / `v` / `-` (the sides playing
variant rules: A/C/M promotion, no castling) and field 8 (those sides' unmoved pawns,
e.g. `c3e3`).

Search: iterative deepening PVS with aspiration windows, a lockless transposition table
shared by Lazy SMP threads, null-move pruning (only with at least two pieces besides king
and pawns, against zugzwang), reverse futility pruning, internal iterative reduction, check
extension, late-move reductions, futility, late-move and losing-capture pruning (moves that
give check are kept), the improving flag (late quiet moves pruned and reduced more when the
static evaluation is not above that of two plies ago), killer/history ordering with losing captures last, and SEE-pruned
quiescence. Strength is set with `difficulty 1..5` (the level shown to players)
or the lower-level `skill 1..10`.

Evaluation: an NNUE network compiled into the engine (`nets/net8.nnue`: 18 piece kinds ×
64 squares → 768 × 2 perspectives → SCReLU → 1, the compound pieces as inputs of their
own), trained only on the engine's own self-play. The classic hand-written evaluation
remains as a fallback.

## Credits

The engine is based on **BBC (Bitboard Chess Engine)** by Maksim Korzh, specifically the
reference version [`bbc_1.2.c`](https://github.com/maksimKorzh/bbc/blob/master/src/old_versions/bbc_1.2.c),
and on his video series
[Bitboard CHESS ENGINE in C](https://www.youtube.com/playlist?list=PLmN0neTso3Jxh8ZIylk74JpwfiWNI76Cs).

The path: BBC 1.2 → [MaharajahC](https://github.com/Villi14/MaharajahC) → this C++ port → NNUE.
The bit-packed move encoding, magic bitboards, MVV-LVA / killer / history ordering, PVS,
null-move pruning, LMR and the aspiration window all originate in BBC. Added on top: the
compound pieces, the per-side variant rules, the self-trained NNUE, Lazy SMP and C++23.

The SIMD row add, subtract and copy of the NNUE accumulator
([headers/NnueSimd.h](headers/NnueSimd.h)) are adapted from `simd.h` of the
[nnue library](https://github.com/jdart1/nnue) by Jon Dart, author of the Arasan chess engine.

## Build Commands

```sh
cmake -S . -B build                          # Release by default
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug # asserts enabled
cmake -S . -B build -DMAHARAJAH_SANITIZE=ON  # ASan + UBSan
cmake --build build
```

`-DMAHARAJAH_BUILD_TESTS=OFF` builds only the engine: no googletest, no tests, no tools.
`-DMAHARAJAH_BUILD_TOOLS=ON` beside it adds the command-line tools (`maharajah_tool`,
`maharajah_texel`) without googletest.

### Linux ARM64 (cross-compiled)

With the `aarch64-linux-gnu` toolchain (`g++-aarch64-linux-gnu` on Debian/Ubuntu):

```sh
cmake -S . -B build-linux-arm64 -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
      -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++
cmake --build build-linux-arm64 -j
```

The NNUE uses NEON there. The tests are aarch64 binaries too, so they run on an ARM64
machine (or under `qemu-aarch64`).

### Linux x64 (cross-compiled)

With the `x86_64-linux-gnu` toolchain (`g++-x86-64-linux-gnu` on Debian/Ubuntu), e.g. on
an ARM64 host:

```sh
cmake -S . -B build-linux-x64 -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
      -DCMAKE_CXX_COMPILER=x86_64-linux-gnu-g++ \
      -DCMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE=PRE_TEST
cmake --build build-linux-x64 -j
```

`PRE_TEST` lists the tests when `ctest` runs instead of right after the build, which
would run the x64 test binary on the build host. The NNUE uses SSE2 by default; add
`-DCMAKE_CXX_FLAGS=-mavx2` for the AVX2 path (the binaries then need an AVX2 CPU).

### Windows x64

With Visual Studio 2026 (the "Desktop development with C++" workload):

```sh
cmake -S . -B build-x64 -G "Visual Studio 18 2026" -A x64
cmake --build build-x64 --config Release --parallel
./build-x64/tests/Release/MaharajahTESTS.exe
```

The binaries land in `build-x64/sources/Release` (`Maharajah.exe`, `maharajah_ffi.dll`),
`build-x64/tools/Release` and `build-x64/tests/Release`. The NNUE uses SSE2 (MSVC's
`_M_X64`); `-DMAHARAJAH_NATIVE=ON` has no effect with MSVC.

### Windows ARM64

Cross-compiled on an x64 Windows host with Visual Studio 2026 (the "MSVC ARM64 build
tools" component of the Visual Studio Installer):

```sh
cmake -S . -B build-arm64 -G "Visual Studio 18 2026" -A ARM64
cmake --build build-arm64 --config Release --parallel
```

The binaries land in `build-arm64/sources/Release` (`Maharajah.exe`, `maharajah_ffi.dll`),
`build-arm64/tools/Release` and `build-arm64/tests/Release`. The NNUE uses NEON (MSVC's
`_M_ARM64`). An x64 machine cannot run them, so `MaharajahTESTS.exe` is run on the ARM64
device.

### Release binaries

The binaries attached to a GitHub release are built by two scripts, one archive per
target in `dist/`:

```sh
tools/build_release_linux.sh linux-arm64 linux-x64 linux-x64-avx2
tools\build_release_windows.ps1 windows-x64 windows-x64-avx2 windows-arm64   # Developer PowerShell
```

Linux binaries are linked statically, so they run on any distribution; Windows ones use
the static C++ runtime, so they need no Visual C++ Redistributable. `x64` is the SSE2
baseline for any 64-bit x86 CPU, `x64-avx2` needs Haswell / Ryzen or newer
(`-march=x86-64-v3`, `/arch:AVX2`). A target of the host's architecture is tested; another
one is cross-compiled. Each script also runs `go depth 18` from the start position: the
node count must be the same in every build.

## Run

```sh
./build/sources/Maharajah           # UCI engine on stdin/stdout
./build/sources/Maharajah --debug   # prints the board and searches the start position
```

UCI options: `Hash` (4-1024 MB), `Skill Level` (1-10), `Threads` (1-64, default 1; more
than one thread searches faster but is no longer deterministic), `EvalFile` (a `.nnue`
file; `<empty>` restores the built-in network), `UseNNUE` (`false` for the classic
evaluation), `Seed` (0 = default: the random stream behind the weaker skill levels is
seeded from the system, so a fresh engine varies its games; a nonzero value repeats them) and
`UCI_Chess960` (castling written as the king onto its own rook, `e1h1`, also from the orthodox
squares; any other castling is written so anyway, and both forms are read). `go` accepts `depth`, `movetime`,
`wtime`/`btime`/`winc`/`binc`/`movestogo` and `infinite`; a running search stops on `stop`,
answers `isready` without stopping, and keeps any other command until it is over. After
`go infinite` the move is held back until `stop`. The `info` lines carry `nps` and `hashfull`.

The engine also speaks xboard / CECP version 2 (WinBoard, XBoard, Cute Chess, Akhara): the
command `xboard` switches to it for the rest of the session. Features: `ping`, `setboard`
(the engine's FEN, compound pieces, `D`/`d` and the promotion list included), `usermove`, `time`, `analyze`,
`memory` (the hash in MB), `smp` (`cores`), `variants="normal,maharajahd,fischerandom"`, moves in coordinate notation,
and the options `Skill Level`, `UseNNUE`, `EvalFile` and `Seed`. It handles `new`, `force`,
`go`, `playother`, `level`, `st`, `sd`, `time`/`otim`, `?` (move now), `undo`/`remove`,
`result`, `post`/`nopost` and `analyze`/`exit`. Thinking lines give mates as 100000 + moves;
with no legal move on its turn the engine sends the result (`1-0 {White mates}`,
`1/2-1/2 {Stalemate}`) instead of a move. `variant maharajahd` names the game for GUIs that
use H. G. Muller's notation, which is the engine's own FEN: every mix of `D`/`d` and promotion
lists is played as written. `variant fischerandom` is Chess960: the start comes by `setboard`
(X-FEN `KQkq` or Shredder-FEN file letters), and the engine writes castling as the king onto its
own rook (`e1h1`, `c1g1`), as Fairy-Stockfish does; `new` switches that off again. In every
variant a castling move may come as the king onto its rook, as the orthodox king's two-square
move (`e1g1`) or as `O-O` / `O-O-O`; the engine keeps it in its own form, so `undo` replays it.

## C interface

`build/sources/libmaharajah_ffi` exports the `mah_*` functions declared in
[headers/ffi/maharajah_ffi.h](headers/ffi/maharajah_ffi.h), the same API as MaharajahC:

1. `mah_init()`
2. `mah_set_position_startpos()` or `mah_set_position_fen(...)` / `mah_set_position_fen_with_rules(...)`
3. (optional) `mah_set_hash_mb(mb)`, `mah_set_difficulty_level(1..5)`, `mah_set_skill_level(1..10)`, `mah_set_threads(1..64)`
4. (loop) `mah_apply_move(...)`, `mah_game_status()`, `mah_get_fen(...)` and
   `mah_best_move_depth(...)` / `mah_best_move_time(...)`
5. `mah_shutdown()`

`mah_analyze_depth(...)` / `mah_analyze_time(...)` search at full strength and also return
the score, mate distance and depth. The network is managed with `mah_set_eval_mode`,
`mah_load_weights` / `mah_load_weights_from_bytes` / `mah_load_default_weights` /
`mah_unload_weights`, and reported by `mah_get_eval_status`, `mah_get_weights_version` and
`mah_get_nnue_info` (JSON).

`mah_generate_custom_position_fen(side, seed, ...)` generates a custom variant start.

## Browser build

`tools/build_wasm.sh [out_dir]` builds `maharajah_engine.js` + `.wasm` with Emscripten
(`emcc` on `PATH`) into `build-wasm/out`, and beside it `maharajah_engine_nosimd.js` + `.wasm`,
the same module without wasm SIMD for browsers that lack it (it starts on Safari 15 / iOS 15,
the last system of the iPhone 6s). The SIMD module is a drop-in replacement for the module
MaharajahC builds for the web game: an ES6 factory `createMaharajahEngine` exporting the
same `mah_wasm_*` functions plus `mah_wasm_analyze_time` ([headers/wasm/maharajah_wasm.h](headers/wasm/maharajah_wasm.h)),
which return strings instead of filling buffers and are called through `cwrap`:

```js
const engine = await createMaharajahEngine();
engine.cwrap('mah_wasm_init', 'number', [])();
const bestMoveTime = engine.cwrap('mah_wasm_best_move_time', 'string', ['number']);
```

## maharajah_tool

`./build/tools/maharajah_tool` is a command-line tool that drives the engine through the
`mah_*` functions, as MaharajahC's tool does and with the same output:

```sh
maharajah_tool generate [count] [seed]                               # custom start FENs
maharajah_tool selfplay [games] [depth] [max_plies] [seed] [json_path]
maharajah_tool legalmoves <fen>                                      # one move per line
maharajah_tool bench                                                 # small fixed suite
maharajah_tool uci                                                   # UCI subset over mah_*
```

`uci` understands `uci`, `isready`, `ucinewgame`, `setoption` (`Hash`, `Skill Level`,
`UI Difficulty`, `Threads`, `EvalFile`, `UseNNUE`, `Seed`), `position` and `go depth|movetime`, plus `status`, `getfen [fullmove]`
and `legalmoves` (ends with `endmoves`). Maharajah_lab uses it as the engine and match
arbiter against Fairy-Stockfish. A `position` command that extends the previous one only
applies the new moves, so the hash table survives between moves.

`python3 tools/ask_engine.py "<fen>" --level 1-5` asks the UCI engine for its move at
the strength and think time the app uses for that level.

## Tests

```sh
ctest --test-dir build --output-on-failure
./build/tests/MaharajahTESTS --gtest_filter=-*_d6     # skip the slow depth-6 perft cases
```

Perft results are checked against <https://www.chessprogramming.org/Perft_Results> and Stockfish (`go perft N`).

## Links

- [Bitboard CHESS ENGINE in C](https://www.youtube.com/playlist?list=PLmN0neTso3Jxh8ZIylk74JpwfiWNI76Cs), Maksim Korzh's video series on the Chess Programming channel
- <https://en.wikipedia.org/wiki/Bitboard>
- <https://www.chessprogramming.org/Looking_for_Magics>
- <https://rhysre.net/fast-chess-move-generation-with-magic-bitboards.html>
- <https://gekomad.github.io/Cinnamon/BitboardCalculator/>

## License

Released under the [MIT License](LICENSE). The engine derives from the WTFPL-licensed BBC `bbc_1.2.c`
(see [Credits](#credits)); the WTFPL places no restrictions on redistribution, so the derived
work is distributed here under the MIT License.
