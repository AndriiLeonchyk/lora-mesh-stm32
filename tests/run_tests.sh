#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Andrii Leonchyk
# Builds and runs all host (PC) unit tests. Usage: sh tests/run_tests.sh
# Used by GitHub Actions; on Windows use tests/run_tests.ps1.
set -u
cd "$(dirname "$0")/.." || exit 1

CC=${CC:-gcc}
CFLAGS="-std=c11 -Wall -Wextra -Werror -Icore -Iradio -Iplatform/sim"
CORE="core/crc16.c core/packet.c core/dedup.c core/mesh.c core/link_stats.c core/airtime.c core/duty_cycle.c core/mesh_app.c core/aes.c core/ccm.c core/replay.c core/secure.c core/flash_log.c core/neighbor.c platform/sim/sim.c radio/sx1276.c"
TESTS="test_packet test_crc16 test_packet_edge test_mesh test_sx1276_regs test_sx1276 test_link_stats test_mesh_app test_crypto test_secure test_flash_log test_stm32_store test_neighbor test_sim"
OUT=${TMPDIR:-/tmp}/lora-mesh-tests
mkdir -p "$OUT"

failed=0
# STM32 storage code, tested with a RAM fake of the flash (see the test).
PORT="-Iplatform/stm32/port platform/stm32/port/boot_counter.c platform/stm32/port/replay_store.c"

for t in $TESTS; do
    EXTRA=""
    if [ "$t" = "test_stm32_store" ]; then
        EXTRA=$PORT
    fi
    if ! $CC $CFLAGS $CORE $EXTRA "tests/$t.c" -o "$OUT/$t"; then
        echo "BUILD FAILED: $t"
        failed=$((failed + 1))
        continue
    fi
    "$OUT/$t" || failed=$((failed + 1))
done

if [ "$failed" -eq 0 ]; then
    echo "All test suites passed"
    exit 0
fi
echo "$failed test suite(s) failed"
exit 1
