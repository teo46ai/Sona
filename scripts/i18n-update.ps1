# Updates the translation catalogs from the code (lupdate) and checks them. Does not build the application.
#   .\scripts\i18n-update.ps1                        # configured build directory: C:\telsiz-build
#   .\scripts\i18n-update.ps1 -BuildDir C:\other     # another build directory
# Then translate the "unfinished" entries in client\i18n\*.ts with Qt Linguist and rebuild the application.
param([string]$BuildDir = "C:\telsiz-build")

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not (Test-Path (Join-Path $BuildDir "CMakeCache.txt"))) {
    throw "$BuildDir is not configured. Build the client once first (docs/BUILD_AND_TEST.md)."
}
cmake --build $BuildDir --target update_translations
if ($LASTEXITCODE -ne 0) { throw "lupdate failed ($LASTEXITCODE)" }
$env:PYTHONIOENCODING = "utf-8"
python (Join-Path $root "tools\check_translations.py")
exit $LASTEXITCODE
