#requires -Version 7.4
<#
.SYNOPSIS
  Analyze the newest live capture, or the report given with -Path. Other arguments go to Analyze-Profile.py.
.EXAMPLE
  .\tools\profiling\Show-ProfileStats.ps1 --only-allocating --sort allocs
.EXAMPLE
  .\tools\profiling\Show-ProfileStats.ps1 -Path after.stats.json --compare before.stats.json --html build/profiles/diff.html
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [string] $Path = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Starfield\SFSE\SuitProtocol\profiles'),
    [Parameter(ValueFromRemainingArguments)][string[]] $Options
)
python "$PSScriptRoot/Analyze-Profile.py" $Path @Options
exit $LASTEXITCODE
