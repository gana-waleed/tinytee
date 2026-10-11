# TinyTEE - a RISC-V emulator with PMP and a tiny trusted execution
# environment (secure monitor + untrusted apps).
#
#   make            emulator, firmware images and host tools
#   make test       unit + end-to-end tests (needs clang, ld.lld, llvm-objcopy)
#   make asan       the same tests with AddressSanitizer + UBSan, then the demo
#   make firmware   only the RV32 firmware images
#   make demo       boot every TEE image and print a readable log
#   make isa-tests  official riscv-tests (clones them into build/; needs network)
#   make bench      measure emulation speed (instructions per second)
#   make clean      remove build/
#
# Host code is plain C99 compiled straight from the sources; firmware is
# cross-compiled with clang for rv32im_zicsr and linked with ld.lld.

CC       = gcc
CFLAGS   = -std=c99 -O2 -Wall -Wextra -Wpedantic -Werror
SANITIZE = -fsanitize=address,undefined -fno-omit-frame-pointer \
           -fno-sanitize-recover=all -g -O1
BUILD    = build
FW       = $(BUILD)/firmware

# FirmSeal's from-scratch crypto, reused read-only (never modified).
FIRMSEAL   = ../firmseal/src/crypto
CRYPTO_SRC = $(FIRMSEAL)/sha256.c $(FIRMSEAL)/hmac_sha256.c $(FIRMSEAL)/ct.c

# ---- Emulator ---------------------------------------------------------
EMU_CORE = emu/bus.c emu/cpu.c emu/csr.c emu/disasm.c emu/elf.c emu/pmp.c
EMU_HDR  = $(wildcard emu/*.h)
EMU      = $(BUILD)/tinytee

# ---- Tests and host tools -----------------------------------------------
TEST_SRC  = tests/harness.c tests/test_main.c tests/test_exec.c \
            tests/test_csr_trap.c tests/test_pmp.c tests/test_elf.c \
            tests/test_uaccess.c tests/test_e2e.c tests/rvasm.c
TEST_HDR  = $(wildcard tests/*.h)
TEST_INC  = -Iemu -Ifirmware/common -Ifirmware/monitor -I$(FIRMSEAL)
TESTS     = $(BUILD)/tinytee_tests
HOST_MAC  = $(BUILD)/host_mac

# ---- RV32 firmware --------------------------------------------------------
RV_CC      = clang --target=riscv32-unknown-elf -march=rv32im_zicsr -mabi=ilp32
RV_LD      = ld.lld
RV_OBJCOPY = llvm-objcopy
RV_CFLAGS  = -std=c99 -O2 -g -Wall -Wextra -Wpedantic -Werror \
             -ffreestanding -nostdlib -mno-relax \
             -Ifirmware/common -Ifirmware/lib -Iemu -I$(FIRMSEAL)
MON_CFLAGS = $(RV_CFLAGS) -Ifirmware/monitor
APP_CFLAGS = $(RV_CFLAGS) -Ifirmware/apps -fstack-protector-strong
LD_CPP     = clang -E -P -undef -x c -Ifirmware/common
FW_HDR     = $(wildcard firmware/*/*.h) emu/platform.h

MON_OBJS = $(addprefix $(FW)/mon/, start.o trap_entry.o syscalls.o \
             uaccess.o console.o vault.o mem.o sha256.o hmac_sha256.o ct.o)
APP_RUNTIME = $(addprefix $(FW)/app/, crt0.o tee_api.o mem.o)

# One TEE image per app. app_curious is built six times, once per attack.
CURIOUS_APPS = app_curious app_curious_monitor_data app_curious_monitor_code \
               app_curious_uart app_curious_exec_data app_curious_pmp_csr
DEMO_APPS    = app_good $(CURIOUS_APPS) app_confused_deputy app_overflow \
               app_hog
IMAGES       = $(DEMO_APPS:%=$(FW)/tee_%.elf) $(FW)/tee_app_bench.elf

.PHONY: all test asan firmware demo isa-tests bench clean
.SECONDARY: # keep intermediate .bin/.o files

