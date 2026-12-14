<#
  Sona - activity upload script
  Checks an activity folder on your computer, packs it and installs it on the server (asks for one password).

    Set-ExecutionPolicy -Scope Process Bypass
    .\scripts\etkinlik-yukle.ps1 C:\Etkinlikler\kelime-oyunu

  Options (the Turkish names still work):
    -Server root@YOUR_SERVER_ADDRESS   (REQUIRED)  ssh user@address; or the SONA_SSH_HOST environment variable
    -Port 22                                      ssh portu
    -Id word-game                                 id on the server (default: folder name)
    -Remove                                       remove the activity from the server (no folder needed, -Id is enough)
    -CheckOnly                                    only check, do not upload

  Needed: the ssh and tar commands that ship with Windows 10/11.
#>
param(
    [Parameter(Position = 0)][Alias("Folder")][string]$Klasor,
    [Alias("Server")][string]$Sunucu = $env:SONA_SSH_HOST,
    [int]$Port = 22,
    [Alias("Id")][string]$Kimlik,
    [Alias("Remove")][switch]$Sil,
    [Alias("CheckOnly")][switch]$SadeceDenetle
)

$ErrorActionPreference = "Stop"
function Step($m) { Write-Host "`n==> $m" -ForegroundColor Cyan }
function Fail($m) { Write-Host "ERROR: $m" -ForegroundColor Red; exit 1 }
function Warn($m) { Write-Host "  WARNING: $m" -ForegroundColor Yellow }

if ([string]::IsNullOrWhiteSpace($Sunucu)) { Fail "No server given. Pass -Server user@address or set the SONA_SSH_HOST environment variable (there is no default address)." }

if (-not (Get-Command ssh -ErrorAction SilentlyContinue)) {
    Fail "ssh not found. Add 'OpenSSH Client' under Settings > Apps > Optional features."
}

# ------------------------------------------------------------------ removal
if ($Sil) {
    if (-not $Kimlik -and $Klasor) { $Kimlik = (Split-Path $Klasor -Leaf).ToLower() }
    if ($Kimlik -notmatch '^[a-z0-9_-]{1,32}$') { Fail "Pass a valid -Id" }
    Step "Removing '$Kimlik' from the server ($Sunucu)"
    ssh -p $Port $Sunucu "sona-admin etkinlik-sil $Kimlik"
    exit $LASTEXITCODE
}

# ------------------------------------------------------------------ check
if (-not $Klasor) { Fail "Pass the activity folder:  .\scripts\etkinlik-yukle.ps1 C:\path\activity-name" }
$Dir = (Resolve-Path $Klasor -ErrorAction SilentlyContinue)
if (-not $Dir -or -not (Test-Path $Dir -PathType Container)) { Fail "Folder not found: $Klasor" }
$Dir = $Dir.Path.TrimEnd('\')
if (-not $Kimlik) { $Kimlik = (Split-Path $Dir -Leaf) }
if ($Kimlik -cnotmatch '^[a-z0-9_-]{1,32}$') {
    Fail "Invalid id '$Kimlik'. The folder name may contain only lower case letters, digits, - and _ (at most 32), or pass -Id."
}

Step "Checking: $Dir"
$conf = Join-Path $Dir "activity.conf"
if (-not (Test-Path $conf)) { Fail "activity.conf missing" }
$confText = Get-Content $conf -Raw -Encoding UTF8
$entry = "main.qml"
if ($confText -match '(?m)^\s*entry\s*=\s*([^#\s]+)') { $entry = $Matches[1] }
if (-not (Test-Path (Join-Path $Dir $entry))) { Fail "Entry file missing: $entry" }
if ($confText -notmatch '(?m)^\s*name\s*=') { Warn "no 'name =' in activity.conf (the list shows the folder name)" }

$files = Get-ChildItem $Dir -Recurse -File | Where-Object { $_.FullName.Substring($Dir.Length) -notmatch '\\\.' }
$total = ($files | Measure-Object Length -Sum).Sum
if ($files.Count -gt 256) { Fail "At most 256 files are allowed ($($files.Count))" }
$big = $files | Where-Object { $_.Length -gt 8MB } | Select-Object -First 1
if ($big) { Fail "File larger than 8 MB: $($big.Name)" }
if ($total -gt 32MB) { Fail "Package larger than 32 MB ($([math]::Round($total / 1MB, 1)) MB)" }

# Common QML mistakes (often seen in AI written code too)
$reserved = 'x|y|z|width|height|left|right|top|bottom|horizontalCenter|verticalCenter|baseline|data|children|resources|parent|state|states|transitions|visible|enabled|opacity|scale|rotation|clip|focus|anchors|palette|transform|smooth|antialiasing|layer|implicitWidth|implicitHeight|objectName'
$problems = 0
foreach ($f in ($files | Where-Object { $_.Extension -in ".qml", ".js" })) {
    $rel = $f.FullName.Substring($Dir.Length + 1)
    $n = 0
    foreach ($line in (Get-Content $f.FullName -Encoding UTF8)) {
        $n++
        if ($line -match "^\s*(readonly\s+)?property\s+[\w<>.]+\s+($reserved)\s*(:|;|$)") {
            Warn "${rel}:$n  property '$($Matches[2])' clashes with Item's own property (rename it)"; $problems++
        }
        if ($line -match '\bfunction\s+\w+\s*\([^)]*\bfinal\b' -or $line -match '\b(let|const|var)\s+final\b') {
            Warn "${rel}:$n  'final' is a reserved word"; $problems++
        }
        if ($line -match 'XMLHttpRequest|Qt\.openUrlExternally') {
            Warn "${rel}:$n  network/external link use: activities should talk only through the activity API"; $problems++
        }
    }
}
Write-Host ("  {0} files, {1:N0} KB, entry: {2}" -f $files.Count, ($total / 1KB), $entry)
if ($problems -gt 0) { Write-Host "  $problems warning(s) (uploading is still possible)" -ForegroundColor Yellow }
if ($SadeceDenetle) { Write-Host "`nCheck finished." -ForegroundColor Green; exit 0 }

# ------------------------------------------------------------------ pack + upload
Step "Packing"
$tgz = Join-Path $env:TEMP "sona-etkinlik-$Kimlik.tar.gz"
Remove-Item $tgz -ErrorAction SilentlyContinue
# Windows' own tar (Git's GNU tar takes "C:" for a remote server)
$tar = Join-Path $env:SystemRoot "System32\tar.exe"
if (-not (Test-Path $tar)) { $tar = "tar" }
& $tar -czf "$tgz" -C "$(Split-Path $Dir -Parent)" "$(Split-Path $Dir -Leaf)"
if ($LASTEXITCODE -ne 0) { Fail "tar failed" }

Step "Uploading to the server: $Sunucu  (ssh may ask for a password)"
# cmd redirection feeds the binary data to ssh's input unaltered: one connection, one password
cmd /c "ssh -p $Port $Sunucu ""sona-admin etkinlik-kur - $Kimlik"" < ""$tgz"""
$rc = $LASTEXITCODE
Remove-Item $tgz -ErrorAction SilentlyContinue
if ($rc -ne 0) { Fail "Installation on the server failed (see the message above)" }
Write-Host "`nDone. '$Kimlik' appears in Sona under the gamepad button > list; everyone can join without updating the app." -ForegroundColor Green
