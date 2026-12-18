# net7: more data, and Chess960 starts

Plan of 2026-12-18. State: the generator is ready (`CHESS960_SHARE`); **no data generated,
nothing trained yet**. Runs on the training machine (Ubuntu, `~/nnue-data`); the owner starts
generation and training. How round r6 and net6 were made: [NET6_ENDGAME.md](NET6_ENDGAME.md).

**Optional.** Engine 2.0.0 ships with net6, and nothing waits on net7.

## Why

- Chess960 is new in 2.0.0, and no earlier round has a Chess960 start. How net6 plays there
  has not been measured. After the opening the positions look like ordinary ones, so a large
  weakness is not expected.
- More data has been the largest source of strength so far. The gain of this round cannot be
  predicted; only the match (step 5) tells.

Not reasons:
- H. G. Muller's pending answer about the FEN. The network sees pieces on squares, not the
  text of a FEN, and engine 2.0.0 reads the 1.x form too, so r4o and r6 stay usable. Other
  letters or fields need no retraining; other rules of play might.
- The promotion rule of 2.0.0 (M, C, A only for an army that starts with one). r6 was played
  under the old one. The effect is expected to be small: the search applies the rules, the
  network only scores positions.

## How much data

net6 was trained on ~67 M positions (r4o 22.4 M + r6 ~45 M as planned; `train.sh` prints the
exact count). The trainer takes fewer than 115 M (uint32 feature index).

| New | Total | Generation | Training, 20 epochs | |
|---|---|---|---|---|
| 20 M | 87 M | ~12 h | ~10 h | the gain may drown in the noise |
| **40–45 M** | **107–112 M** | **24–27 h** | **~13 h** | **the choice** |
| over 47 M | over 115 M | from 29 h | from 14 h | the trainer needs a wider index first |

Generation at the r6 pilot's 1.66 M positions/h, training by `train.sh`'s formula (21.6 s per
million per epoch), memory ~17 GB. If `train.sh` shows more than 67 M for net6, add less.

## The mix (shares of games)

| Games | Share | Setting |
|---|---|---|
| orthodox, the usual start | 15 % | the rest |
| orthodox, Chess960 start | 15 % | `CHESS960_SHARE=0.15` |
| orthodox against variant | 35 % | `MIXED_SHARE=0.35` |
| variant against variant | 35 % | `ANY_SHARE=0.35` |

Teacher net6, depth 7, every game played out (`WIN_SCORE=0`) as in r6. The Chess960 starts
have both armies on the same home rank, castling both ways, and 6-10 random plies like the
usual start.

## Steps

1. Build and check:
   ```sh
   cd ~/MaharajahCXX && git pull     # a branch or main that has tools/nnue/NET7.md
   cmake --build build-release -j
   tools/nnue/check.sh
   ls ~/nnue-data/nets/net6.nnue
   ```
2. Pilot, 1 hour, in tmux. It has its own directory and seeds:
   ```sh
   ROUND=r7p NET=net6 WIN_SCORE=0 CUSTOM_SHARE=0 CHESS960_SHARE=0.15 MIXED_SHARE=0.35 ANY_SHARE=0.35 \
     SEED_BASE=70000 tools/nnue/gen.sh 1
   python3 tools/nnue/data_mix.py "$HOME/nnue-data/r4o/chunk_*.txt" "$HOME/nnue-data/r6/chunk_*.txt"
   python3 tools/nnue/data_mix.py "$HOME/nnue-data/r7p/chunk_*.txt"
   ```
   `gen.sh` prints the positions per hour: hours for the main run = 42 / that number (in M/h).
   `data_mix.py` counts Chess960 games as orthodox-orthodox, and the shares its `--pilot`
   prints even out the kinds; r7 uses the table above instead.
3. Main run (25 hours at 1.66 M/h; put in the pilot's number):
   ```sh
   ROUND=r7 NET=net6 WIN_SCORE=0 CUSTOM_SHARE=0 CHESS960_SHARE=0.15 MIXED_SHARE=0.35 ANY_SHARE=0.35 \
     SEED_BASE=80000 GAMES_PER_CHUNK=20000 tools/nnue/gen.sh 25
   ```
   Run it again with fewer hours to add more; it continues after the last chunk. `SEED_BASE`
   must differ from r6's (50000), or the starts repeat.
4. Train on r4o + r6 + r7 (the default globs; `r7p` is not among them):
   ```sh
   tools/nnue/train.sh net7
   ```
   After a power cut, the same command continues from the last finished epoch.
5. Check net7 against net6: classic chess and armies, then the endgames and armies as in
   NET6_ENDGAME.md steps 4 and 6.
   ```sh
   SPRT=0,10 PAIRS=3000 tools/nnue/match_nets.sh net7 net6
   ```
6. Ship as in NET6_ENDGAME.md step 7, only if net7 wins.

## Open

- `tools/match.py` draws only the usual start and generated armies, so there is no match from
  Chess960 starts yet. The frozen tool of `match_nets.sh` predates Chess960 castling; such a
  match needs a 2.0.0 build on both sides.
- The monorepo's copy of these sources (`Maharajah_ffi/src`) gets the new start with the next
  engine sync. The app does not use it.
