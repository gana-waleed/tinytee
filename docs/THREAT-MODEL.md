# TinyTEE threat model

What TinyTEE protects, from whom, how, and where the protection ends. "Demonstrated" points to the demo app or test that exercises a claim.

## System summary

One RV32 hart. A **secure monitor** runs in M-mode and is the only code that may use the **device key**, stored in a 4 KiB **key vault** region. One **untrusted app** runs in U-mode and can request three services through `ecall`: `print`, `mac` (HMAC-SHA256 with the vault key) and `exit`. PMP, configured by the monitor before the app starts, decides which memory the app can touch.

## Assets

| Asset | Property we want | Where it lives |
|---|---|---|
| **Vault key** (32 bytes) | confidentiality: the app must never learn it; integrity: nobody may change it | `.vault` at `0x8000_C000` |
| Monitor code | integrity: nothing may modify it after boot, not even the monitor itself | `0x8000_0000`, 32 KiB |
| Monitor data and stack (trap frames, HMAC state) | confidentiality and integrity | `0x8000_8000`, 16 KiB |
| PMP configuration | integrity: the app must not weaken it | `pmpcfg*` / `pmpaddr*` CSRs |
| Devices (UART, finisher, timer) | only the monitor may drive them | MMIO |
| Availability of the CPU | the app must not keep it forever | CLINT timer |

## Adversary

A **malicious or compromised app**: it has arbitrary code execution in U-mode, for example after exploiting a bug in its own parser. It knows the full design and the source code (Kerckhoffs: nothing relies on secrecy of the code), and can execute any instruction, load/store any address, call `ecall` with any register values, jump anywhere, and loop forever.

Also considered: a **buggy monitor** in one narrow sense: a memory-safety bug that tries to overwrite monitor code (the lock bit stops it).

## Trust assumptions

- The hardware (here: the emulator) implements the ISA and PMP correctly. (Evidence: riscv-tests, unit tests; see the README.)
- The monitor's code is correct and minimal; it is the trusted computing base, together with FirmSeal's crypto it links.
- The image (monitor + vault + app) was put into memory by a trusted process. TinyTEE itself does **not** verify the app image at boot.
- Single hart, and the monitor runs with interrupts disabled: nothing else executes while the monitor checks and uses an app buffer.
- No other bus masters (DMA, debugger) exist.

## What PMP and the monitor protect

| Threat (app action) | Mechanism | Result | Demonstrated |
|---|---|---|---|
| Load from the vault | PMP entry 2: no U permission | load access fault, app terminated | `app_curious` |
| Read monitor data / stack | PMP entry 1: no U permission | load access fault | `app_curious_monitor_data` |
| Patch monitor code | PMP entry 0: locked R-X (applies to M too) | store access fault | `app_curious_monitor_code` |
| Monitor bug tries to make its code writable | lock bit: `pmpcfg0` byte 0 and `pmpaddr0` frozen | write ignored; boot self-test | boot log, `test_lock_bit` |
| Drive the UART / finisher / timer directly | no PMP entry for devices + default deny for U | store access fault | `app_curious_uart` |
| Execute injected code from data or stack | PMP entry 5: RW- (no X) | instruction access fault | `app_curious_exec_data` |
| Modify its own code | PMP entry 4: R-X (no W) | store access fault | `test_tee_policy` |
| Reconfigure PMP, read `mstatus`, `mret` to M | CSR privilege bits / `mret` illegal in U | illegal instruction | `app_curious_pmp_csr`, `test_csr_trap.c` |
| Any address not granted (unassigned RAM, holes) | no matching entry => U denied | access fault | `test_tee_policy` |
| Make the monitor read the vault for it (`print`, `mac` with a vault pointer) | `uaccess.c`: buffers must be app-readable | `TEE_ERR_BAD_POINTER` | `app_confused_deputy` |
| Make the monitor write monitor memory or app code | `uaccess.c`: output must be app-writable | `TEE_ERR_BAD_POINTER` | `app_confused_deputy` |
| Integer wrap-around in `addr + len` | overflow-safe range check | `TEE_ERR_BAD_POINTER` | `app_confused_deputy`, `test_uaccess.c` |
| Point `sp` at monitor memory, then trap | trap entry switches to the monitor stack first | monitor never uses the app's `sp` | design (`trap_entry.S`) |
| Learn monitor values from registers | `enter_user` clears all registers; trap exit restores the app's own values | only `a0` (the result) changes | design |
| Stack buffer overflow inside the app | `-fstack-protector-strong`, monitor-reported | app terminated before `ret` | `app_overflow` |
| Infinite loop / never yield | CLINT watchdog; U-mode cannot mask M interrupts | timer interrupt, app terminated | `app_hog` |
| Build a precise timer for side channels | `mcounteren = 0` | `rdcycle`/`rdtime`/`rdinstret` illegal | `test_counter_access_needs_mcounteren` |

What the app *can* legitimately do with the key: obtain HMAC tags over messages of its choice. That is the intended interface (a MAC oracle), not a leak of the key: HMAC-SHA256 does not reveal its key from chosen-message tags. If an app should not even have that, the service needs an access policy (roadmap: attestation and per-app keys).

## What is not protected (out of scope, or known gaps)

- **Monitor code is readable and executable by U-mode.** A consequence of using a locked entry with standard PMP (see HOW-IT-WORKS section 6). Code contains no secrets and executing it in U-mode gives no privilege, so this is accepted; Smepmp (`mseccfg.MML`) would remove it.
- **Side channels.** Timing, cache, power and electromagnetic leakage are not modelled by the emulator and are not defended beyond FirmSeal's constant-time tag comparison and key wiping. The `mac` service's running time depends on the message length (public), not on the key.
- **Physical and fault-injection attacks.** Voltage or clock glitching, laser fault injection, probing, decapping: out of scope. A glitch that skips the PMP configuration or the lock self-test is not countered.
- **Other bus masters.** PMP only checks the hart's own accesses. A DMA engine or debugger (JTAG) on a real chip bypasses it entirely; a real device needs an IOPMP / bus firewall and a locked debug port.
- **Bugs in the monitor itself.** M-mode bypasses unlocked PMP entries, so a memory-safety bug in the monitor's services could expose the vault. Mitigation is keeping the monitor small (about 9 KB of code and rodata including the crypto), validating every input, and testing. The monitor is not compiled with the stack protector.
- **Multi-hart TOCTOU.** With several harts, another hart could change a buffer between the monitor's check and its use; the fix (copy-in before validating) is not implemented because tinytee has one hart.
- **No secure boot or attestation.** The app blob is not authenticated before it runs, and nothing proves to a remote party which app is running.
- **Canary entropy.** The stack canary is device-unique (derived from the key) but identical on every boot; no TRNG.
- **Demo key.** The vault key is published so that the host can verify the MACs; a real deployment would provision a unique secret key per device into OTP / eFuses.
- **Denial of service by the app through `ecall`.** Each `mac` call is bounded by the app's memory size (at most 64 KiB hashed per call) and the watchdog bounds total time; there is no rate limiting.

## Where to look in the code

- PMP plan and lock self-test: `firmware/monitor/monitor.c`
- Trap entry, stack switch, register clearing: `firmware/monitor/trap_entry.S`
- Service handlers and fault reports: `firmware/monitor/syscalls.c`
- Pointer validation: `firmware/monitor/uaccess.c`
- PMP semantics in the "hardware": `emu/pmp.c`
- CSR privilege rules: `emu/csr.c`
