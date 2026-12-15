<#
  deploy.ps1 - copy IRQ-Fence binaries to the Pi. Prints the plan; executes
  only with -Approved (the user must approve every deployment, directive §2).

  Nothing here restarts services, touches /proc/boot, the boot image, the
  console or io-sock. Files go only under /data/IRQ-Fence.

  powershell -File adapters\rpi4_pl011\build\deploy.ps1              # dry run: show commands
  powershell -File adapters\rpi4_pl011\build\deploy.ps1 -Approved    # really copy
#>
param([switch]$Approved, [string]$Target = "qnxuser@$(if ($env:IRQF_PI_HOST) { $env:IRQF_PI_HOST } else { '<PI_ADDRESS>' })")
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$bin  = Join-Path $root 'out\aarch64le'
$files = 'devc-irqf', 'irqf-guard', 'irqf-test-core' | ForEach-Object { Join-Path $bin $_ }
$ssh = @('-m', 'hmac-sha2-512')

$missing = $files | Where-Object { -not (Test-Path $_) }
if ($missing) {
    Write-Host "BLOCKED: not built yet (run adapters\rpi4_pl011\build\build_qnx.ps1):"; $missing | ForEach-Object { "  $_" }
    exit 3
}

$plan = @(
    "ssh $($ssh -join ' ') $Target `"mkdir -p /data/IRQ-Fence/bin /data/IRQ-Fence/var /data/IRQ-Fence/logs`"",
    "scp -o MACs=hmac-sha2-512 $($files -join ' ') ${Target}:/data/IRQ-Fence/bin/",
    "ssh $($ssh -join ' ') $Target `"chmod 755 /data/IRQ-Fence/bin/*; ls -l /data/IRQ-Fence/bin`""
)
Write-Host "Deployment plan (target $Target):"
$plan | ForEach-Object { "  $_" }
if (-not $Approved) { Write-Host "`nDry run only. Re-run with -Approved after review."; exit 0 }

$ev = Join-Path $root 'evidence\deploy'
New-Item -ItemType Directory -Force $ev | Out-Null
$log = Join-Path $ev ("deploy_{0}.txt" -f (Get-Date -Format 'yyyyMMdd_HHmmss'))
& ssh @ssh $Target 'mkdir -p /data/IRQ-Fence/bin /data/IRQ-Fence/var /data/IRQ-Fence/logs' 2>&1 | Tee-Object -FilePath $log -Append
& scp -o MACs=hmac-sha2-512 @files "${Target}:/data/IRQ-Fence/bin/" 2>&1 | Tee-Object -FilePath $log -Append
& ssh @ssh $Target 'chmod 755 /data/IRQ-Fence/bin/*; ls -l /data/IRQ-Fence/bin' 2>&1 | Tee-Object -FilePath $log -Append
Write-Host "raw log: $log"
