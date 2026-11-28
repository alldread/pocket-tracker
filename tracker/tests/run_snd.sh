#!/bin/sh
# run_snd.sh: build and run the sound engine tests on the Mac, then cross-compile snd/ for the Pocket.
#
#   src/tracker/tests/run_snd.sh            # WAVs land in build/snd/*.wav (listen there)
#
# Needs clang and python3 (stdlib only). The RISC-V check uses riscv64-elf-gcc from Homebrew when present.
set -e
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
SND=$ROOT/src/tracker/snd
TESTS=$ROOT/src/tracker/tests
OUT=$ROOT/build/snd
CC=${CC:-clang}
RV=${RV:-/opt/homebrew/bin/riscv64-elf-gcc}
mkdir -p "$OUT/rv"

echo "== test kit"
python3 -I "$SND/tools/pack_kit.py" --make-test-kit "$OUT/kit_src"
python3 -I "$SND/tools/pack_kit.py" "$OUT/kit_src" "$OUT/kit.bin" --name "test kit"

echo "== host build"
$CC -std=c99 -O2 -g -Wall -Wextra -Wdouble-promotion -Wno-unused-parameter -Wno-misleading-indentation \
    -I"$ROOT/src/tracker" -o "$OUT/snd_test" "$SND"/*.c "$TESTS/snd_hal_stub.c" "$TESTS/snd_test.c" -lm

echo "== tests"
"$OUT/snd_test" "$OUT" "$OUT/kit.bin" "$SND/data/wavetables.bin"

if [ -x "$RV" ]; then
    echo "== riscv32 cross-compile check (rv32imafc, ilp32f, musl headers)"
    for f in "$SND"/*.c; do
        "$RV" -march=rv32imafc -mabi=ilp32f -O2 -std=c99 -Wall -Wextra -Wdouble-promotion -Wno-unused-parameter -I"$ROOT/src/sdk/include" \
            -Wno-misleading-indentation -nostdinc -isystem "$ROOT/src/sdk/musl/include" -I"$ROOT/src/tracker" \
            -c "$f" -o "$OUT/rv/$(basename "$f" .c).o"
    done
    echo "riscv: every snd/*.c compiled"
    "${RV%gcc}size" "$OUT"/rv/*.o | tail -n +1
else
    echo "riscv64-elf-gcc not found at $RV: skipped the cross-compile check"
fi
echo "== done. WAVs: $OUT/*.wav"
