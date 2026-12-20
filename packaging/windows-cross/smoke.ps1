param([Parameter(Mandatory = $true)][string]$Packages)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# Do not accidentally use installed Qt or MinGW DLLs from the runner.
$env:Path = "$env:SystemRoot\System32;$env:SystemRoot"
Remove-Item Env:QT_PLUGIN_PATH,Env:QT_QPA_PLATFORM_PLUGIN_PATH,Env:QML_IMPORT_PATH -ErrorAction SilentlyContinue
$packagesDir = (Resolve-Path $Packages).Path
$root = Join-Path $env:RUNNER_TEMP "matterleast-cross-$PID"
New-Item -ItemType Directory -Force -Path $root | Out-Null

function Test-Startup([string]$installRoot) {
    $staging = Join-Path $installRoot 'staging'
    New-Item -ItemType Directory -Force -Path $staging | Out-Null
    $marker = Join-Path $staging 'startup-cross.ok'
    $launcher = Join-Path $installRoot 'MatterLeastLauncher.exe'
    $process = Start-Process -FilePath $launcher -ArgumentList @(
        '--matterleast-update-probe-file', ('"' + $marker + '"')) -PassThru
    try {
        if (-not $process.WaitForExit(30000) -or $process.ExitCode -ne 0) {
            throw 'Versioned launcher failed'
        }
        if ((Get-Content (Join-Path $installRoot 'current.version') -Raw).Trim() -ne 'v9.9') {
            throw 'Launcher selected the wrong version'
        }
        for ($i = 0; $i -lt 110 -and -not (Test-Path $marker); $i++) {
            Start-Sleep -Seconds 1
        }
        if (-not (Test-Path $marker)) { throw 'Application did not pass its 60-second startup probe' }
        Write-Host "Healthy application startup from $installRoot"
    } finally {
        if (-not $process.HasExited) { $process.Kill() }
        Get-Process -Name matterleast -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -like "$installRoot\*" } |
            Stop-Process -Force
        Start-Sleep -Seconds 2
    }
}

Expand-Archive -Path (Join-Path $packagesDir 'matterleast-9.9-windows-x64-portable.zip') -DestinationPath $root
Test-Startup (Join-Path $root 'MatterLeast')

$installer = @(Get-ChildItem $packagesDir -File -Filter '*.exe')
if ($installer.Count -ne 1) { throw 'Expected exactly one NSIS installer' }
$installed = Join-Path $root 'installed'
# NSIS requires /D to be the final argument; it consumes the rest of the line.
$result = Start-Process -FilePath $installer[0].FullName -ArgumentList "/S /D=$installed" -PassThru
if (-not $result.WaitForExit(120000)) {
    $result.Kill()
    throw 'NSIS silent installation timed out'
}
if ($result.ExitCode -ne 0) { throw "NSIS installation failed: $($result.ExitCode)" }
Test-Startup $installed