all: $(EMU) firmware $(HOST_MAC)

firmware: $(IMAGES)

# ---- Host builds ------------------------------------------------------------

$(EMU): emu/main.c $(EMU_CORE) $(EMU_HDR) | $(BUILD)
	$(CC) $(CFLAGS) emu/main.c $(EMU_CORE) -o $@

$(TESTS): $(TEST_SRC) $(TEST_HDR) $(EMU_CORE) $(EMU_HDR) \
          firmware/monitor/uaccess.c $(CRYPTO_SRC) $(FW_HDR) | $(BUILD)
	$(CC) $(CFLAGS) $(TEST_INC) $(TEST_SRC) $(EMU_CORE) \
	    firmware/monitor/uaccess.c $(CRYPTO_SRC) -o $@

$(HOST_MAC): tools/host_mac.c $(CRYPTO_SRC) $(FW_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -Ifirmware/common -I$(FIRMSEAL) tools/host_mac.c \
	    $(CRYPTO_SRC) -o $@

# Same sources with more aggressive optimisation, only for `make bench`.
$(BUILD)/tinytee-fast: emu/main.c $(EMU_CORE) $(EMU_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -O3 -flto emu/main.c $(EMU_CORE) -o $@

$(BUILD)/asan/tinytee: emu/main.c $(EMU_CORE) $(EMU_HDR)
	@mkdir -p $(BUILD)/asan
	$(CC) $(CFLAGS) $(SANITIZE) emu/main.c $(EMU_CORE) -o $@

$(BUILD)/asan/tinytee_tests: $(TEST_SRC) $(TEST_HDR) $(EMU_CORE) $(EMU_HDR) \
          firmware/monitor/uaccess.c $(CRYPTO_SRC) $(FW_HDR)
	@mkdir -p $(BUILD)/asan
	$(CC) $(CFLAGS) $(SANITIZE) $(TEST_INC) $(TEST_SRC) $(EMU_CORE) \
	    firmware/monitor/uaccess.c $(CRYPTO_SRC) -o $@

# ---- Firmware: linker scripts (preprocessed so they share layout.h) ---------

$(FW)/monitor.ld: firmware/monitor/monitor.ld.S firmware/common/layout.h | $(FW)
	$(LD_CPP) $< -o $@

$(FW)/app.ld: firmware/apps/app.ld.S firmware/common/layout.h | $(FW)
	$(LD_CPP) $< -o $@

# ---- Firmware: monitor objects (M-mode) --------------------------------------

$(FW)/mon/%.o: firmware/monitor/%.c $(FW_HDR) | $(FW)
	$(RV_CC) $(MON_CFLAGS) -c $< -o $@

$(FW)/mon/%.o: firmware/monitor/%.S $(FW_HDR) | $(FW)
	$(RV_CC) $(MON_CFLAGS) -c $< -o $@

$(FW)/mon/%.o: firmware/lib/%.c $(FW_HDR) | $(FW)
	$(RV_CC) $(MON_CFLAGS) -c $< -o $@

$(FW)/mon/%.o: $(FIRMSEAL)/%.c | $(FW)
	$(RV_CC) $(MON_CFLAGS) -c $< -o $@

# A second monitor build without the watchdog, for the benchmark image,
# which deliberately runs for a long time.
$(FW)/mon/monitor_nowd.o: firmware/monitor/monitor.c $(FW_HDR) | $(FW)
	$(RV_CC) $(MON_CFLAGS) -DTEE_APP_BUDGET_TICKS=0 -c $< -o $@

# ---- Firmware: app objects (U-mode, with stack protector) --------------------

$(FW)/app/%.o: firmware/apps/%.c $(FW_HDR) | $(FW)
	$(RV_CC) $(APP_CFLAGS) -c $< -o $@

$(FW)/app/%.o: firmware/apps/%.S $(FW_HDR) | $(FW)
	$(RV_CC) $(APP_CFLAGS) -c $< -o $@

$(FW)/app/%.o: firmware/lib/%.c $(FW_HDR) | $(FW)
	$(RV_CC) $(APP_CFLAGS) -c $< -o $@

$(FW)/app/%.o: $(FIRMSEAL)/%.c | $(FW)
	$(RV_CC) $(APP_CFLAGS) -c $< -o $@

$(FW)/app/app_curious.o:              ATTACK = 1
$(FW)/app/app_curious_monitor_data.o: ATTACK = 2
$(FW)/app/app_curious_monitor_code.o: ATTACK = 3
$(FW)/app/app_curious_uart.o:         ATTACK = 4
$(FW)/app/app_curious_exec_data.o:    ATTACK = 5
$(FW)/app/app_curious_pmp_csr.o:      ATTACK = 6
$(CURIOUS_APPS:%=$(FW)/app/%.o): firmware/apps/app_curious.c $(FW_HDR) | $(FW)
	$(RV_CC) $(APP_CFLAGS) -DATTACK=$(ATTACK) -c $< -o $@

# The benchmark app carries its own copy of SHA-256.
$(FW)/app/app_bench.elf: $(FW)/app/sha256.o $(FW)/app/ct.o

$(FW)/app/%.elf: $(FW)/app/%.o $(APP_RUNTIME) $(FW)/app.ld
	$(RV_LD) -T $(FW)/app.ld $(APP_RUNTIME) $< \
	    $(filter-out $< $(APP_RUNTIME),$(filter %.o,$^)) -o $@

$(FW)/app/%.bin: $(FW)/app/%.elf
	$(RV_OBJCOPY) -O binary $< $@

# ---- Firmware: TEE images = monitor + vault + one app blob -------------------

$(FW)/img/%.o: $(FW)/app/%.bin firmware/monitor/app_image.S | $(FW)
	$(RV_CC) -DAPP_BIN='"$<"' -c firmware/monitor/app_image.S -o $@

$(FW)/tee_app_bench.elf: $(FW)/img/app_bench.o $(MON_OBJS) \
                         $(FW)/mon/monitor_nowd.o $(FW)/monitor.ld
	$(RV_LD) -T $(FW)/monitor.ld $(MON_OBJS) $(FW)/mon/monitor_nowd.o $< -o $@

$(FW)/tee_%.elf: $(FW)/img/%.o $(MON_OBJS) $(FW)/mon/monitor.o $(FW)/monitor.ld
	$(RV_LD) -T $(FW)/monitor.ld $(MON_OBJS) $(FW)/mon/monitor.o $< -o $@

# ---- Directories ---------------------------------------------------------------

$(BUILD):
	mkdir -p $@

$(FW):
	mkdir -p $(FW)/mon $(FW)/app $(FW)/img

# ---- Running things ----------------------------------------------------------------

test: $(TESTS) firmware
	./$(TESTS) $(FW)

asan: $(BUILD)/asan/tinytee_tests $(BUILD)/asan/tinytee $(HOST_MAC) firmware
	./$(BUILD)/asan/tinytee_tests $(FW)
	sh tools/demo.sh $(BUILD)/asan/tinytee $(FW) $(HOST_MAC) > $(BUILD)/asan/demo.txt
	@echo "asan: demo ran cleanly under AddressSanitizer + UBSan"

demo: $(EMU) $(HOST_MAC) firmware
	sh tools/demo.sh $(EMU) $(FW) $(HOST_MAC) | tee $(BUILD)/demo-output.txt

isa-tests: $(EMU)
	sh tools/isa/run-isa-tests.sh $(EMU) $(BUILD)

bench: $(EMU) $(BUILD)/tinytee-fast $(FW)/tee_app_bench.elf
	@echo "Workload: 300 x SHA-256(4 KiB) in U-mode, PMP active (app_bench)"
	@echo "== default build (gcc -O2), 3 runs"
	@for i in 1 2 3; do ./$(EMU) --stats $(FW)/tee_app_bench.elf > /dev/null || exit 1; done
	@echo "== gcc -O3 -flto build, 3 runs"
	@for i in 1 2 3; do ./$(BUILD)/tinytee-fast --stats $(FW)/tee_app_bench.elf > /dev/null || exit 1; done

clean:
	rm -rf $(BUILD)
