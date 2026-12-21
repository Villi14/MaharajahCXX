#!/usr/bin/env bash
# Trains a network on several data rounds: prints the files and position counts, the
# expected memory and time, asks once, then runs maharajah_nnue_train with mirroring.
# Output $NETS_DIR/NAME.nnue (written after every epoch), log $NETS_DIR/NAME.log.
# Interrupted (power cut, Ctrl-C)? Run the same command again: with NAME.nnue.ckpt there
# the trainer continues after the last finished epoch (same settings and data needed).
#
# Usage: tools/nnue/train.sh NAME
#   DATA=a.txt,b.txt (instead of the globs below)
#   R4O_GLOB="$NNUE_DATA/r4o/chunk_*.txt" (r4's orthodox games) R5_GLOB="$NNUE_DATA/r5/chunk_*.txt"
#   R6_GLOB="$NNUE_DATA/r6/chunk_*.txt" (the armies round, gen.sh WIDE_SHARE / MIXED_SHARE / WALL_SHARE / ANY_SHARE)
#   R7_GLOB="$NNUE_DATA/r7/chunk_*.txt" R7C_GLOB="$NNUE_DATA/r7c/chunk_*.txt" (gen.sh CLASSIC_SHARE=1)
#   EPOCHS=20 THREADS=24 LAMBDA=0.75 SEED=1 HIDDEN=768 DECAY=0.3 MIRROR=1 YES=1 PREPARE=1
#   INIT=$NETS_DIR/net8.nnue.pt (fine-tune: start from a finished network's float weights, same HIDDEN;
#   give it all the data, old and new, or it forgets) RATE=1e-3 (starting rate; lower it for fine-tuning)
# The defaults are net6's recipe (r4o + r6) plus rounds 5 and 7 where they exist. A glob
# that matches nothing is skipped, so a round missing from $NNUE_DATA is left out silently:
# check the file list printed below. (net5a's n3d7 and r4's chunks were deleted 2026-11-21.)
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"

NAME="${1:-}"
[[ -n "$NAME" ]] || die "usage: $0 NAME"
OUT="$NETS_DIR/${NAME%.nnue}.nnue"
LOG="$NETS_DIR/${NAME%.nnue}.log"
RESUME=0
if [[ -f "$OUT.ckpt" ]]; then
  RESUME=1
  echo "$OUT.ckpt found: continuing the interrupted run (same settings and data as before)"
else
  [[ ! -e "$OUT" ]] || die "$OUT exists"
fi
EPOCHS="${EPOCHS:-20}" LAMBDA="${LAMBDA:-0.75}" SEED="${SEED:-1}" HIDDEN="${HIDDEN:-768}"
DECAY="${DECAY:-0.3}" MIRROR="${MIRROR:-1}" INIT="${INIT:-}" RATE="${RATE:-0.001}"
[[ -z "$INIT" ]] || need_file "$INIT"

need_file "$TRAIN"
check_release

if [[ -n "${DATA:-}" ]]; then
  IFS=, read -r -a files <<<"$DATA"
else
  shopt -s nullglob
  # shellcheck disable=SC2206 # the globs are meant to expand
  files=(${R4O_GLOB:-$NNUE_DATA/r4o/chunk_*.txt} ${R5_GLOB:-$NNUE_DATA/r5/chunk_*.txt}
         ${R6_GLOB:-$NNUE_DATA/r6/chunk_*.txt} ${R7_GLOB:-$NNUE_DATA/r7/chunk_*.txt}
         ${R7C_GLOB:-$NNUE_DATA/r7c/chunk_*.txt})
  shopt -u nullglob
fi
(( ${#files[@]} > 0 )) || die "no data files"

echo "data:"
total=0
for f in "${files[@]}"; do
  need_file "$f"
  # a file cut off by a stopped generator ends in half a line, on which the trainer aborts
  tail -n 1 "$f" | grep -qE '^[^;]+;-?[0-9]+;(0\.0|0\.5|1\.0)$' ||
    die "$f ends in an incomplete line; trim it: sed -i '\$d' $f"
  n=$(wc -l <"$f")
  total=$((total + n))
  printf '  %12d  %s\n' "$n" "$f"
done
millions=$(awk -v n="$total" 'BEGIN { printf "%.1f", n / 1e6 }')
# memory: ~64 bytes a position (21 pieces x 2 + 22) and a margin; 1.0 GB measured on 3.6 M.
# time: 10 s per epoch on 3.4 M (2026-12-20, 24 threads, turbo off; 74 s before the trainer
# computed its steps directly)
memory=$(awk -v m="$millions" 'BEGIN { printf "%.0f", m * 0.07 + 2 }')
available=$(awk '/MemAvailable/ { printf "%.0f", $2 / 1048576 }' /proc/meminfo)
echo "total $millions M positions; memory ≈ $memory GB (available $available GB);" \
     "time ≈ $(awk -v m="$millions" -v e="$EPOCHS" 'BEGIN { printf "%.1f", m * 3.1 * e / 3600 }') h for $EPOCHS epochs"
(( memory <= available )) || die "not enough memory: ≈ $memory GB needed, $available GB available"

echo "$TRAIN -> $OUT: epochs $EPOCHS, threads $THREADS, lambda $LAMBDA, seed $SEED, hidden $HIDDEN, decay $DECAY, mirror $MIRROR, rate $RATE${INIT:+, from $INIT}"
if [[ "${YES:-0}" != 1 ]]; then
  read -r -p "start? [y/N] " answer
  [[ "$answer" == [yY]* ]] || exit 0
fi
[[ "${PREPARE:-1}" == 1 ]] && prepare_machine

data_list="$(IFS=,; echo "${files[*]}")"
echo "started $(date '+%F %T'), log $LOG"
# a resumed run appends to the log of the interrupted one
tee_args=("$LOG")
(( RESUME )) && tee_args=(-a "$LOG")
"$TRAIN" "$data_list" "$OUT" "$EPOCHS" "$THREADS" "$LAMBDA" "$SEED" "$HIDDEN" "$DECAY" "$MIRROR" "${INIT:--}" "$RATE" 2>&1 | tee "${tee_args[@]}"
echo "finished $(date '+%F %T')"
