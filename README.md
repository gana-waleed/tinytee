# TinyTEE

[![CI](https://github.com/gana-waleed/tinytee/actions/workflows/ci.yml/badge.svg)](https://github.com/gana-waleed/tinytee/actions/workflows/ci.yml) ![License: MIT](https://img.shields.io/badge/license-MIT-063a78) [![Portfolio](https://img.shields.io/badge/portfolio-gana--waleed.vercel.app-0c4486)](https://gana-waleed.vercel.app) [![More projects](https://img.shields.io/badge/more%20projects-%40gana--waleed-04305f)](https://github.com/gana-waleed)

> Builds against [FirmSeal](https://github.com/gana-waleed/firmseal), another of my projects: clone it next to this repository (the Makefile looks in `../`).

**A RISC-V (RV32IM + Zicsr) emulator written from scratch in portable C99, with Machine and User privilege modes and spec-accurate Physical Memory Protection (PMP), running a tiny trusted execution environment: a secure monitor that keeps a device key in a PMP-protected vault and lets untrusted apps use the key, but never read it.**

This is the computer-architecture + embedded-security part of my portfolio, *cybersecurity + embedded systems: securing systems from the transistor to the browser*. It is purely defensive.

> Status: everything below runs and is tested, **on an emulator** (x86-64 Linux host). It is not silicon and has not run on a real RISC-V board yet. See [Honest limitations](#honest-limitations).

---

<!-- demo:start -->
<p align="center"><img src="docs/demo.svg" width="100%" alt="TinyTEE demo: Two attacks on the key vault, both stopped by the monitor. Animated replay of the real console output in examples/demo-output.txt."></p>
<!-- demo:end -->

## Why isolation matters on microcontrollers

A typical IoT device runs one firmware image in which every line of code can read every byte of memory: the Wi-Fi stack, the JSON parser, the OTA client and the device's secret key all share one address space. That means **one memory-safety bug anywhere is a key-extraction bug everywhere**. An attacker who finds a buffer overflow in a packet parser can read the key that authenticates the device to its cloud, clone it, or sign malicious firmware with it.

A trusted execution environment (TEE) breaks that chain. A small, carefully written *monitor* runs in the most privileged mode and is the only code that can touch the key. Everything else (the big, buggy code) runs in a less-privileged mode, and the **hardware** stops it from reading the monitor's memory. If the untrusted code is compromised, the attacker gets the untrusted code's privileges, not the key. They can ask the monitor to *use* the key (for example to MAC a message), but only through a narrow, validated interface.

On RISC-V microcontrollers the hardware feature that makes this possible is **PMP**, and the privilege split is **M-mode vs U-mode**. TinyTEE implements both in an emulator, and then builds the monitor and the attacks against it.

## What is inside

- **Emulator** (`emu/`, ~2,600 lines of commented C99, zero warnings with `-std=c99 -O2 -Wall -Wextra -Wpedantic -Werror`)
  - RV32I + M + Zicsr, Machine and User modes, precise traps (`mcause`, `mepc`, `mtval`, `mstatus.MPP/MPIE/MIE`, direct-mode `mtvec`), `mret`, `ecall`, `ebreak`, `wfi`, illegal-instruction, misaligned and access-fault exceptions, `mcycle`/`minstret` (+ `mcountinhibit`, `mcounteren`), and a CLINT timer interrupt (`mtime`/`mtimecmp`).
  - **PMP** per the privileged spec: 16 entries, `pmpcfg0-3`/`pmpaddr0-15`, OFF/TOR/NA4/NAPOT, R/W/X, lowest-numbered match wins, partial matches fail, M-mode bypasses unlocked entries but obeys locked ones, U-mode is denied by default, lock bits freeze entries (including the base of a locked TOR range). Checked on **every** fetch, load and store.
  - From-scratch **ELF32 loader**: every field bounds-checked with overflow-safe arithmetic, validate-everything-then-copy, malformed files rejected with a reason (fuzzed, see [Tests](#tests)).
  - CLI with `--trace` (pc, compact disassembly, privilege mode, trap events) and `--max-insns N`.
- **ISA conformance**: the official **riscv-tests** (`rv32ui-p`, `rv32um-p`, `rv32mi-p`) are cloned, built with clang + ld.lld and run through the `tohost` convention: **65 of 66 pass**; the one failure is by design ([details](#isa-conformance-official-riscv-tests)).
- **TEE firmware** (`firmware/`, clang for `rv32im_zicsr` + ld.lld + linker scripts)
  - **Secure monitor** (M-mode): programs PMP with a **locked** entry for its own code, protects its data and the key vault, proves the lock with a self-test, arms a watchdog, and drops to U-mode. Services via `ecall`: `print`, `exit`, `mac` (= **HMAC-SHA256 with the vault key**, using [FirmSeal](https://github.com/gana-waleed/firmseal)'s from-scratch crypto compiled for RV32, read-only reuse). Every app pointer is validated.
  - **Apps** (U-mode): `app_good`, `app_curious` (6 variants of forbidden accesses), `app_confused_deputy`, `app_overflow` (`-fstack-protector-strong`), `app_hog` (watchdog).
- **Tests**: 57 unit/end-to-end tests with 524 checks, all also clean under AddressSanitizer + UBSan.

## Architecture

```mermaid
flowchart LR
  subgraph HOST["Host process: tinytee (C99)"]
    LOADER["ELF32 loader"]
    subgraph BOARD["Emulated board"]
      HART["RV32IM hart<br/>M + U modes, CSRs, traps"] -->|"every fetch / load / store"| PMP["PMP unit<br/>16 entries"]
      PMP -->|"allowed"| BUS["System bus"]
      PMP -.->|"denied: access fault"| HART
      BUS --> RAM["RAM 1 MiB"]
      BUS --> UART["UART"]
      BUS --> FIN["Test finisher"]
      BUS --> CLINT["CLINT timer"]
      CLINT -.->|"MTIP"| HART
    end
    LOADER -->|"copies PT_LOAD segments"| RAM
  end
```

```mermaid
flowchart TB
  subgraph UMODE["U-mode: untrusted app"]
    APP["app_good / app_curious / app_confused_deputy / app_overflow / app_hog"]
  end
  subgraph MMODE["M-mode: secure monitor"]
    TRAP["trap_entry.S<br/>switch to monitor stack, save registers"]
    SVC["syscalls.c<br/>print / mac / exit<br/>uaccess.c: validate every pointer"]
    FAULT["fault report + terminate app"]
    VAULT[("key vault<br/>PMP: no U access")]
  end
  APP -->|"ecall (mcause 8)"| TRAP --> SVC
  SVC -->|"a0 = result, mret"| APP
  SVC -->|"HMAC-SHA256"| VAULT
  APP -.->|"direct load: PMP load access fault (mcause 5)"| FAULT
```

### Memory map

| Address | Size | What | Who can access it |
|---|---|---|---|
| `0x0010_0000` | 4 KiB | test finisher (end simulation with a code) | M only (no PMP grant for U) |
| `0x0200_0000` | 64 KiB | CLINT: `mtimecmp` at +0x4000, `mtime` at +0xBFF8 | M only |
| `0x1000_0000` | 256 B | UART: write a byte to +0 to print it | M only |
| `0x8000_0000` | 32 KiB | monitor code + rodata | PMP 0: NAPOT, **locked**, R-X for everyone |
| `0x8000_8000` | 16 KiB | monitor data + stack | PMP 1: NAPOT, no U access |
| `0x8000_C000` | 4 KiB | **key vault** | PMP 2: NAPOT, no U access |
| `0x8001_0000` | 32 KiB | app code + rodata (entry point) | PMP 3+4: TOR, U: R-X |
| `0x8001_8000` | 32 KiB | app data + stack | PMP 5: TOR, U: RW- |
| everything else | | | U-mode: denied (no matching entry) |

The device addresses follow the convention of QEMU's `virt` board. The layout lives in one header, [`firmware/common/layout.h`](firmware/common/layout.h), used by the C code **and** (through the C preprocessor) by both linker scripts.

## Demo

`make demo` boots ten TEE images (monitor + one app each) and checks every outcome. Real excerpts from [`examples/demo-output.txt`](examples/demo-output.txt):

```text
[monitor] TinyTEE secure monitor booting in M-mode
[monitor] PMP configured (U-mode is denied everything else):
[monitor]   0  0x80000000..0x80007fff  NAPOT L r-x  monitor code (locked)
[monitor]   1  0x80008000..0x8000bfff  NAPOT - ---  monitor data + stack
[monitor]   2  0x8000c000..0x8000cfff  NAPOT - ---  key vault
[monitor]   4  0x80010000..0x80017fff  TOR   - r-x  app code
[monitor]   5  0x80018000..0x8001ffff  TOR   - rw-  app data + stack
[monitor] lock self-test: tried to make entry 0 RWX -> write ignored, entry still locked
[monitor] watchdog armed: app budget 10000000 timer ticks
[monitor] dropping to U-mode, app entry 0x80010000
[app_good] running in U-mode; asking the monitor for MACs (the key never leaves the vault)
[app_good] HMAC-SHA256(vault key, "hello from U-mode") = e3f82dd768f612d7e102f38df7d02bc4e32dced979b62002ec36867169f0048b
...
-- the same MACs computed on the host (FirmSeal C on x86-64, demo key):
   "hello from U-mode": host e3f82dd768f612d7e102f38df7d02bc4e32dced979b62002ec36867169f0048b  MATCH
```

The untrusted app reads the vault directly:

```text
[app_curious] reading the key vault directly at 0x8000c000...
[monitor] FAULT in app: load access fault (mcause 5)
[monitor]   pc      = 0x800103d8 (app code)
[monitor]   address = 0x8000c000 (KEY VAULT)
[monitor] PMP blocked the access before it reached memory
[monitor] terminating the app
```

The app tries to make the monitor do it instead (the confused-deputy attack):

```text
[app_confused_deputy] print(key vault, 32): make the monitor print the key
[monitor] print: rejected source buffer [0x8000c000, +32) - not inside app memory (starts in KEY VAULT)
[app_confused_deputy]   -> rejected (TEE_ERR_BAD_POINTER)
...
[app_confused_deputy] mac(len = 0xfffff000): addr + len wraps around 2^32
[monitor] mac: rejected message buffer [0x80018000, +0xfffff000) - not inside app memory (starts in app data/stack)
[app_confused_deputy]   -> rejected (TEE_ERR_BAD_POINTER)
[app_confused_deputy] 6 of 6 malicious requests rejected
```

A stack overflow in a packet parser, caught by the compiler's canary:

```text
[app_overflow] parsing a malicious packet that claims 28 bytes for a 16-byte buffer...
[monitor] STACK SMASHING DETECTED in the app
[monitor]   failed canary check at pc 0x80010528 (app code)
[monitor] terminating the app before the corrupted return address is used
```

The other runs: reading the monitor's stack, patching the monitor's code, writing the UART directly, executing injected code from the data region (W^X), rewriting `pmpcfg0` from U-mode (illegal instruction), and an infinite loop stopped by the watchdog timer interrupt. Summary line of the real run: `14 of 14 checks as expected`. The demo ends with a `--trace` excerpt of the exact instruction that touched the vault:

```text
[U] 800103d8: 00042403  lw s0, 0(s0)
[U] trap: load access fault (mcause=0x00000005, mtval=0x8000c000, mepc=0x800103d8) -> mtvec 0x80000044
[M] 80000044: 34011173  csrrw sp, mscratch, sp
```

## ISA conformance (official riscv-tests)

`make isa-tests` clones [riscv-software-src/riscv-tests](https://github.com/riscv-software-src/riscv-tests) and its `env` submodule into `build/` (never vendored), builds every `rv32ui-p`, `rv32um-p` and `rv32mi-p` test listed in their Makefrags with clang + ld.lld and their own linker script, and runs them on tinytee via `tohost`. Real result, recorded in [`examples/isa-tests.txt`](examples/isa-tests.txt) (riscv-tests commit `bcffa2b`):

| Suite | Result |
|---|---|
| rv32ui-p (base integer) | 41 / 42 pass |
| rv32um-p (multiply/divide) | 8 / 8 pass |
| rv32mi-p (machine mode: CSRs, traps, misaligned, counters, `pmpaddr`, ...) | 16 / 16 pass |
| **Total** | **65 / 66 pass** |

The failing test, `rv32ui-p-ma_data`, checks that misaligned loads/stores *work*. The spec allows a hart either to support them or to raise address-misaligned exceptions; tinytee raises the exceptions by design (and passes `rv32mi-p-ma_addr` and the four `*-misaligned` tests that check exactly that), so the script reports it as an expected failure. To build the tests with LLVM instead of GNU tools, the script patches a *copy* of the test environment in `build/` in three documented, logic-neutral ways (see [`tools/isa/run-isa-tests.sh`](tools/isa/run-isa-tests.sh)). I also confirmed the harness detects bugs: an emulator with a deliberately broken `sub` and `remu` fails `rv32ui-p-sub` and `rv32um-p-remu`.

## Tests

`make test` builds a small self-written harness (no dependencies) and runs **57 tests / 524 checks**; `make asan` rebuilds everything with `-fsanitize=address,undefined` and reruns the tests and the demo. Real result: `57 tests, 524 checks: 0 tests failed, 0 checks failed` in both builds.

| Suite | What it covers |
|---|---|
| Decode and execute | encoders/decoders checked against `llvm-mc` encodings, every immediate format, ALU, shifts by >= 32 (low 5 bits only), sign extension of loads, `x0` hard-wired, M-extension corner cases (divide by zero, `-2^31 / -1`), branches, `jal`/`jalr` (bit 0 cleared, rd = rs1), misaligned targets, 13 illegal encodings |
| CSRs, traps, timer | U-mode touching M CSRs -> illegal instruction, read-only CSRs, `mcounteren`, WARL fields, trap entry state from U and M, `mret`, precise faults, counters, timer interrupt in M vs U, `wfi` and `mstatus.TW` |
| PMP | NAPOT/NA4/TOR address computation with worked examples, priority, partial overlap, M-mode bypass, lock semantics (incl. locked TOR base), WARL legalisation, and the TEE's whole policy as an 18-row table |
| ELF loader | 28 malformed-header cases, truncations, unterminated symbol names, "rejected file leaves RAM untouched", and a **seeded fuzz loop**: 20,000 mutated files (7,003 accepted, 12,997 rejected) + 5,000 random files, no crash, no out-of-bounds access under ASan |
| Pointer validation | the monitor's `uaccess.c` compiled for the host: edge cases, the `addr + len` wrap-around attack, read vs write policy |
| End-to-end | boots all ten firmware images in-process: exit code, reported fault cause and address, MACs recomputed on the host, PMP lock still set, and the key never appears in any output |

## Emulation speed

Measured with `make bench` on this project's development machine, a **cloud VM** (Intel Xeon @ 2.80 GHz, 4 vCPUs; tinytee is single-threaded). Workload: `app_bench`, 300 x SHA-256 over 4 KiB **in U-mode with PMP fully configured**, so every access goes through the PMP check; 122,224,083 instructions per run. Speed = retired instructions / CPU time (`clock()`).

| Build | Recorded run (3 runs, [`examples/bench-output.txt`](examples/bench-output.txt)) | Range over all my runs |
|---|---|---|
| default, `gcc -O2` | 56.3 / 52.1 / 47.7 million instructions/s | 44 - 58 |
| `gcc -O3 -flto` (same sources) | 94.7 / 95.6 / 104.1 million instructions/s | 79 - 108 |

A shared cloud VM is noisy, so treat these as an order of magnitude: about **50 MIPS** with the project's default flags and about **100 MIPS** with LTO. Profiling with gprof showed the PMP check and cross-file calls dominating, which is why the hot bus helpers are `static inline` and the PMP keeps pre-decoded ranges and a count of active entries (together about +40% at `-O2`).

## Build and run

Requirements: `gcc`, `make`, `clang`, `ld.lld`, `llvm-objcopy` (Ubuntu: `apt-get install clang lld llvm`). `make test` and `make demo` need no network.

```sh
make            # emulator, firmware images, host tools
make test       # 57 unit + end-to-end tests
make asan       # the same under AddressSanitizer + UBSan, plus the demo
make demo       # boot every TEE image, narrate, check outcomes
make isa-tests  # clone + run the official riscv-tests (needs network)
make bench      # emulation speed
./build/tinytee --trace --max-insns 50 build/firmware/tee_app_good.elf
```

Exit status of `tinytee`: the program's exit code (finisher or `tohost`; the OS keeps only the low 8 bits), 2 for a usage error, 3 for an unreadable or rejected ELF file, 124 when `--max-insns` is reached.

## Design decisions

- **PMP sits between the core and the bus.** The bus knows nothing about privilege; `cpu.c` asks `pmp.c` first and only then lets the access reach RAM or a device, like a real core's PMP unit. Ranges are decoded once per CSR write, not per access.
- **Precise exceptions.** Every executor checks everything that can fail (alignment, PMP, bus) before writing its destination register, so a faulting instruction changes nothing and `mepc` points at it. Tests check that `rd` is untouched after faults.
- **No implementation-defined C.** Sign extension, arithmetic right shift and signed comparison are done with unsigned arithmetic, not casts and `>>` on negative values, so results do not depend on the host compiler. Memory is assembled byte by byte, so the host's endianness does not matter.
- **Locked monitor code, and its trade-off.** With standard PMP a locked entry applies the *same* permissions to every mode, so the locked R-X entry that makes monitor code immutable (even against monitor bugs) also lets U-mode read and execute that code. This is acceptable because code holds no secrets (the key is only in the vault, defined in its own translation unit so the compiler cannot copy key bytes into instructions; verified with `llvm-objcopy` on the image) and executing monitor code in U-mode gives no privilege. The Smepmp extension removes the trade-off (roadmap).
- **Validate pointers against the app's own permissions.** `uaccess.c` mirrors the PMP grants: the app may pass readable buffers from its code or data, but output buffers only from its data region, otherwise the monitor would write into app code on the app's behalf and break W^X. Range checks never compute `addr + len`.
- **Untrusted stack is never used.** The trap vector swaps to the monitor stack with `csrrw sp, mscratch, sp` before saving anything; `mscratch = 0` while the monitor runs, so a trap inside the monitor is detected and stops the board. `enter_user` clears every register except the argument.
- **The app is an opaque blob.** Each app is linked on its own, turned into a flat binary and embedded in the monitor image with `.incbin`, like a secure-boot image carrying non-secure firmware.
- **Deterministic time.** `mtime` advances one tick per step, so runs, traces, instruction counts and the watchdog are reproducible, and the tests can compare exact output.

## Honest limitations

- **An emulator, not silicon.** Nothing here has run on real RISC-V hardware. It is **not cycle-accurate**: one instruction per tick, no pipeline, caches or bus timing.
- **No S-mode and no MMU** (no virtual memory, no `satp`, no delegation); no C, A, F or D extensions; **single hart**; direct-mode `mtvec` only; misaligned accesses always trap; no `mstatus.MPRV`; no debug triggers (`tselect` reads 0); PMP granularity is 4 bytes.
- **No Smepmp**, hence the locked-code trade-off above.
- **No side-channel or fault-injection resistance.** The emulator does not model timing, power or glitches, so it cannot show resistance to them; the crypto is FirmSeal's (constant-time compare, key wiping), but there are no DPA or fault countermeasures.
- One app per boot, no scheduling: "terminating the app" ends the simulation. The app image is not authenticated before it starts (no secure boot in this project), there is no attestation, the stack canary is device-unique but not randomised per boot (no TRNG), and the monitor itself is not compiled with the stack protector.
- The vault key is a **published demo key** so the host can check the MACs.
- ISA conformance is checked with riscv-tests only (not the RISC-V architectural test suite / RISCOF), and `ma_data` is an expected failure.

## TrustZone-M and Keystone, in one paragraph

**ARM TrustZone-M** (ARMv8-M, e.g. Cortex-M33) builds the split into the CPU: every address is Secure or Non-secure according to the SAU/IDAU, the core has banked stack pointers and MPUs per state, and non-secure code may only enter secure code through `SG` (secure gateway) instructions in non-secure-callable regions. TinyTEE gets the same "small trusted world, big untrusted world" structure from much simpler RISC-V parts: M/U privilege modes, PMP regions, and `ecall` as the only gate. **Keystone** is the closest relative: an open-source RISC-V TEE framework whose security monitor also runs in M-mode and uses PMP, but it isolates multiple enclaves alongside an untrusted OS in S-mode, reprograms PMP on every switch, measures enclaves and supports remote attestation. TinyTEE is a teaching-sized version of that idea (one app, no OS, no attestation) that makes every mechanism visible, down to the emulated PMP comparator.

## Roadmap

- **Smepmp** (`mseccfg.MML/MMWP/RLB`): locked rules become M-only, so monitor code can be immutable *and* invisible to U-mode.
- **Timer-driven preemption**: several apps, a scheduler in the monitor, PMP reprogrammed on every context switch.
- **Attestation and secure boot**: verify the app blob's HMAC with FirmSeal before starting it, and let the monitor MAC a measurement of the running app with a derived key.
- `mstatus.MPRV`-based copy-in/copy-out as defence in depth for the pointer checks.
- **A real board**: port the monitor to an ESP32-C3 (an RV32IMC core with PMP) or another RISC-V MCU with PMP; that also means adding the C extension to the emulator.

## Repository layout

```text
emu/        the emulator: cpu.c (fetch/decode/execute/traps), csr.c, pmp.c,
            bus.c (RAM, UART, finisher, CLINT), elf.c, disasm.c, main.c
firmware/   monitor/ (start.S, trap_entry.S, monitor.c, syscalls.c, uaccess.c,
            console.c, vault.c, linker script), apps/ (crt0.S, tee_api.c, apps,
            linker script), lib/ (mem.c, CSR macros), common/ (layout, ABI, key)
tests/      harness, rvasm (tiny assembler for tests), one file per suite
tools/      demo.sh, host_mac.c, isa/run-isa-tests.sh, isa/weak_handlers.S
docs/       HOW-IT-WORKS.md (deep dive + interview questions), THREAT-MODEL.md
examples/   real outputs: demo, riscv-tests results, benchmark
```

Further reading: [docs/HOW-IT-WORKS.md](docs/HOW-IT-WORKS.md) and [docs/THREAT-MODEL.md](docs/THREAT-MODEL.md).

## Author and license

Gana Waleed, Software Engineering, Egyptian Chinese University (class of 2027). MIT License, see [LICENSE](LICENSE).
