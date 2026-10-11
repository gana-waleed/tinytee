#!/bin/sh
# run-isa-tests.sh - build the official riscv-tests and run them on tinytee.
#
#   tools/isa/run-isa-tests.sh <path-to-tinytee> <build-dir>
#
# 1. Clones riscv-tests (and its `env` submodule) into <build-dir> once.
#    Nothing from riscv-tests is ever copied into the source tree.
# 2. Makes a patched COPY of the `p` environment for clang/ld.lld:
#      - riscv_test.h: drop the two `.weak *_handler;` lines (LLVM's
#        assembler rejects a later `.global` for the same symbol);
#        tools/isa/weak_handlers.S provides the weak defaults instead.
#      - link.ld: `FLAGS(SHF_ALLOC | SHF_EXECINSTR)` uses names only GNU ld
#        knows; replaced by the number GNU ld computes for it (6).
#    and defines `tcontrol` (a CSR name LLVM 18 does not know) as 0x7a5.
# 3. Builds every rv32ui-p, rv32um-p and rv32mi-p test listed in the
#    suites' Makefrag files and runs it. A test passes when it writes 1 to
#    `tohost` (tinytee exits with status 0).
# Results go to <build-dir>/isa-tests.txt.
set -eu

EMU=$1
BUILD=$2
SRC=$BUILD/riscv-tests
OUT=$BUILD/isa
TOOLS=$(dirname "$0")
RESULTS=$BUILD/isa-tests.txt
MAX_INSNS=2000000

# Tests whose failure is expected by design (documented, counted apart):
#   rv32ui-p-ma_data checks that misaligned loads/stores WORK. The spec lets
#   an implementation either support them or raise address-misaligned
#   exceptions; tinytee deliberately raises the exceptions (and passes the
#   rv32mi-p-*-misaligned tests that check exactly that).
XFAIL="rv32ui-p-ma_data"

RV_CC="clang --target=riscv32-unknown-elf -march=rv32im_zicsr_zifencei -mabi=ilp32"
RV_FLAGS="-nostdlib -mno-relax -Dtcontrol=0x7a5"

if [ ! -f "$SRC/isa/rv32ui/Makefrag" ] || [ ! -f "$SRC/env/p/riscv_test.h" ]; then
    echo "Cloning riscv-tests into $SRC (needs network access)..."
    rm -rf "$SRC"
    git clone --quiet --depth 1 \
        https://github.com/riscv-software-src/riscv-tests "$SRC"
    git -C "$SRC" submodule --quiet update --init --depth 1 env
fi

# ---- patched copy of the test environment ----
mkdir -p "$OUT/env/p"
cp "$SRC/env/encoding.h" "$OUT/env/encoding.h"
grep -v '^[[:space:]]*\.weak [ms]tvec_handler;' "$SRC/env/p/riscv_test.h" \
    > "$OUT/env/p/riscv_test.h"
sed 's/SHF_ALLOC | SHF_EXECINSTR/6/' "$SRC/env/p/link.ld" > "$OUT/env/p/link.ld"
$RV_CC -c "$TOOLS/weak_handlers.S" -o "$OUT/weak_handlers.o"

# Print the test names listed in a suite's Makefrag ("<suite>_sc_tests = \").
list_tests() {
    awk '/_sc_tests[[:space:]]*=/ { on = 1; next }
         on && /^[[:space:]]*$/   { on = 0 }
         on { gsub(/\\/, ""); print }' "$SRC/isa/$1/Makefrag" |
        tr -s ' \t' '\n' | grep -v '^$'
}

pass=0
fail=0
xfail=0
{
    echo "riscv-tests results for tinytee"
    echo "riscv-tests commit: $(git -C "$SRC" rev-parse HEAD)"
    echo "riscv-test-env commit: $(git -C "$SRC/env" rev-parse HEAD)"
    echo "toolchain: $(clang --version | head -n 1)"
    echo "flags: $RV_CC $RV_FLAGS (see tools/isa/run-isa-tests.sh)"
    echo
} > "$RESULTS"

for suite in rv32ui rv32um rv32mi; do
    for t in $(list_tests $suite); do
        name="$suite-p-$t"
        obj="$OUT/$name.o"
        elf="$OUT/$name.elf"
        if ! $RV_CC $RV_FLAGS -I"$OUT/env/p" -I"$SRC/isa/macros/scalar" \
                -c "$SRC/isa/$suite/$t.S" -o "$obj" 2> "$OUT/$name.build.log" ||
           ! ld.lld -T "$OUT/env/p/link.ld" "$obj" "$OUT/weak_handlers.o" \
                -o "$elf" 2>> "$OUT/$name.build.log"; then
            result="BUILD-FAIL"
        else
            set +e
            "$EMU" --max-insns $MAX_INSNS "$elf" > "$OUT/$name.log" 2>&1
            rc=$?
            set -e
            # The process exit status is truncated to 8 bits, so read the
            # full tohost code from tinytee's summary line instead.
            code=$(sed -n 's/.*exited with code \([0-9]*\).*/\1/p' "$OUT/$name.log")
            case $rc in
                0)   result="PASS" ;;
                124) result="FAIL (timeout)" ;;
                *)   result="FAIL (tohost code ${code:-?})" ;;
            esac
        fi
        # PASS, a failure listed in $XFAIL, or an unexpected failure:
        case "$result | $XFAIL " in
            PASS*)          pass=$((pass + 1)) ;;
            *" $name "*)    xfail=$((xfail + 1))
                            result="$result - expected, see XFAIL note" ;;
            *)              fail=$((fail + 1)) ;;
        esac
        printf '%-28s %s\n' "$name" "$result" | tee -a "$RESULTS"
    done
done

{
    echo
    echo "TOTAL: $pass passed, $xfail expected failure(s), $fail unexpected" \
         "failure(s), $((pass + xfail + fail)) run"
    echo
    echo "XFAIL note: rv32ui-p-ma_data requires hardware support for"
    echo "misaligned loads/stores. The RISC-V spec allows either supporting"
    echo "them or raising address-misaligned exceptions; tinytee raises the"
    echo "exceptions by design (rv32mi-p-*-misaligned and ma_addr test that)."
    echo "The test therefore stops at its first misaligned access with an"
    echo "unexpected trap (tohost code 668 = (1 | 1337) >> 1)."
} | tee -a "$RESULTS"

[ "$fail" -eq 0 ]
