<#
  Sona - Windows build and portable package script
  Run it from "Developer PowerShell for VS" (2022 or 2026) or from a normal PowerShell:

    Set-ExecutionPolicy -Scope Process Bypass
    .\scripts\build-windows.ps1

  Output: <BuildDir>\dist\Sona\Sona.exe  (+ all DLLs)
         <BuildDir>\dist\Sona-Windows-x64.zip
  The folder can be copied to any Windows 10/11 x64 computer and runs without installation.
#>
param(
    [string]$QtDir     = "C:\Qt\6.8.3\msvc2022_64",
    [string]$VcpkgRoot = "C:\vcpkg",
    [string]$BuildDir  = "C:\telsiz-build",
    [string]$UpdateRepo = "",       # update source "owner/repo" (if not given cmake\repository.json; "" disables)
    [string]$UpdatePubKeys = "",    # trusted public key file (docs/RELEASE_SIGNING_GUIDE.md)
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$Src = Split-Path -Parent $PSScriptRoot
if (-not $PSBoundParameters.ContainsKey("UpdateRepo")) {
    $UpdateRepo = (Get-Content "$Src\cmake\repository.json" -Raw | ConvertFrom-Json).repository
}

function Step($msg) { Write-Host "`n==> $msg" -ForegroundColor Cyan }
function Fail($msg) { Write-Host "ERROR: $msg" -ForegroundColor Red; exit 1 }

# ------------------------------------------------------------ pre-checks
Step "Pre-checks"

# Visual Studio'yu bul (2022 = v17, 2026 = v18, sonrakiler de)
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { Fail "Visual Studio not found. Install it with the 'Desktop development with C++' workload." }
$VsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $VsPath) { Fail "Visual Studio C++ tools not found (install the 'Desktop development with C++' workload)." }
$VsMajor = [int]((& $vswhere -latest -products * -property installationVersion).Split('.')[0])

# enter the 64-bit compiler environment (Developer PowerShell may open 32-bit by default)
if ($env:VSCMD_ARG_TGT_ARCH -ne "x64") {
    Write-Host "  Loading the 64-bit (x64) compiler environment..."
    Import-Module "$VsPath\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
    Enter-VsDevShell -VsInstallPath $VsPath -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64" | Out-Null
}

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    Fail "cmake not found. Add the 'C++ CMake tools for Windows' component in Visual Studio Installer."
}
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    Fail "git not found. Install it from https://git-scm.com/download/win and reopen PowerShell."
}
if (-not (Test-Path "$QtDir\bin\windeployqt.exe")) {
    Fail "Qt not found: $QtDir`n  Pass the Qt installation folder with -QtDir (e.g. -QtDir C:\Qt\6.8.3\msvc2022_64)"
}
if (-not (Test-Path "$QtDir\lib\cmake\Qt6Multimedia")) {
    Fail "Qt Multimedia module missing. Add 'Qt Multimedia' to the Qt installation."
}

# Build system: Ninja (works with every VS version), else the generator of the installed VS version
if (Get-Command ninja -ErrorAction SilentlyContinue) {
    $Generator = "Ninja"
    $GenArgs = @("-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release")
} else {
    $VsGen = @{ 17 = "Visual Studio 17 2022"; 18 = "Visual Studio 18 2026" }[$VsMajor]
    if (-not $VsGen) { Fail "No CMake generator is known for this Visual Studio version ($VsMajor) and ninja was not found." }
    $Generator = $VsGen
    $GenArgs = @("-G", $VsGen, "-A", "x64")
}

Write-Host "  Source : $Src"
Write-Host "  VS     : $VsPath (v$VsMajor)"
Write-Host "  Build system: $Generator"
Write-Host "  Qt     : $QtDir"
Write-Host "  vcpkg  : $VcpkgRoot"
Write-Host "  Build : $BuildDir"

