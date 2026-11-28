#!/bin/sh
# run_trk.sh: build and run the tracker (trk/ + ui/) tests on the Mac with
# clang, write the screen renders to build/screens/, and syntax check the
# tracker sources for the Pocket (rv32imafc, -nostdinc, musl headers).
# Usage: src/tracker/tests/run_trk.sh        (from anywhere)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
TRACKER=$(cd "$HERE/.." && pwd)
ROOT=$(cd "$TRACKER/../.." && pwd)
OUT="$ROOT/build/trk_tests"
SHOTS="$ROOT/build/screens"
mkdir -p "$OUT" "$SHOTS"

CC=${CC:-clang}
CFLAGS="-std=c99 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function -DPT_TRK_TEST -I$TRACKER"
SRCS="$TRACKER/trk/song.c $TRACKER/trk/seq.c $TRACKER/trk/app.c $TRACKER/trk/snd_weak.c \
      $TRACKER/ui/draw.c $TRACKER/ui/font6x8.c $TRACKER/ui/screens.c \
      $TRACKER/tests/trk_hal_stub.c $TRACKER/tests/trk_rec.c"

fail=0
for t in trk_song_test trk_seq_test trk_fx_test trk_perf_test trk_screens_test; do
    echo "== $t"
    if ! $CC $CFLAGS $SRCS "$TRACKER/tests/$t.c" -o "$OUT/$t"; then
        echo "BUILD FAILED: $t"; fail=1; continue
    fi
    if [ "$t" = trk_screens_test ]; then
        (cd "$ROOT" && "$OUT/$t" "$SHOTS") || fail=1
    else
        "$OUT/$t" || fail=1
    fi
done

echo "== rv32imafc syntax check (clang --target=riscv32, -nostdinc, musl headers)"
if $CC --target=riscv32-unknown-elf -march=rv32imafc -mabi=ilp32f -std=c99 -nostdinc \
      -isystem "$ROOT/src/sdk/musl/include" -I"$TRACKER" -Wall -Wextra -Wno-unused-parameter \
      -fsyntax-only $TRACKER/trk/*.c $TRACKER/ui/*.c; then
    echo "rv32 syntax OK"
else
    echo "rv32 syntax FAILED"; fail=1
fi

if [ "$fail" = 0 ]; then echo "ALL TRACKER TESTS GREEN"; else echo "TRACKER TESTS FAILED"; fi
exit $fail
