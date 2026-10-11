/*
 * weak_handlers.S - default (absent) trap handlers for riscv-tests.
 *
 * riscv-tests' riscv_test.h declares `.weak mtvec_handler` and
 * `.weak stvec_handler` in the same file where some tests later declare
 * `.global mtvec_handler`. GNU as accepts that binding change; LLVM's
 * integrated assembler rejects it ("changed binding to STB_GLOBAL").
 *
 * run-isa-tests.sh therefore deletes the two `.weak` lines from a COPY of
 * riscv_test.h in build/ and links every test with this file, which gives
 * both symbols a weak definition at address 0. A test that defines its own
 * handler overrides it, exactly as with the original weak references, and
 * `la t5, mtvec_handler; beqz t5, 1f` still sees 0 when there is none.
 * The test logic itself is unchanged.
 */
    .weak mtvec_handler
    .weak stvec_handler
    .set mtvec_handler, 0
    .set stvec_handler, 0
