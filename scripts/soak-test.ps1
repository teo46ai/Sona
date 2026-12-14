<#
  Sona soak test — Windows wrapper (it. 17.3). The real runner works inside WSL (scripts/soak-test-linux.sh).
  Local (127.0.0.1) isolated test server only; does not connect to a production server, does not touch a running Sona.

  Examples:
    .\scripts\soak-test.ps1 -Mode smoke              # 2 dk
    .\scripts\soak-test.ps1 -Mode quick              # 10 dk
    .\scripts\soak-test.ps1 -Mode extended           # 1 sa
    .\scripts\soak-test.ps1 -Mode soak               # 24 sa
    .\scripts\soak-test.ps1 -Mode long               # 72 sa
    .\scripts\soak-test.ps1 -Mode quick -Extra '--users 80 --net moderate --storage file'
    .\scripts\soak-test.ps1 -Resume latest           # continue an interrupted run with a new segment
    .\scripts\soak-test.ps1 -Stop latest             # safe stop
    .\scripts\soak-test.ps1 -Report latest           # produce a report (also while running)
    .\scripts\soak-test.ps1 -List                    # runs and their states

  CLIENT profile (Windows Sona.exe; it. 17 completion): add -Client. The server is a local test server in WSL, the client on Windows
  is offscreen + fake audio device + isolated profile (does not touch a running Sona). Run directory: %LOCALAPPDATA%\sona-soak\client-runs
    .\scripts\soak-test.ps1 -Client -Mode smoke    # 2 min (quick/extended/soak/long also valid)
    .\scripts\soak-test.ps1 -Client -Stop latest   # -Report latest / -List likewise
    .\scripts\soak-test.ps1 -Client -Mode quick -Exe C:\yol\Sona.exe

  In long modes (soak/long) the computer must not sleep; this script does NOT CHANGE power settings.
  The run directory is inside WSL: ~/.cache/sona-soak/runs/<id>/ (from Windows: \\wsl$\<distro>\home\<user>\.cache\sona-soak\runs).
#>
param(
    [ValidateSet('smoke', 'quick', 'extended', 'soak', 'long')][string]$Mode = '',
    [string]$Resume = '',
    [string]$Stop = '',
    [string]$Report = '',
    [switch]$List,
    [switch]$Client,
    [string]$Exe = '',
    [string]$Extra = '',
    [string]$Distro = ''
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$drive = $repo.Substring(0, 1).ToLower()
$wslRepo = '/mnt/' + $drive + ($repo.Substring(2) -replace '\\', '/')
$script = "$wslRepo/scripts/soak-test-linux.sh"

if ($Client) {   # Windows client profile: Python runs on Windows (needs psutil), starts the server in WSL itself
    $py = Join-Path $repo 'tools\soak\client_soak.py'
    $exeArg = @(); if ($Exe) { $exeArg = @('--exe', $Exe) }
    if ($Stop) { & python $py stop $Stop }
    elseif ($Report) { & python $py report $Report }
    elseif ($List) { & python $py list }
    elseif ($Mode) { & python $py run --mode $Mode @exeArg }
    else { Get-Help $MyInvocation.MyCommand.Path -Detailed; exit 2 }
    exit $LASTEXITCODE
}
$wsl = @()
if ($Distro) { $wsl += @('-d', $Distro) }

if ($Stop) { $cmd = "stop '$Stop'" }
elseif ($Report) { $cmd = "report '$Report'" }
elseif ($List) { $cmd = 'list' }
elseif ($Resume) { $cmd = "run --resume '$Resume' $Extra" }
elseif ($Mode) { $cmd = "run --mode $Mode $Extra" }
else { Get-Help $MyInvocation.MyCommand.Path -Detailed; exit 2 }

# Building may be slow if the source is on OneDrive/a Windows disk; WSL builds into its own cache (~/.cache/sona-soak).
& wsl.exe @wsl -- bash -lc "SONA_SOAK_SRC='$wslRepo' bash '$script' $cmd"
exit $LASTEXITCODE
