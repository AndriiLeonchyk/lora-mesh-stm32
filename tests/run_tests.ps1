# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Andrii Leonchyk
# Builds and runs all host (PC) unit tests (mesh core and radio driver).
# Usage, from the repository root:  .\tests\run_tests.ps1
# Requires gcc on PATH (for example MSYS2 UCRT64).

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$core  = @("core/crc16.c", "core/packet.c", "core/dedup.c", "core/mesh.c", "core/link_stats.c", "core/airtime.c", "core/duty_cycle.c", "core/mesh_app.c", "core/aes.c", "core/ccm.c", "core/replay.c", "core/secure.c", "core/flash_log.c", "core/neighbor.c", "platform/sim/sim.c", "radio/sx1276.c")
$tests = @("test_packet", "test_crc16", "test_packet_edge", "test_mesh", "test_sx1276_regs", "test_sx1276", "test_link_stats", "test_mesh_app", "test_crypto", "test_secure", "test_flash_log", "test_stm32_store", "test_neighbor", "test_sim")
# STM32 storage code, tested with a RAM fake of the flash (see the test).
$port  = @("-Iplatform/stm32/port", "platform/stm32/port/boot_counter.c", "platform/stm32/port/replay_store.c")
$failed = 0

foreach ($t in $tests) {
    $exe = "tests/$t.exe"
    $extra = @()
    if ($t -eq "test_stm32_store") { $extra = $port }
    & gcc -std=c11 -Wall -Wextra -Werror -Icore -Iradio -Iplatform/sim @core @extra "tests/$t.c" -o $exe
    if ($LASTEXITCODE -ne 0) {
        Write-Host "BUILD FAILED: $t" -ForegroundColor Red
        $failed++
        continue
    }
    & ".\$exe"
    if ($LASTEXITCODE -ne 0) { $failed++ }
}

if ($failed -eq 0) {
    Write-Host "All test suites passed" -ForegroundColor Green
    exit 0
}
Write-Host "$failed test suite(s) failed" -ForegroundColor Red
exit 1
