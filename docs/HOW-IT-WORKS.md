# How TinyTEE works

This document explains the whole system from the bottom up: how the emulator executes an instruction, how RISC-V encodes instructions, how privilege modes and traps work, how PMP decides whether an access is allowed, how the monitor uses all of that to protect a key, and the two bug classes the demo apps attack. It ends with a file-by-file walk-through and ten interview questions with answers.

Contents:

1. [The big picture](#1-the-big-picture)
2. [The fetch-decode-execute loop](#2-the-fetch-decode-execute-loop)
3. [RV32 instruction formats and immediates](#3-rv32-instruction-formats-and-immediates)
4. [Privilege modes and traps, step by step](#4-privilege-modes-and-traps-step-by-step)
5. [PMP in detail](#5-pmp-in-detail)
6. [How the monitor sets up isolation](#6-how-the-monitor-sets-up-isolation)
7. [The confused-deputy bug class](#7-the-confused-deputy-bug-class)
8. [Stack canaries](#8-stack-canaries)
9. [Code walk-through, file by file](#9-code-walk-through-file-by-file)
10. [Ten likely interview questions](#10-ten-likely-interview-questions)

---

## 1. The big picture

There are two programs, written in two different worlds:

- **The emulator** (`emu/`, host C99). It pretends to be a small RISC-V board: one RV32IM hart (hardware thread) with Machine and User modes, 1 MiB of RAM at `0x8000_0000`, a UART, a "test finisher" device that ends the simulation, and a CLINT timer. It is the *hardware* in this project.
- **The firmware** (`firmware/`, RV32 C and assembly, cross-compiled with clang). A secure monitor plus one untrusted app per image. It is the *software* that uses the hardware's security features.

Neither side cheats: the firmware only uses what a real RISC-V MCU offers (CSRs, PMP, `ecall`, `mret`, MMIO), and the emulator implements those features from the specification, so the same firmware ideas carry over to silicon.

## 2. The fetch-decode-execute loop

`tt_cpu_step()` in [`emu/cpu.c`](../emu/cpu.c) is one iteration of the loop every simple in-order CPU runs:

```c
void tt_cpu_step(tt_cpu_t *cpu)
{
    tt_bus_tick(cpu->bus);              /* the CLINT timer advances */
    cpu->cycle_written = false;
    cpu->instret_written = false;

    if (!tt_take_interrupt(cpu)) {      /* 1. pending + enabled interrupt? */
        tt_execute_one(cpu);            /* 2-4. fetch, execute, retire */
    }
    if (!cpu->cycle_written && !(cpu->mcountinhibit & 1u)) {
        cpu->mcycle++;                  /* one cycle per step */
    }
}
```

and `tt_execute_one()`:

1. **Fetch**: `next_pc = pc + 4`; check that `pc` is in RAM and that PMP grants *execute* permission at the current privilege; read the 32-bit word. Failure raises *instruction access fault* (cause 1, `mtval = pc`).
2. **Decode + execute**: `tt_execute()` switches on the 7-bit major opcode and calls one small function per instruction class (`tt_exec_load`, `tt_exec_branch`, `tt_exec_op`, ...). These read source registers, compute, check, and only then write the destination register.
3. **Retire**: commit `pc = next_pc` and increment `minstret`.
4. **Or trap**: if fetch or execute called `tt_cpu_raise(cause, tval)`, the instruction does not retire; `tt_trap()` enters the M-mode trap handler instead.

**Precise exceptions.** When an instruction faults, the handler must see the machine exactly as it was *before* that instruction, with `mepc` pointing at it, so the handler can fix the problem and retry it, or skip it. Hardware gets this for free by not committing the pipeline stage; an emulator must be disciplined: every executor finishes all checks (alignment, PMP, bus) before writing `rd`. For example `jalr` computes the target *before* writing the link register, because `rd` may be the same register as `rs1`, and if the target is misaligned it raises the exception without writing `rd`. The unit tests check "rd untouched after a fault" for loads, `jalr`, and illegal instructions.

**x0** is hard-wired to zero by never writing it (`tt_set_reg()` drops writes to register 0), so reading it always gives 0.

## 3. RV32 instruction formats and immediates

Every RV32I instruction is 32 bits and uses one of six formats ([`emu/decode.h`](../emu/decode.h)):

```text
 31        25 24   20 19   15 14  12 11         7 6      0
|  funct7    |  rs2  |  rs1  |funct3|     rd      | opcode |  R  add, mul ...
|      imm[11:0]     |  rs1  |funct3|     rd      | opcode |  I  addi, lw, jalr, csr*
| imm[11:5]  |  rs2  |  rs1  |funct3|  imm[4:0]   | opcode |  S  sw, sh, sb
|imm[12|10:5]|  rs2  |  rs1  |funct3| imm[4:1|11] | opcode |  B  beq, blt ...
|            imm[31:12]             |     rd      | opcode |  U  lui, auipc
|      imm[20|10:1|11|19:12]        |     rd      | opcode |  J  jal
```

Two design ideas explain the odd shapes:

- `rd`, `rs1`, `rs2` are **always in the same bit positions**, so hardware can start reading the register file before it knows the format.
- **Bit 31 is always the sign bit** of the immediate, and most other immediate bits sit at the same position in every format. That keeps sign extension and the immediate multiplexers small in silicon. Software pays for it with shuffling (B and J scramble their bits), and branch/jump offsets do not store bit 0 because they are always even.

**Worked example.** `beq a0, a1, -8` assembles (llvm-mc) to `0xfeb50ce3`:

```text
0xfeb50ce3 = 1111111 01011 01010 000 11001 1100011
             |       |     |     |   |     opcode 0x63 = BRANCH
             |       |     |     |   bits 11:7 = 11001: imm[4:1] = 1100, imm[11] = 1
             |       |     |     funct3 0 = beq
             |       |     rs1 = 10 = a0
             |       rs2 = 11 = a1
             bits 31:25 = 1111111: imm[12] = 1, imm[10:5] = 111111

imm[12:0] = 1 1 111111 1100 0  = 0x1FF8  -> sign-extend 13 bits -> -8
```

`tt_imm_b()` does exactly this reassembly; `test_decode_immediates` checks it against llvm-mc output for every format, including the extreme values (-2048 for I, 2047 for S, 4094 for B, -1 MiB for J).

**Sign extension** uses `(v ^ sign) - sign` on unsigned values instead of casting to a signed type and shifting, because right-shifting a negative number and converting an out-of-range value to a signed type are *implementation-defined* in C99. The same reasoning gives `tt_sra()` (`~(~v >> s)` for negative values) and `tt_signed()`.

**The M extension never traps.** Division by zero returns all ones for the quotient and the dividend for the remainder; the one signed overflow (`-2^31 / -1`) returns `-2^31` with remainder 0. Hardware designers chose this so that no arithmetic instruction needs an exception path (software checks the divisor if it cares). All four rules are unit-tested.

## 4. Privilege modes and traps, step by step

RISC-V defines privilege *modes*: **M** (machine, 3), S (supervisor, 1) and **U** (user, 0). TinyTEE implements M and U, the usual pair on microcontrollers. Privilege belongs to the **mode**, not to the code: the same instruction bytes run with different rights depending on the mode the hart is in. Every hart resets into M-mode.

What U-mode cannot do:

- **Access M-mode CSRs.** Bits 9:8 of a CSR's address give the lowest privilege allowed to touch it (`0x3xx` = M-only). A U-mode `csrw pmpcfg0, x0` is therefore an *illegal instruction* (cause 2), and the attempt has no effect. Bits 11:10 = `0b11` mark read-only CSRs (`mhartid`, `cycle`, ...): writing them is illegal in any mode.
- **Execute `mret`** (illegal in U-mode: it would let code choose its own privilege).
- **Touch memory PMP did not grant** (section 5).
- **Read counters** unless M-mode set the matching `mcounteren` bit (the monitor leaves it 0).

### A trap, step by step

A *trap* is a synchronous exception (caused by the instruction: `ecall`, a fault, an illegal instruction) or an asynchronous interrupt (the timer). On RISC-V all traps on this hart go to M-mode. `tt_trap()` does, in one step, what hardware does in one cycle:

| Step | Effect |
|---|---|
| `mepc <- pc` | address of the faulting instruction (for interrupts: the next instruction to run) |
| `mcause <- cause` | e.g. 8 = ecall from U, 5 = load access fault, `0x8000_0007` = machine timer interrupt |
| `mtval <- info` | faulting address for access/misaligned faults, instruction word for illegal instructions |
| `mstatus.MPIE <- MIE`, `MIE <- 0` | interrupts are off inside the handler |
| `mstatus.MPP <- current mode` | so `mret` knows where to go back |
| `mode <- M`, `pc <- mtvec` | jump to the handler (direct mode: a single entry point) |

`mret` undoes it: `mode <- MPP`, `MIE <- MPIE`, `MPIE <- 1`, `MPP <- U`, `pc <- mepc`.

### Walking through one `ecall`

The app calls `tee_mac(msg, len, out)`:

1. `tee_ecall()` puts the service number in `a7` (3 = `TEE_SYS_MAC`) and the arguments in `a0..a2`, then executes `ecall` at, say, `0x8001_0200`.
2. The hart traps: `mepc = 0x8001_0200`, `mcause = 8`, `MPP = U`, mode = M, `pc = mtvec` = `trap_entry`.
3. `trap_entry.S`: `csrrw sp, mscratch, sp` swaps the app's `sp` with the monitor stack top held in `mscratch`. It saves all 31 registers into a trap frame on the monitor stack, stores the app's `sp` and `mepc` there too, and sets `mscratch = 0` ("the monitor is running").
4. `monitor_trap()` reads `mcause = 8`, advances `frame->mepc` by 4 (so the app resumes *after* the `ecall`, not on it again) and dispatches on `frame->regs[a7]`.
5. `sys_mac()` validates the two buffers (section 7), computes HMAC-SHA256 with the vault key, copies the 32-byte tag to `out`, wipes its local copy and writes `TEE_OK` into `frame->regs[a0]`.
6. Back in `trap_entry.S`: restore `mepc` from the frame, set `mscratch` back to the monitor stack top, restore all registers (the app's own values, so nothing from the monitor leaks except `a0`), restore the app's `sp` last, `mret`.
7. The hart is in U-mode at `0x8001_0204` with the result in `a0`.

### Interrupts

The CLINT raises `mip.MTIP` while `mtime >= mtimecmp`. It is taken if `mie.MTIE` is set **and** either the hart is in U-mode or `mstatus.MIE = 1`. Interrupts destined for a more privileged mode are always enabled while running in a less privileged mode, which is why the app cannot mask the monitor's watchdog: `mstatus` is an M-mode CSR anyway, and `MIE` only gates interrupts *within* M-mode. In tinytee `mtime` advances by one per step, which makes every run (and every watchdog expiry) reproducible.

## 5. PMP in detail

PMP (privileged spec section 3.7) is a small table of address ranges and permissions, checked by the hart on every instruction fetch, load and store, before the access reaches the bus. TinyTEE implements 16 entries ([`emu/pmp.c`](../emu/pmp.c)).

### Registers

Each entry `i` has a 32-bit **`pmpaddr<i>`** holding bits 33:2 of a physical address (so PMP can describe a 34-bit space on RV32), and an 8-bit configuration packed four per **`pmpcfg<n>`** CSR (entry 4n in the low byte):

```text
  7     6   5   4   3    2   1   0
| L | 0 | 0 |   A   | X | W | R |
```

- **R, W, X**: what lower-privileged code may do in the range.
- **A**: how `pmpaddr` describes the range: `OFF` (0, disabled), `TOR` (1), `NA4` (2), `NAPOT` (3).
- **L**: lock. Writes to this entry's `pmpcfg` byte and `pmpaddr` are ignored until reset, **and** the permissions now also apply to M-mode. If entry `i+1` is a locked TOR entry, `pmpaddr<i>` (its bottom) is frozen too.

Two WARL ("write any, read legal") rules: bits 6:5 always read 0, and `W=1, R=0` is reserved, so tinytee drops `W`.

### Address-matching modes

- **TOR, top of range**: entry `i` covers `pmpaddr[i-1] << 2 <= a < pmpaddr[i] << 2` (entry 0 starts at 0). Any bounds, at 4-byte granularity, but it costs two `pmpaddr` registers (the previous entry's `A` field does not matter; the monitor sets it to OFF). A range with bottom >= top matches nothing.
- **NA4**: the 4 bytes at `pmpaddr << 2`.
- **NAPOT, naturally aligned power of two**: the number of trailing 1 bits `t` in `pmpaddr` encodes the size `2^(t+3)` bytes; the remaining bits are the base. One register per region, but the size must be a power of two >= 8 and the base aligned to the size.

### NAPOT worked examples

Encoding: `pmpaddr = (base >> 2) | (size / 8 - 1)`.

| Region | base | size | `base >> 2` | `size/8 - 1` | `pmpaddr` |
|---|---|---|---|---|---|
| monitor code | `0x8000_0000` | 32 KiB | `0x2000_0000` | `0xFFF` (12 ones) | `0x2000_0FFF` |
| monitor data | `0x8000_8000` | 16 KiB | `0x2000_2000` | `0x7FF` (11 ones) | `0x2000_27FF` |
| key vault | `0x8000_C000` | 4 KiB | `0x2000_3000` | `0x1FF` (9 ones) | `0x2000_31FF` |
| smallest | `0x8000_C000` | 8 B | `0x2000_3000` | `0x0` | `0x2000_3000` |
| everything (riscv-tests) | 0 | 2^34 | | 31 ones | `0x7FFF_FFFF` |

Decoding `0x2000_27FF`: it ends in 11 ones, so the size is `2^(11+3)` = 16 KiB; clearing those ones gives `0x2000_2000`, and shifting left by 2 gives the base `0x8000_8000`.

The emulator does the same with one trick: `raw ^ (raw + 1)` sets exactly bits `0..t` (the trailing ones plus the zero above them). Clearing those bits leaves the base; that mask plus one is the size in 4-byte units:

```c
uint64_t ones = raw ^ (raw + 1u);
*lo = (raw & ~ones) << 2;
*hi = *lo + ((ones + 1u) << 2);
```

64-bit arithmetic matters: `0x7FFF_FFFF` describes a 2^34-byte region whose end does not fit in 32 bits.

**The alignment trap.** Try 32 KiB at the *misaligned* base `0x8000_4000`: `(0x8000_4000 >> 2) | 0xFFF = 0x2000_1FFF`. Bit 12 of the base is 1, so the decoder now counts **13** trailing ones: a 64 KiB region starting at `0x8000_0000`. No error is reported; the region is silently twice as large and covers memory you did not mean to grant. That is why the layout in `layout.h` aligns every NAPOT region to its size, and why the app regions (which need not be powers of two) use TOR.

### TOR example (the app regions)

```text
pmpaddr3 = 0x8001_0000 >> 2 = 0x2000_4000   A = OFF   (only provides a bottom)
pmpaddr4 = 0x8001_8000 >> 2 = 0x2000_6000   A = TOR, R-X  -> [0x8001_0000, 0x8001_8000)
pmpaddr5 = 0x8002_0000 >> 2 = 0x2000_8000   A = TOR, RW-  -> [0x8001_8000, 0x8002_0000)
```

Entry 5 reuses `pmpaddr4` as its bottom, so three registers describe two adjacent regions.

### The matching rules

`tt_pmp_check(pmp, addr, size, perm, priv)` implements them in this order:

1. Walk the entries from 0 upwards. The **lowest-numbered entry that matches any byte** of the access decides; later entries are never consulted.
2. If that entry does not cover **all** bytes of the access, the access fails, whatever the permission bits, even in M-mode. (With aligned accesses of at most 4 bytes and 4-byte region granularity this cannot happen; the rule is unit-tested directly with 8-byte accesses.)
3. If the access is from M-mode and the entry is **unlocked**, it succeeds. Otherwise the R/W/X bit decides.
4. If **no** entry matches: M-mode succeeds; **U-mode fails**, because this hart implements PMP entries. Default deny: U-mode can only use memory M-mode explicitly granted.

For speed the decoded `[lo, hi)` of every entry is recomputed on each `pmpcfg`/`pmpaddr` write (all of them, since a TOR entry depends on its neighbour), and the loop stops after the highest active entry.

## 6. How the monitor sets up isolation

The image is linked so that the hart starts at `_start` ([`firmware/monitor/start.S`](../firmware/monitor/start.S)) in M-mode at `0x8000_0000`. It sets `sp` to the monitor stack, `mtvec` to `trap_entry`, `mscratch = 0`, zeroes `.bss` and calls `monitor_main()` ([`monitor.c`](../firmware/monitor/monitor.c)):

1. **`pmp_setup()`** writes `pmpaddr0..5`, then `pmpcfg1` (entries 4, 5), then `pmpcfg0` (entries 0-3) **last**, because once entry 0's lock bit is set its byte and `pmpaddr0` can never change again:

   | Entry | Mode | L | Perms | Region | Why |
   |---|---|---|---|---|---|
   | 0 | NAPOT 32 KiB | yes | R-X | monitor code | immutable, even for a buggy monitor |
   | 1 | NAPOT 16 KiB | no | --- | monitor data + stack | U denied, M bypasses |
   | 2 | NAPOT 4 KiB | no | --- | key vault | U denied, M bypasses |
   | 3 | OFF | no | | (bottom of entry 4) | |
   | 4 | TOR | no | R-X | app code | the app cannot modify its code |
   | 5 | TOR | no | RW- | app data + stack | the app cannot execute its data |

   The monitor entries have the **lowest** numbers, so if the app regions were ever misconfigured to overlap them, the monitor's rule would still win. The UART, finisher and CLINT get no entry, so U-mode cannot reach any device. `mcounteren = 0` hides the cycle/time/instret counters from U-mode (they are the raw material of timing attacks).

2. **`pmp_lock_selftest()`** behaves like a compromised monitor: it tries to rewrite entry 0 as RWX and to zero `pmpaddr0`, then reads both back. If either changed, the lock is broken and the monitor refuses to boot.

3. **`derive_canary()`** computes `HMAC(vault key, "tinytee stack canary")`, keeps 3 bytes and forces the low byte to 0 (section 8).

4. **`watchdog_arm()`** reads the 64-bit `mtime` safely on a 32-bit core (high, low, high again), writes `mtimecmp = now + budget` with the standard 3-store sequence (low half parked at all ones first, so no intermediate value fires early), and sets `mie.MTIE`.

5. **`enter_user(APP_TEXT_BASE, canary, monitor_stack_top)`**: sets `mepc` to the app entry, `mscratch` to the monitor stack top, clears `mstatus.MPP` (= U), puts the canary in `a0`, **clears every other register** (so no monitor pointer or key-derived value is handed to untrusted code), and executes `mret`.

**The locked-code trade-off.** With standard PMP a locked entry's permissions apply to every mode. Entry 0 is R-X for M-mode, so it is R-X for U-mode too: the app can read and even execute monitor *code*. That is acceptable: (1) code is not secret; the key exists only in the vault, and `vault.c` keeps it in its own translation unit so the compiler cannot fold key bytes into instructions as immediates (checked: the key's bytes occur only in the `.vault` section of the image); (2) executing monitor code in U-mode runs it with U-mode privileges; its first CSR access or device/data access faults. The demo's `app_curious_monitor_code` shows both halves: reading monitor code works, writing it faults. The Smepmp extension (`mseccfg.MML`) makes locked rules M-only and removes the trade-off.

**Trap entry never trusts the app's stack.** The very first instruction of `trap_entry` swaps to the monitor stack. If it pushed registers on the app's `sp`, a malicious app could point `sp` into the vault or at the monitor's own stack before trapping, and the monitor would write wherever the app chose. `mscratch` being 0 while the monitor runs also detects a trap *inside* the monitor (a monitor bug): `monitor_trap_from_m()` reports it and stops the board instead of carrying on with corrupted state.

**Fault handling.** For any exception other than `ecall`, `kill_app()` prints the cause, `mepc` and `mtval` with the name of the region they fall in, and ends the run with exit code 100. A watchdog interrupt ends it with 102, a stack-protector report with 101. The monitor never returns into an app it has decided not to trust.

## 7. The confused-deputy bug class

A *confused deputy* is a privileged component tricked into misusing its privilege on behalf of a less-privileged caller. In a TEE, the monitor runs in M-mode, where (unlocked) PMP entries do not restrict it: it can read the vault and write its own stack. If it takes a pointer from the app and uses it blindly, the app can make the monitor read or write memory the app itself is forbidden to touch. Real TEEs have shipped exactly this bug many times (unchecked pointers and lengths in secure-world service handlers are a recurring class of TrustZone vulnerabilities).

`app_confused_deputy` tries six variants, all of which the monitor rejects with `TEE_ERR_BAD_POINTER`:

| Request | What a naive monitor would do |
|---|---|
| `print(VAULT_BASE, 32)` | print the key to the console |
| `mac(msg = VAULT_BASE, ...)` | MAC its own key and hand out the result |
| `mac(..., out = monitor stack)` | overwrite its own stack (saved return addresses) |
| `mac(..., out = app code)` | write into memory the app cannot write: a W^X bypass |
| `mac(msg = APP_END - 16, len = 32)` | read past the end of app memory |
| `mac(msg = APP_DATA_BASE, len = 0xFFFFF000)` | integer wrap-around (below) |

The defence ([`firmware/monitor/uaccess.c`](../firmware/monitor/uaccess.c)) is one rule: **before touching an app buffer, check that the app itself could make that access**, i.e. mirror the PMP grants. Readable buffers may lie anywhere in the app's code or data; writable ones only in its data region.

The range check is where the subtle bug hides. The tempting version

```c
return addr >= base && addr + len <= base + size;   /* WRONG */
```

fails for `addr = 0x8001_8000, len = 0xFFFF_F000`: `addr + len` wraps around 2^32 to `0x8001_7000`, which passes, and the monitor would then hash through almost the whole address space, vault included. The real check never computes `addr + len`:

```c
if (addr < base) return false;
offset = addr - base;
if (offset > size) return false;
return len <= size - offset;   /* compare with the space that is left */
```

`test_wraparound_attack` keeps the naive version around only to show that it is fooled and the real one is not.

Two more points worth knowing:

- **TOCTOU** (time of check to time of use): on a multi-core system another core running the app could change the buffer between the monitor's check and its use, or remap it. The standard fix is to copy the input into monitor memory first and only then validate and use the copy. TinyTEE has a single hart and the monitor runs with interrupts off, so nothing can run between check and use; the THREAT-MODEL lists this as an assumption.
- **MPRV**: real monitors (e.g. OpenSBI) can set `mstatus.MPRV` to make M-mode loads and stores use U-mode permissions while copying, so PMP itself checks the app's pointers. tinytee does not implement MPRV; it is on the roadmap as defence in depth.

## 8. Stack canaries

`-fstack-protector-strong` makes the compiler protect every function that has a local array or takes the address of a local. In the prologue it copies a secret value, the **canary** (`__stack_chk_guard`), into the frame between the local buffers and the saved registers; in the epilogue, before restoring `ra` and returning, it compares the frame's copy with the original and calls `__stack_chk_fail()` if they differ. Real code from `app_overflow.elf` (clang 18, `llvm-objdump -d`):

```text
800104a4 <parse_packet>:
  addi sp, sp, -0x20
  sw   ra, 0x1c(sp)          # saved return address    sp+28
  sw   s0, 0x18(sp)          # saved s0                sp+24
  lui  a1, 0x80018
  lw   a1, 0x0(a1)           # a1 = __stack_chk_guard
  sw   a1, 0x14(sp)          # canary                  sp+20
  ...                        # payload[16]             sp+4 .. sp+19
  jalr -0x194(ra) <memcpy>   # the overflowing copy
  ...
  lw   a1, 0x0(a1)           # reload the guard
  lw   a2, 0x14(sp)          # the frame's copy
  bne  a1, a2, <fail>        # differ -> __stack_chk_fail
  lw   ra, 0x1c(sp)
  ...
  ret
```

A linear overflow out of `payload` must pass through the canary before it reaches `ra`. `app_overflow`'s malicious packet copies 28 bytes into the 16-byte buffer, overwriting the canary, `s0` and `ra` with `0x41`; the check fails before `ret` can use the corrupted return address. `__stack_chk_fail()` in the app ([`tee_api.c`](../firmware/apps/tee_api.c)) does nothing but `ecall` `TEE_SYS_STACK_FAIL` with the address of the failed check, and the monitor reports and terminates the app. The app cannot be trusted to clean up after itself: its stack is already corrupted.

Details that matter:

- **Where the canary comes from.** The monitor derives it from the vault key and passes it in `a0`; `crt0.S` stores it into `__stack_chk_guard` *after* zeroing `.bss` (the guard lives in `.bss`, so storing it first would wipe it). It is device-unique and the attacker cannot compute it without the key. A real device would also mix in a TRNG value per boot; the emulator has no TRNG, so the canary is the same on every boot of the same "device".
- **Terminator canary.** The low byte (the first byte in memory on a little-endian CPU) is forced to 0. String functions like `strcpy` stop at a NUL byte, so an overflow through them cannot write a matching canary back.
- **`noinline` on the parser.** Without it clang inlines `parse_packet()` into `main()`, the buffer becomes part of `main`'s frame, and the overflow is only detected when `main` returns (I saw exactly that in the first version of the demo). The attribute keeps the check at the vulnerable function.
- **What canaries do not stop**: overwrites that skip the canary (an out-of-bounds *indexed* write straight to `ra`), overflows of heap or global buffers, corrupting other locals or function pointers stored *below* the buffer, and attackers who can read the canary first (an information leak). It is one layer; PMP's W^X (no executing data, no writing code) is another: even a successful return-address overwrite could not jump into injected code, as `app_curious_exec_data` shows.

## 9. Code walk-through, file by file

### Emulator (`emu/`)

- **`riscv.h`**: architectural constants: privilege levels, opcodes, exception codes, CSR addresses, `mstatus`/`mip` bits. No logic.
- **`platform.h`**: the board's physical memory map, shared by the emulator and the firmware.
- **`decode.h`**: `static inline` field extractors and immediate decoders for the six formats, plus `tt_sext()`.
- **`bus.h` / `bus.c`**: RAM (little-endian, byte-assembled) and the three devices: UART (write `THR` to print, `LSR` always "ready"), test finisher (`0x5555` = pass, `(code << 16) | 0x3333` = fail with code, the QEMU convention), CLINT (64-bit `mtime`/`mtimecmp` as 32-bit halves). Also the riscv-tests `tohost` watch. All window checks are subtraction-based so they cannot overflow. Hot helpers (`tt_bus_in_ram`, `tt_bus_tick`, ...) are `static inline` in the header.
- **`pmp.h` / `pmp.c`**: entry decoding (`tt_pmp_entry_range`), the decoded-range cache, the check (`tt_pmp_check`), and the CSR side with lock and WARL rules.
- **`csr.h` / `csr.c`**: CSR read/write: privilege check from address bits 9:8, read-only check from bits 11:10, `mcounteren` gating, WARL legalisation (`mstatus.MPP`, `mtvec` mode, `mepc` alignment), 64-bit counters as halves, PMP CSRs forwarded to `pmp.c`. Unknown CSR = return false = illegal instruction.
- **`cpu.h` / `cpu.c`**: the hart. Memory access helpers (alignment, then PMP, then bus), one executor per instruction class, CSR instruction semantics (the `rd = x0` / `rs1 = x0` side-effect rules), `mret`, `wfi`, trap entry, interrupt check, the step and run loops.
- **`disasm.h` / `disasm.c`**: table-driven disassembler (funct3 indexes a table of mnemonics) used by `--trace`.
- **`elf.h` / `elf.c`**: the loader. Header checks, program-header table checks, per-segment checks (file bounds, `filesz <= memsz`, RAM bounds), optional section-header/symbol-table scan for `tohost`, then the copy pass. All reads go through `tt_rd16/32` byte helpers; every bound is checked in 64-bit or "remaining space" form.
- **`main.c`**: argument parsing, chunked file reading with a size cap, load, reset, run, report.

### Firmware (`firmware/`)

- **`common/layout.h`**: the memory layout (single source of truth, also fed to the linker scripts). **`tee_abi.h`**: service numbers, error codes, exit codes. **`demo_key.h`**, **`demo_messages.h`**: shared with host tools and tests.
- **`lib/mem.c`**: `memcpy`, `memset`, `strlen`, which the compiler may call even in freestanding code. **`lib/riscv_csr.h`**: `CSR_READ/WRITE/SET` macros and PMP/mcause constants.
- **`monitor/start.S`**: reset vector. **`trap_entry.S`**: stack switch, register save/restore, `enter_user`. **`monitor.c`**: boot sequence, PMP plan, lock self-test, canary, watchdog. **`syscalls.c`**: trap dispatch, the three services, fault reports, region naming. **`uaccess.c`**: pointer validation. **`console.c`**: UART output and `board_exit()`. **`vault.c`**: the key in section `.vault`. **`monitor.ld.S`**: linker script (regions from `layout.h`, stack-size assertion). **`app_image.S`**: embeds the app binary with `.incbin`.
- **`apps/crt0.S`**: app start-up (stack, `.bss`, canary, `main`, exit). **`tee_api.c`**: `ecall` wrappers, `__stack_chk_guard`, `__stack_chk_fail`, printing helpers. **`app.ld.S`**: app linker script (code R-X region, data RW- region). The apps themselves: `app_good.c`, `app_curious.c` (built six times with `-DATTACK=1..6`), `app_confused_deputy.c`, `app_overflow.c`, `app_hog.c`, `app_bench.c`.

### Tests and tools

- **`tests/harness.c`**: the check macros and a "machine" fixture (bus + CPU + captured console). **`tests/rvasm.c`**: a tiny assembler (format encoders + named instructions) so CPU tests can be written as instruction words; its output is checked against llvm-mc. One file per suite: `test_exec.c`, `test_csr_trap.c`, `test_pmp.c`, `test_elf.c` (incl. the fuzz loop), `test_uaccess.c`, `test_e2e.c`.
- **`tools/demo.sh`**: runs and narrates every image. **`tools/host_mac.c`**: host-side HMAC with the demo key. **`tools/isa/run-isa-tests.sh`** and **`weak_handlers.S`**: build and run riscv-tests with LLVM.

## 10. Ten likely interview questions

**1. Walk me through what happens when the app executes `ecall`.**
The hart raises a synchronous exception: `mepc` gets the address of the `ecall`, `mcause = 8` (environment call from U-mode), `MPIE <- MIE`, `MIE <- 0`, `MPP <- U`, the mode becomes M and `pc` jumps to `mtvec`. My trap entry first swaps `sp` with `mscratch` so it runs on the monitor's own stack (never the app's), saves all registers to a frame, and calls the C handler, which reads the service number from the saved `a7` and the arguments from `a0..a2`, validates any pointers, does the work, writes the result into the saved `a0`, and adds 4 to the saved `mepc` so the app resumes after the `ecall`. The exit path restores the app's registers and `mret` returns to U-mode, because `MPP` is U.

**2. Why can't the untrusted app simply switch PMP off?**
Three independent reasons. PMP is configured through `pmpcfg`/`pmpaddr` CSRs whose addresses (`0x3Ax`, `0x3Bx`) encode "M-mode only" in bits 9:8, so a U-mode `csrw` is an illegal-instruction exception and changes nothing; my `app_curious_pmp_csr` demonstrates it. The app cannot get into M-mode either: `mret` is illegal in U-mode, and the only way in is a trap, which jumps to the monitor's `mtvec`, not to app code. And the monitor's own code entry is locked, so even a monitor bug cannot make it writable without a reset.

**3. TOR versus NAPOT: what is the difference and when do you use each?**
NAPOT describes a naturally aligned power-of-two region in a single `pmpaddr` (the trailing ones give the size), so it saves entries, but the base must be aligned to the size. If you get the alignment wrong there is no error: a 32 KiB region at `0x8000_4000` encodes as `0x2000_1FFF`, which decodes as 64 KiB at `0x8000_0000`, silently granting more than intended. TOR uses the previous entry's `pmpaddr` as the bottom and its own as the top, so it handles arbitrary 4-byte-granular bounds at the cost of two registers (chained TOR entries share them). I use NAPOT for the monitor regions, which I aligned on purpose, and TOR for the app's code/data split.

**4. Entry 0 is locked. What does that buy you, and what does it cost?**
It makes the monitor's code immutable until reset, even against M-mode: a memory-corruption bug in the monitor cannot be turned into code patching. The cost: with standard PMP a locked entry applies the same permissions to every mode, so U-mode can also read and execute the monitor's code. That is acceptable because code holds no secrets (the key is only in the vault, and it is kept in its own translation unit so the compiler cannot embed key bytes in instructions) and executing monitor code in U-mode gives no privilege. The proper fix is Smepmp's `mseccfg.MML`, which makes locked rules M-mode-only.

**5. What is a confused-deputy bug, and how does your monitor prevent it?**
A privileged component misusing its privilege on behalf of a less-privileged caller. My monitor can read the vault, so if it trusted the app's pointers, `print(vault, 32)` would print the key and `mac(..., out = monitor stack)` would overwrite its saved registers. Every pointer is checked against what the app itself may access, mirroring the PMP grants: reads from app code or data, writes only to app data (otherwise the monitor would write into app code on its behalf, bypassing W^X). The range check compares `len` with the space left after `addr` instead of computing `addr + len`, which can wrap around 2^32; my demo includes exactly that wrap-around request.

**6. What are precise exceptions and how does your emulator guarantee them?**
An exception is precise if all instructions before the faulting one completed, the faulting one and everything after it had no effect, and `mepc` points at the faulting instruction. That is what lets a handler retry or skip an instruction, or report the exact faulting pc and address. In the emulator each executor does all checks (decode validity, alignment, PMP, bus) before the single write to `rd`, computes jump targets before writing the link register, and only commits `pc` and `minstret` after success. Trapping instructions do not retire, which riscv-tests and my unit tests both check.

**7. Why does M-mode bypass PMP by default? Isn't that dangerous?**
M-mode is the root of trust: at reset it has to load images, set up devices and configure PMP itself, and it must be able to recover the system, so by default PMP restricts only lower modes. That is precisely why the monitor must be small and must validate inputs: its bugs are not contained by PMP. The lock bit is the escape hatch: a locked entry applies to M-mode too, which I use to make the monitor's code non-writable.

**8. How does the stack canary work, and what does it not protect against?**
The compiler places a secret value between a function's local buffers and its saved return address and checks it before returning; a linear overflow has to overwrite the canary to reach the return address, so the check catches it and calls `__stack_chk_fail`, which in my design traps into the monitor and kills the app. My canary is derived from the vault key, with a zero low byte so string functions cannot reproduce it. It does not stop non-linear writes that skip the canary, heap or global overflows, corruption of other locals, or an attacker who first leaks the canary; and mine is not re-randomised per boot because the emulator has no TRNG. PMP's W^X is a second layer: even a hijacked return cannot execute injected data.

**9. How do you know the emulator is correct?**
Several independent checks. The official riscv-tests: 65 of 66 rv32ui/um/mi tests pass, and the one failure (`ma_data`) is a documented design choice, misaligned accesses trap. I also proved the harness is not vacuous by breaking `sub` and `remu` and watching those tests fail. 57 unit tests with 524 checks cover each instruction class and the PMP rules; my test assembler's encodings are checked against llvm-mc. End to end, the MACs computed by FirmSeal's SHA-256/HMAC compiled for RV32 and run on the emulator match the same code compiled natively on x86-64, which exercises loads, stores, shifts, rotates, branches and the M extension heavily. Everything also runs under AddressSanitizer and UBSan, and the ELF loader survives 25,000 fuzzed inputs.

**10. What would change on a real microcontroller?**
The firmware ideas carry over, but: real cores almost always implement the C extension (16-bit instructions), so the emulator's 4-byte-alignment rules relax to 2 bytes; PMP granularity may be coarser than 4 bytes and the number of entries smaller; devices sit behind a PLIC/CLIC interrupt controller; and other bus masters (DMA, debug) are **not** checked by the hart's PMP, so you need an IOPMP or bus firewall and must lock or disable JTAG in production. Physical attacks become real: timing and power side channels, voltage and clock glitching. And the key would come from OTP or eFuses, ideally with secure boot verifying the app image (FirmSeal) before the monitor runs it. A board like the ESP32-C3 (RV32IMC with PMP) is the natural next step.