# ------------------------------------------------------------------ vcpkg
if (-not (Test-Path "$VcpkgRoot\vcpkg.exe")) {
    Step "Downloading vcpkg (first time)"
    git clone https://github.com/microsoft/vcpkg $VcpkgRoot
    if ($LASTEXITCODE -ne 0) { Fail "vcpkg could not be downloaded" }
    & "$VcpkgRoot\bootstrap-vcpkg.bat" -disableMetrics
    if ($LASTEXITCODE -ne 0) { Fail "vcpkg could not be installed" }
}

if ($Clean -and (Test-Path $BuildDir)) {
    Step "Removing the previous build"
    Remove-Item $BuildDir -Recurse -Force
}

# If the previous configuration used a different generator delete only the CMake cache
# (vcpkg_installed is kept: FFmpeg is not rebuilt)
$Cache = "$BuildDir\CMakeCache.txt"
if (Test-Path $Cache) {
    $m = Select-String -Path $Cache -Pattern '^CMAKE_GENERATOR:INTERNAL=(.*)$' | Select-Object -First 1
    $oldGen = if ($m) { $m.Matches[0].Groups[1].Value } else { "" }
    if ($oldGen -ne $Generator) {
        Write-Host "  Generator changed ($oldGen -> $Generator): clearing the CMake cache"
        Remove-Item $Cache -Force
        Remove-Item "$BuildDir\CMakeFiles" -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# ------------------------------------------------------------- configure
Step "CMake configuration (FFmpeg is built the first time: may take 15-40 min)"
cmake -S "$Src" -B "$BuildDir" @GenArgs `
    "-DCMAKE_TOOLCHAIN_FILE=$VcpkgRoot\scripts\buildsystems\vcpkg.cmake" `
    "-DVCPKG_TARGET_TRIPLET=x64-windows" `
    "-DCMAKE_PREFIX_PATH=$QtDir" `
    "-DTELSIZ_BUILD_SERVER=OFF" `
    "-DTELSIZ_FAULT_INJECTION=OFF" `
    "-DTELSIZ_UPDATE_TEST_KEYS=OFF" `
    "-DSONA_UPDATE_REPO=$UpdateRepo" `
    "-DSONA_UPDATE_PUBKEYS=$UpdatePubKeys"
if ($LASTEXITCODE -ne 0) { Fail "CMake configuration failed (see the errors above)" }

# ------------------------------------------------------------------ derle
Step "Building (Release)"
cmake --build "$BuildDir" --config Release --parallel
if ($LASTEXITCODE -ne 0) { Fail "Build failed (see the errors above)" }

$Exe = @("$BuildDir\client\Sona.exe", "$BuildDir\client\Release\Sona.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $Exe) { Fail "Sona.exe was not produced (not found under $BuildDir\client)" }

# --------------------------------------------------------------- paketle
Step "Preparing the portable package"
$DistRoot = "$BuildDir\dist"
$Dist = "$DistRoot\Sona"
# A Sona/Telsiz running from the package folder (e.g. in the system tray) locks the DLLs: close it first
$running = Get-Process -Name "Sona","Telsiz" -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and $_.Path.StartsWith($DistRoot, [System.StringComparison]::OrdinalIgnoreCase) }
if ($running) {
    Write-Host "  Closing the application running from the package folder (it may be left in the system tray)..." -ForegroundColor Yellow
    $running | Stop-Process -Force
    Start-Sleep -Milliseconds 800
}
if (Test-Path $DistRoot) {
    $removed = $false
    for ($i = 0; $i -lt 5 -and -not $removed; $i++) {
        try { Remove-Item $DistRoot -Recurse -Force -ErrorAction Stop; $removed = $true }
        catch { Start-Sleep -Seconds 1 }
    }
    if (-not $removed) {
        Fail "Could not delete ${DistRoot}: a file in it is in use. Exit Sona from the system tray (right click > Exit), close Explorer/archive windows holding this folder open and try again."
    }
}
New-Item -ItemType Directory -Force -Path $Dist | Out-Null
Copy-Item $Exe $Dist
$Updater = @("$BuildDir\updater\SonaUpdater.exe", "$BuildDir\updater\Release\SonaUpdater.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $Updater) { Fail "SonaUpdater.exe was not produced" }
Copy-Item $Updater $Dist
# Small Noto fallback font set (SIL OFL 1.1; license text in licenses\)
New-Item -ItemType Directory -Force -Path "$Dist\fonts" | Out-Null
Copy-Item "$Src\client\assets\fonts\*.ttf" "$Dist\fonts" -Force

# Qt DLLs, plugins and QML modules
& "$QtDir\bin\windeployqt.exe" --release --qmldir "$Src\client\qml" --no-translations `
    --no-opengl-sw --no-compiler-runtime --no-system-d3d-compiler "$Dist\Sona.exe"
if ($LASTEXITCODE -ne 0) { Fail "windeployqt failed" }

# The application uses only the "Basic" control style (main.cpp): DLLs and QML modules of other styles must not enter the package
foreach ($style in "Fusion", "Material", "Universal", "Imagine", "FluentWinUI3", "Windows") {
    Remove-Item "$Dist\Qt6QuickControls2$style*.dll" -Force -ErrorAction SilentlyContinue
    Remove-Item "$Dist\qml\QtQuick\Controls\$style" -Recurse -Force -ErrorAction SilentlyContinue
}

# QML debugger/profiler plugins are for development only (-qmljsdebugger); keep them out of the package
Remove-Item "$Dist\qmltooling" -Recurse -Force -ErrorAction SilentlyContinue

# Qt's FFmpeg media plugin and its FFmpeg DLLs are not needed (avoid clashes)
Remove-Item "$Dist\multimedia\ffmpegmediaplugin.dll" -ErrorAction SilentlyContinue
foreach ($p in "avcodec-*.dll", "avformat-*.dll", "avutil-*.dll", "swresample-*.dll", "swscale-*.dll") {
    Get-ChildItem $Dist -Filter $p | Remove-Item -Force
}

# vcpkg DLL'leri (FFmpeg + NVENC/AMF/QSV destekli, x264, Opus)
$VcpkgBin = "$BuildDir\vcpkg_installed\x64-windows\bin"
if (-not (Test-Path $VcpkgBin)) { Fail "vcpkg DLL folder not found: $VcpkgBin" }
Copy-Item "$VcpkgBin\*.dll" $Dist -Force
# pkgconf is the library of the vcpkg build tool; neither the application nor the DLLs import it
Remove-Item "$Dist\pkgconf-*.dll" -Force -ErrorAction SilentlyContinue

# Visual C++ runtime (beside the application: no separate install needed on the target computer)
$Redist = $env:VCToolsRedistDir
if (-not $Redist -or -not (Test-Path "$Redist\x64")) {
    $Redist = (Get-ChildItem "$VsPath\VC\Redist\MSVC" -Directory | Where-Object { $_.Name -match '^\d' } |
               Sort-Object Name -Descending | Select-Object -First 1).FullName
}
$Crt = Get-ChildItem "$Redist\x64" -Directory -Filter "Microsoft.VC*.CRT" | Select-Object -First 1
if ($Crt) {
    Copy-Item "$($Crt.FullName)\*.dll" $Dist -Force
} else {
    Write-Host "  WARNING: VC++ runtime DLLs not found; the target computer may need the VC++ Redistributable." -ForegroundColor Yellow
}

# License material: licenses\, THIRD_PARTY_NOTICES.md and SOURCE_CODE.md go into the package.
# If a required file is missing packaging stops (licenses\REQUIRED.txt).
Step "Checking license files"
$LicSrc = "$Src\licenses"
$Required = @(Get-Content "$LicSrc\REQUIRED.txt" -Encoding UTF8 | Where-Object { $_.Trim() -and -not $_.Trim().StartsWith('#') })
$Missing = @($Required | Where-Object { -not (Test-Path (Join-Path $LicSrc $_)) })
foreach ($f in "THIRD_PARTY_NOTICES.md", "SOURCE_CODE.md") { if (-not (Test-Path (Join-Path $Src $f))) { $Missing += $f } }
if ($Missing.Count -gt 0) { Fail ("Missing license files: " + ($Missing -join ", ")) }
New-Item -ItemType Directory -Force -Path "$Dist\licenses" | Out-Null
Copy-Item "$LicSrc\*" "$Dist\licenses" -Recurse -Force
Remove-Item "$Dist\licenses\REQUIRED.txt" -Force
New-Item -ItemType Directory -Force -Path "$Dist\docs" | Out-Null
Copy-Item "$Src\docs\ICON_SOURCES.md" "$Dist\docs" -Force
Copy-Item "$Src\THIRD_PARTY_NOTICES.md", "$Src\SOURCE_CODE.md" $Dist -Force
if (-not (Test-Path "$Src\LICENSE")) { Fail "No LICENSE file in the root" }
Copy-Item "$Src\LICENSE" "$Dist\LICENSE" -Force

# Release gate (tools\release_gate.py): the local test package is still produced, but with an open blocker or if it
# cannot be checked a marker file is placed. The official release (prepare-release.ps1) stops at the same gate.
$gate = $null
if (Get-Command python -ErrorAction SilentlyContinue) {
    [Console]::OutputEncoding = [Text.Encoding]::UTF8
    $gate = @(& python "$Src\tools\release_gate.py" --target binary)
    $gateCode = $LASTEXITCODE
} else { $gate = @("- Python not found: release blockers could not be checked"); $gateCode = 2 }
if ($gateCode -ne 0) {
    $note = @("THIS PACKAGE IS NOT READY FOR PUBLIC DISTRIBUTION. Open release blockers:", "") + $gate
    Set-Content "$Dist\NOT-FOR-PUBLIC-DISTRIBUTION.txt" $note -Encoding UTF8
    Write-Host "  WARNING: open release blocker; NOT-FOR-PUBLIC-DISTRIBUTION.txt was placed in the package." -ForegroundColor Yellow
}

# Install file list: the updater changes only the files (belonging to Sona) named here
Step "Generating sona-files.json"
function CacheValue($name) {
    (Select-String -Path "$BuildDir\CMakeCache.txt" -Pattern "^${name}:[^=]+=(.*)$" | Select-Object -First 1).Matches[0].Groups[1].Value
}
$DistFull = (Resolve-Path $Dist).Path
$FileList = @(Get-ChildItem $DistFull -Recurse -File | Where-Object { $_.Name -ne "sona-files.json" } | Sort-Object FullName | ForEach-Object {
    [ordered]@{ path = $_.FullName.Substring($DistFull.Length + 1).Replace('\', '/'); size = $_.Length
                sha256 = (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant() }
})
$Doc = [ordered]@{ schema = 1; product = "sona-desktop"; version = (CacheValue "SONA_VERSION")
                   sequence = [int64](CacheValue "SONA_RELEASE_SEQUENCE"); files = $FileList }
[IO.File]::WriteAllText("$DistFull\sona-files.json", (ConvertTo-Json $Doc -Depth 4), (New-Object Text.UTF8Encoding($false)))

# ZIP
$Zip = "$DistRoot\Sona-Windows-x64.zip"
Compress-Archive -Path $Dist -DestinationPath $Zip -Force

$size = "{0:N1} MB" -f ((Get-Item $Zip).Length / 1MB)
Write-Host "`n================================================================" -ForegroundColor Green
Write-Host " DONE" -ForegroundColor Green
Write-Host "   Folder : $Dist"
Write-Host "   ZIP    : $Zip  ($size)"
Write-Host "   Try it: & '$Dist\Sona.exe'"
Write-Host "================================================================" -ForegroundColor Green

# The gate result (open blocker) does not fail local packaging; the marker file and prepare-release stop it.
exit 0
