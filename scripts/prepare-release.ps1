<#
  Sona - prepares a signed update release (local). Uploads nothing, pushes nothing, generates no keys.
  Details: docs\RELEASE_GUIDE.md and docs\RELEASE_SIGNING_GUIDE.md

    .\scripts\prepare-release.ps1 -Version 2.14.0 -Sequence 2 `
        -PubKeys D:\anahtar\sona.pub -KeyFile D:\anahtar\sona.sonakey -KeyId sona-2026 `
        -NotesTr notlar.tr.txt -NotesEn notlar.en.txt -OutDir C:\sona-yayin\2.14.0
#>
param(
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][long]$Sequence,
    [ValidateSet("stable", "beta")][string]$Channel = "stable",
    [string]$Repo = "",             # verilmezse cmake\repository.json
    [Parameter(Mandatory)][string]$PubKeys,
    [Parameter(Mandatory)][string]$KeyFile,
    [Parameter(Mandatory)][string]$KeyId,
    [Parameter(Mandatory)][string]$OutDir,
    [string]$NotesTr = "",
    [string]$NotesEn = "",
    [string]$QtSources = "",       # with -ExtraSources: also collect source archives, SBOM and the readiness report
    [string]$ExtraSources = "",
    [string]$BuildDir = "C:\sona-release-build",
    [string]$QtDir = "C:\Qt\6.8.3\msvc2022_64",
    [string]$VcpkgRoot = "C:\vcpkg"
)
$ErrorActionPreference = "Stop"
$Src = Split-Path -Parent $PSScriptRoot
function Fail($msg) { Write-Host "ERROR: $msg" -ForegroundColor Red; exit 1 }
if (-not $Repo) { $Repo = (Get-Content "$Src\cmake\repository.json" -Raw | ConvertFrom-Json).repository }

# Release gate: BEFORE build and signing. With an open blocker it stops here; there is no bypass option.
[Console]::OutputEncoding = [Text.Encoding]::UTF8
python "$Src\tools\release_gate.py" --target update
if ($LASTEXITCODE -ne 0) { Fail "Open release blocker (licenses\blockers.json, docs\RELEASE_BLOCKERS.md); release not prepared" }

