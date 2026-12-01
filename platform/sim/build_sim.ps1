# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Andrii Leonchyk
# Builds the PC network simulator: platform/sim/mesh_sim.exe
# Usage, from the repository root:
#   .\platform\sim\build_sim.ps1
#   .\platform\sim\mesh_sim.exe line 600
# Requires gcc on PATH (for example MSYS2 UCRT64).

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $root

$core = @("core/crc16.c", "core/packet.c", "core/dedup.c", "core/mesh.c", "core/airtime.c",
          "core/duty_cycle.c", "core/mesh_app.c", "core/aes128.c", "core/ccm.c", "core/replay.c",
          "core/secure.c", "core/neighbor.c")

& gcc -std=c11 -O2 -Wall -Wextra -Werror -Icore -Iplatform/sim @core platform/sim/sim.c platform/sim/main.c -o platform/sim/mesh_sim.exe
if ($LASTEXITCODE -ne 0) {
    Write-Host "BUILD FAILED" -ForegroundColor Red
    exit 1
}
Write-Host "Built platform/sim/mesh_sim.exe" -ForegroundColor Green
