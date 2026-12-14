<#
  Sona - collects the source-side release assets and a readiness report (local). Signs nothing, uploads nothing.
  Called by prepare-release.ps1 after signing; can also be run on its own for a local, non-distributable package.

    .\scripts\release-assets.ps1 -PackageDir C:\sona-release-2.14.0\dist\Sona -OutDir C:\sona-yayin\2.14.0 `
        -QtSources <folder> -ExtraSources <folder> -Miniaudio <build>\_deps\miniaudio-src
#>
param(
    [Parameter(Mandatory)][string]$PackageDir,
    [Parameter(Mandatory)][string]$OutDir,
    [Parameter(Mandatory)][string]$QtSources,      # qt*-everywhere-src-*.tar.xz
    [Parameter(Mandatory)][string]$ExtraSources,   # rnnoise and miniz archives
    [Parameter(Mandatory)][string]$Miniaudio,      # <build>\_deps\miniaudio-src
    [string]$NotesTr = "",
    [string]$NotesEn = ""
)
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$Src = Split-Path -Parent $PSScriptRoot
function Fail($msg) { Write-Host "ERROR: $msg" -ForegroundColor Red; exit 1 }
function Run($what) { if ($LASTEXITCODE -ne 0) { Fail "$what failed" } }
foreach ($d in $PackageDir, $QtSources, $ExtraSources, $Miniaudio) { if (-not (Test-Path $d)) { Fail "Not found: $d" } }

$cmake = Get-Content "$Src\CMakeLists.txt" -Raw -Encoding UTF8
$Version = [regex]::Match($cmake, 'set\(SONA_VERSION "([^"]+)"').Groups[1].Value
$Sequence = [regex]::Match($cmake, 'set\(SONA_RELEASE_SEQUENCE "(\d+)"').Groups[1].Value
if (-not $Version -or -not $Sequence) { Fail "Version or sequence not found in CMakeLists.txt" }
$exeVersion = (Get-Item "$PackageDir\Sona.exe").VersionInfo.ProductVersion
if ($exeVersion -ne $Version) { Fail "Sona.exe is $exeVersion but the source tree is ${Version}: the sources do not match the binary" }
$list = Get-Content "$PackageDir\sona-files.json" -Raw | ConvertFrom-Json
if ($list.version -ne $Version -or "$($list.sequence)" -ne $Sequence) { Fail "sona-files.json does not match version/sequence" }

New-Item -ItemType Directory -Force -Path $OutDir, "$OutDir\sbom" | Out-Null
$Server = "$OutDir\sona-server-src-$Version.tar.gz"
git -C $Src archive --format=tar.gz --prefix=sona-src/ -o $Server HEAD CMakeLists.txt LICENSE common server third_party cmake `
    licenses/AGPL-3.0-or-later.txt licenses/DCO-1.1.txt licenses/MIT.txt licenses/CC-BY-4.0.txt
Run "server source archive"

python "$Src\tools\make_source_bundle.py" --package $PackageDir --qt-src $QtSources --extra $ExtraSources `
    --miniaudio $Miniaudio --write --out "$OutDir\sources"
Run "corresponding source bundle"

python "$Src\tools\sbom_manual.py" "$OutDir\sbom" $PackageDir
Run "SBOM generation"
python "$Src\tools\check_sbom.py" (Get-ChildItem "$OutDir\sbom\*.spdx.json").FullName --package-root $PackageDir
Run "SBOM check"

if ($NotesTr) { Copy-Item $NotesTr "$OutDir\release-notes.tr.txt" -Force }
if ($NotesEn) { Copy-Item $NotesEn "$OutDir\release-notes.en.txt" -Force }

$commit = git -C $Src rev-parse HEAD
$dirty = @(git -C $Src status --porcelain)
$tag = git -C $Src tag --points-at HEAD
$report = @("Sona release readiness (local report; nothing was published)",
    "version: $Version   sequence: $Sequence", "source commit: $commit",
    "working tree clean: $($dirty.Count -eq 0)", "tag on this commit: $(if ($tag) { $tag -join ', ' } else { 'none' })",
    "signed manifest present: $(Test-Path "$OutDir\sona-update-windows-x64.json.sig")",
    "package marked NOT-FOR-PUBLIC-DISTRIBUTION: $(Test-Path "$PackageDir\NOT-FOR-PUBLIC-DISTRIBUTION.txt")", "")
foreach ($target in "source", "binary", "update") {
    $out = @(python "$Src\tools\release_gate.py" --target $target)
    $report += "gate ${target}: $(if ($LASTEXITCODE -eq 0) { 'open for release' } else { 'BLOCKED' })"
    $report += $out
}
Set-Content "$OutDir\RELEASE-READINESS.txt" $report -Encoding UTF8

$root = (Resolve-Path $OutDir).Path
Get-ChildItem $root -Recurse -File | Where-Object { $_.Name -notin "SHA256SUMS.txt", "RELEASE-READINESS.txt" -and $_.FullName -notlike "$root\symbols\*" } |
    Sort-Object FullName | ForEach-Object {
        "{0} *{1}" -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant(), $_.Name
    } | Set-Content "$root\SHA256SUMS.txt" -Encoding ascii
$report
Write-Host "Assets written: $OutDir" -ForegroundColor Green