$cmake = Get-Content "$Src\CMakeLists.txt" -Raw -Encoding UTF8
if ($cmake -notmatch ('set\(SONA_VERSION "' + [regex]::Escape($Version) + '"')) { Fail "-Version must equal SONA_VERSION in CMakeLists.txt" }
if ($cmake -notmatch ('set\(SONA_RELEASE_SEQUENCE "' + $Sequence + '"')) { Fail "-Sequence must equal SONA_RELEASE_SEQUENCE in CMakeLists.txt" }
if ((Get-Content "$Src\vcpkg.json" -Raw | ConvertFrom-Json).'version-string' -ne $Version) { Fail "vcpkg.json version-string differs" }
if (git -C $Src status --porcelain) { Fail "The working tree is not clean: the binary must match a commit" }
if ((git -C $Src tag --points-at HEAD) -notcontains "v$Version") { Fail "HEAD is not tagged v$Version" }
foreach ($f in $PubKeys, $KeyFile) { if (-not (Test-Path $f)) { Fail "Not found: $f" } }
if ((Resolve-Path $KeyFile).Path.StartsWith((Resolve-Path $Src).Path + "\", [StringComparison]::OrdinalIgnoreCase)) {
    Fail "The private key must not be inside the repository"
}

& "$PSScriptRoot\build-windows.ps1" -QtDir $QtDir -VcpkgRoot $VcpkgRoot -BuildDir $BuildDir `
    -UpdateRepo $Repo -UpdatePubKeys (Resolve-Path $PubKeys).Path
if ($LASTEXITCODE -ne 0) { Fail "Build/packaging failed" }

$cache = Get-Content "$BuildDir\CMakeCache.txt"
# SONA_VERSION / SONA_RELEASE_SEQUENCE are CMake cache variables: an old build folder does not take the new value
foreach ($need in "TELSIZ_FAULT_INJECTION:BOOL=OFF", "TELSIZ_UPDATE_TEST_KEYS:BOOL=OFF",
                  "SONA_VERSION:STRING=$Version", "SONA_RELEASE_SEQUENCE:STRING=$Sequence") {
    if (-not ($cache -contains $need)) { Fail "Build setting differs from expected: $need (for version/sequence delete $BuildDir\CMakeCache.txt and run again)" }
}

if (Test-Path "$BuildDir\dist\Sona\NOT-FOR-PUBLIC-DISTRIBUTION.txt") { Fail "The package carries NOT-FOR-PUBLIC-DISTRIBUTION.txt; not signed" }

New-Item -ItemType Directory -Force -Path $OutDir, "$OutDir\symbols" | Out-Null
$Zip = "$OutDir\Sona-$Version-Windows-x64.zip"
Copy-Item "$BuildDir\dist\Sona-Windows-x64.zip" $Zip -Force
if (Test-Path "$BuildDir\client\Sona.pdb") { Copy-Item "$BuildDir\client\Sona.pdb" "$OutDir\symbols\Sona.pdb" -Force }

$notesTrText = if ($NotesTr) { Get-Content $NotesTr -Raw -Encoding UTF8 } else { "" }
$notesEnText = if ($NotesEn) { Get-Content $NotesEn -Raw -Encoding UTF8 } else { "" }
Write-Host "`n==> Signing the manifest (the key password is asked)" -ForegroundColor Cyan
python "$Src\tools\update_release.py" manifest --zip $Zip --key $KeyFile --key-id $KeyId --out-dir $OutDir `
    --channel $Channel "--notes-tr=$notesTrText" "--notes-en=$notesEnText"
if ($LASTEXITCODE -ne 0) { Fail "The manifest could not be signed" }

# Cross check with the product's verification code (embedded key, package digest, archive and file list)
$Manifest = "$OutDir\sona-update-windows-x64.json"
$p = Start-Process "$BuildDir\updater\SonaUpdater.exe" -ArgumentList "--verify", "`"$Manifest`"", "`"$Manifest.sig`"", "`"$Zip`"" -Wait -PassThru
if ($p.ExitCode -ne 0) { Fail "Release verification failed (does the signing key match the key embedded in the build?)" }

$Assets = @($Zip, $Manifest, "$Manifest.sig")
$Assets | ForEach-Object { "{0}  {1}" -f (Get-FileHash $_ -Algorithm SHA256).Hash.ToLowerInvariant(), (Split-Path $_ -Leaf) } |
    Set-Content "$OutDir\SHA256SUMS.txt" -Encoding ascii

Write-Host "`nReady: $OutDir" -ForegroundColor Green
if (Test-Path "$BuildDir\dist\Sona\NOT-FOR-PUBLIC-DISTRIBUTION.txt") { Fail "The package carries NOT-FOR-PUBLIC-DISTRIBUTION.txt" }
if ($QtSources -and $ExtraSources) {
    & "$PSScriptRoot\release-assets.ps1" -PackageDir "$BuildDir\dist\Sona" -OutDir $OutDir -QtSources $QtSources `
        -ExtraSources $ExtraSources -Miniaudio "$BuildDir\_deps\miniaudio-src" -NotesTr $NotesTr -NotesEn $NotesEn
    if ($LASTEXITCODE -ne 0) { Fail "Source assets could not be collected" }
    # everything listed in SHA256SUMS.txt is uploaded
    $listed = Get-Content "$OutDir\SHA256SUMS.txt" | ForEach-Object { ($_ -split ' \*', 2)[1] }
    $Assets = @(Get-ChildItem $OutDir -Recurse -File | Where-Object { $listed -contains $_.Name -and $_.FullName -notlike "*\symbols\*" } | ForEach-Object FullName)
} else {
    Write-Host "Source archives and SBOM were NOT collected (-QtSources / -ExtraSources not given)." -ForegroundColor Yellow
}
$pre = if ($Channel -eq "beta") { " --prerelease" } else { "" }
Write-Host "`nTo publish (run by hand). Release immutability is on: upload ALL files (source archives included)"
Write-Host "to the draft and verify; they cannot be changed after publishing. Tag v$Version must be pushed beforehand."
Write-Host "  gh release create v$Version --repo $Repo --draft --verify-tag$pre --title `"Sona $Version`" --notes-file <notes> `"$($Assets -join '" "')`" `"$OutDir\SHA256SUMS.txt`""
Write-Host "  gh release edit v$Version --repo $Repo --draft=false"
