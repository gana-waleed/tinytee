#!/bin/sh
# demo.sh - boot every TinyTEE image on the emulator and narrate the result.
#
#   tools/demo.sh <tinytee> <firmware-dir> <host_mac>
#
# Each image is the secure monitor plus ONE untrusted app; every run is a
# fresh boot. The script checks each run's exit code and, for app_good,
# recomputes the MACs on the host. Exit status 0 only if everything
# behaved as expected.
set -u

EMU=$1
FW=$2
HOST_MAC=$3
LOG=$(mktemp)
trap 'rm -f "$LOG"' EXIT

runs=0
ok=0
first=1

banner() {
    echo
    echo "======================================================================"
    echo "== $1"
    echo "======================================================================"
}

# run <app> <expected exit code> <title>
run() {
    banner "$3"
    echo "\$ tinytee $FW/tee_$1.elf"
    "$EMU" "$FW/tee_$1.elf" > "$LOG" 2>&1
    rc=$?
    if [ $first -eq 1 ]; then
        cat "$LOG"
        first=0
    else
        # Same boot log every time: show it once, then only what differs.
        sed '/booting in M-mode/,/dropping to U-mode/c\
[monitor] ... boot, PMP setup, lock self-test and watchdog as above ...' "$LOG"
    fi
    runs=$((runs + 1))
    if [ "$rc" -eq "$2" ]; then
        ok=$((ok + 1))
        echo "-> exit code $rc, as expected"
    else
        echo "-> exit code $rc, EXPECTED $2"
    fi
}

# check_mac <label printed by app_good> <host_mac argument>
check_mac() {
    tee=$(grep -F "HMAC-SHA256(vault key, $1) = " "$LOG" | sed 's/.* = //')
    host=$("$HOST_MAC" "$2")
    runs=$((runs + 1))
    if [ -n "$tee" ] && [ "$tee" = "$host" ]; then
        ok=$((ok + 1))
        echo "   $1: host $host  MATCH"
    else
        echo "   $1: host $host  MISMATCH (TEE said '$tee')"
    fi
}

run app_good 0 "app_good: uses the key through the monitor, never sees it"
echo "-- the same MACs computed on the host (FirmSeal C on x86-64, demo key):"
check_mac '"hello from U-mode"' "hello from U-mode"
check_mac '"firmware v1.0.0 measurement"' "firmware v1.0.0 measurement"
check_mac '"" (empty)' ""
check_mac '1000-byte pattern' --pattern

run app_curious 100 "app_curious: reads the key vault directly"
run app_confused_deputy 0 \
    "app_confused_deputy: tricks the monitor with bad pointers (0 = all rejected)"
run app_overflow 101 "app_overflow: stack buffer overflow in a packet parser"

run app_curious_monitor_data 100 "more attacks (1/5): read the monitor's stack"
run app_curious_monitor_code 100 "more attacks (2/5): patch the monitor's code"
run app_curious_uart 100 "more attacks (3/5): bypass the monitor, write the UART"
run app_curious_exec_data 100 "more attacks (4/5): execute injected code from app data"
run app_curious_pmp_csr 100 "more attacks (5/5): switch PMP off from U-mode"
run app_hog 102 "app_hog: never yields the CPU (watchdog timer interrupt)"

banner "--trace excerpt: the instruction that touched the vault (app_curious)"
"$EMU" --trace "$FW/tee_app_curious.elf" 2>/dev/null |
    grep -B 3 -A 2 'trap: load access fault'

banner "summary"
echo "$ok of $runs checks as expected"
[ "$ok" -eq "$runs" ]
