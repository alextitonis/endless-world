# Starts the game. Usage: powershell -File play.ps1 [-Offline] [-Budget 0.50] [-Auto 5]
param([switch]$Offline, [double]$Budget = 0.5, [int]$Auto = 0)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$env:Path = "$env:LOCALAPPDATA\Programs\Blood\bin;$env:USERPROFILE\scoop\apps\llvm\current\bin;$env:Path"
$session = Join-Path $PSScriptRoot ('out\play-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $session | Out-Null

$key = $env:OPENROUTER_API_KEY
if (-not $Offline -and -not $key) {
    $typed = Read-Host 'OpenRouter key (hidden; press Enter to play without AI)' -AsSecureString
    $key = [Net.NetworkCredential]::new('', $typed).Password
    if (-not $key) { $Offline = $true }
}
$env:OPENROUTER_API_KEY = $null  # the game itself never gets the key

Write-Host 'Building the game (the first time takes a minute)...'
& blood build game.main -o "$session\game.exe" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'The game did not build. Run: blood check' }

$python = (Get-Command python).Source
$flags = @('-u', '-I', 'director.py', "`"$session`"", '--budget', $Budget.ToString([Globalization.CultureInfo]::InvariantCulture))
if ($Offline) { $flags += '--offline' } else { $env:OPENROUTER_API_KEY = $key }
$director = Start-Process $python -ArgumentList $flags -WindowStyle Hidden -PassThru -RedirectStandardOutput "$session\director.log" -RedirectStandardError "$session\director.err"
$env:OPENROUTER_API_KEY = $null
try {
    Write-Host 'Waking the world... the game opens in its own window.'
    if ($Auto) { & "$session\game.exe" $session $Auto } else { & "$session\game.exe" $session }
} finally {
    # The director may be mid-compile, so stop whatever it started too.
    if (-not $director.HasExited) { taskkill /T /F /PID $director.Id 2>&1 | Out-Null }
}
Write-Host "`nThe areas you were given:"
Get-Content "$session\director.log" | Where-Object { $_ -match 'area \d+: ' -and $_ -notmatch 'failed' }
Write-Host "Everything from this game is in $session"
