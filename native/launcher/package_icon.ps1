# Build an opaque 256px JPEG for the homebrew menu from the CoffeePort vector.
param([Parameter(Mandatory = $true)][string]$Destination)
$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '..\..'
$python = Join-Path $root '.venv\Scripts\python.exe'
if (-not (Test-Path -LiteralPath $python)) {
    $python = (Get-Command python.exe -CommandType Application | Select-Object -First 1).Source
}
& $python -B (Join-Path $root 'tools\brand.py') --nro $Destination
if ($LASTEXITCODE -ne 0) { throw 'CoffeePort icon export failed.' }
