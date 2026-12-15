<#
  build_qnx.ps1 - cross-compile IRQ-Fence for QNX OS 8.0 AArch64 on Windows (gate Q1).

  Prerequisite: QNX SDP 8.0.5 installed and its environment loaded in this
  PowerShell session, e.g. run qnxsdp-env.bat in cmd first, or set QNX_HOST,
  QNX_TARGET and PATH by hand. This script never installs anything.

  Usage:  powershell -ExecutionPolicy Bypass -File adapters\rpi4_pl011\build\build_qnx.ps1 [-Test]
  Output: out\aarch64le\{devc-irqf, irqf-guard, irqf-test-core}
          evidence\qnx_build\build_<timestamp>.txt (raw compiler output)
#>
param([switch]$Test)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
Set-Location $root

$qcc = Get-Command qcc -ErrorAction SilentlyContinue
if (-not $qcc -or -not $env:QNX_HOST -or -not $env:QNX_TARGET) {
    Write-Host "BLOCKED: QNX SDP environment not found (qcc / QNX_HOST / QNX_TARGET)."
    Write-Host "Install QNX SDP 8.0.5 with your myQNX licence, load qnxsdp-env, then re-run."
    exit 3
}

$out = Join-Path $root 'out\aarch64le'
$ev  = Join-Path $root 'evidence\qnx_build'
New-Item -ItemType Directory -Force $out, $ev | Out-Null
$log = Join-Path $ev ("build_{0}.txt" -f (Get-Date -Format 'yyyyMMdd_HHmmss'))

$cflags = @('-Vgcc_ntoaarch64le', '-std=c11', '-D_QNX_SOURCE', '-O2', '-g', '-Wall', '-Wextra', '-Werror')
if ($Test) { $cflags += '-DIRQF_TEST' }
$core = @('core/irqf_bucket.c', 'core/irqf_fsm.c', 'telemetry/irqf_record.c',
          'telemetry/irqf_tele.c', 'telemetry/irqf_mirror.c', 'adapters/rpi4_pl011/pl011.c')

$targets = @(
    @{ name = 'devc-irqf';      src = $core + @('adapters/rpi4_pl011/irqf_drv.c') },
    @{ name = 'irqf-guard';     src = @('guard/irqf_guard.c', 'telemetry/irqf_record.c') },
    @{ name = 'irqf-test-core'; src = $core + @('ledger/irqf_ledger.c', 'tests/test_core.c') }
)

"# IRQ-Fence QNX build  $(Get-Date -Format o)" | Out-File -Encoding utf8 $log
"# qcc: $($qcc.Source)  QNX_HOST=$env:QNX_HOST  QNX_TARGET=$env:QNX_TARGET" | Out-File -Append -Encoding utf8 $log
& qcc -V 2>&1 | Out-File -Append -Encoding utf8 $log

$fail = 0
foreach ($t in $targets) {
    $qargs = $cflags + @('-o', (Join-Path $out $t.name)) + $t.src
    "`n> qcc $($qargs -join ' ')" | Out-File -Append -Encoding utf8 $log
    & qcc @qargs 2>&1 | Out-File -Append -Encoding utf8 $log
    $rc = $LASTEXITCODE
    "exit=$rc" | Out-File -Append -Encoding utf8 $log
    Write-Host ("{0,-16} exit={1}" -f $t.name, $rc)
    if ($rc -ne 0) { $fail++ }
}
Write-Host "raw log: $log"
exit $fail
