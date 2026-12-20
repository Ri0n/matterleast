param(
    [Parameter(Mandatory = $true)][string]$Packages,
    [Parameter(Mandatory = $true)][string]$DecoderProbe
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# Do not accidentally use installed Qt or MinGW DLLs from the runner.
$env:Path = "$env:SystemRoot\System32;$env:SystemRoot"
Remove-Item Env:QT_PLUGIN_PATH,Env:QT_QPA_PLATFORM_PLUGIN_PATH,Env:QML_IMPORT_PATH -ErrorAction SilentlyContinue
$packagesDir = (Resolve-Path $Packages).Path
$decoderProbePath = (Resolve-Path $DecoderProbe).Path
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

function Test-FFmpeg([string]$installRoot) {
    $runtime = Join-Path $installRoot 'versions/v9.9/MatterLeast'
    $probe = Join-Path $runtime 'bin/ffmpeg_smoke.exe'
    $backend = Join-Path $runtime 'plugins/multimedia/ffmpegmediaplugin.dll'
    $fallback = Join-Path $runtime 'plugins/multimedia/windowsmediaplugin.dll'
    $hidden = "$fallback.disabled"
    if (-not (Test-Path $backend)) { throw 'Packaged FFmpeg backend is missing' }
    Copy-Item $decoderProbePath $probe
    try {
        # Use the packaged runtime only; the probe must not fall back to Media Foundation.
        if (Test-Path $fallback) { Move-Item $fallback $hidden }
        $result = Start-Process -FilePath $probe -WorkingDirectory (Split-Path $probe) -NoNewWindow -PassThru
        if (-not $result.WaitForExit(30000)) {
            $result.Kill()
            $result.WaitForExit()
            throw 'Packaged FFmpeg decoder timed out'
        }
        if ($result.ExitCode -ne 0) { throw "Packaged FFmpeg decoder failed: $($result.ExitCode)" }
        Write-Host "FFmpeg decoding verified from $installRoot"
    } finally {
        if (Test-Path $hidden) { Move-Item $hidden $fallback }
        Remove-Item $probe -ErrorAction SilentlyContinue
    }
}

Expand-Archive -Path (Join-Path $packagesDir 'matterleast-9.9-windows-x64-portable.zip') -DestinationPath $root
Test-Startup (Join-Path $root 'MatterLeast')
Test-FFmpeg (Join-Path $root 'MatterLeast')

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
Test-FFmpeg $installed
