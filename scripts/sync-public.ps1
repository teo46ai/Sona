<#
  Sona - syncs HEAD of the private repository into the clean public repository (local). Does not commit or push.
  Details: docs\DEVELOPMENT_AND_RELEASE_WORKFLOW.md

    .\scripts\sync-public.ps1              # preview (dry run)
    .\scripts\sync-public.ps1 -Diff        # preview + text differences
    .\scripts\sync-public.ps1 -Apply       # apply
#>
param(
    [string]$Dest = "C:\Sona-Public-Clean",
    [switch]$Apply,
    [switch]$Diff
)
$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$a = @("$(Split-Path -Parent $PSScriptRoot)\tools\public_sync.py", "--dest", $Dest)
if ($Apply) { $a += "--apply" }
if ($Diff) { $a += "--diff" }
python @a
exit $LASTEXITCODE
