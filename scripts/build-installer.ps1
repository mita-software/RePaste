[CmdletBinding()]
param(
    [ValidateSet('Standard', 'Compatibility')]
    [string]$Mode = 'Standard',
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$Version = '0.0.19',
    [string]$CompilerPath
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

# Inno Setup 6.3 or newer (6 or 7). Do not install software automatically.
if (!$CompilerPath) {
    $command = Get-Command ISCC.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) { $CompilerPath = $command.Source }
    if (!$CompilerPath) {
        foreach ($folder in @([Environment]::GetEnvironmentVariable('ProgramFiles(x86)'), $env:ProgramFiles, (Join-Path $env:LOCALAPPDATA 'Programs'))) {
            if (!$folder) { continue }
            foreach ($name in @('Inno Setup 6', 'Inno Setup 7')) {
                $candidate = Join-Path $folder "$name\ISCC.exe"
                if (Test-Path -LiteralPath $candidate -PathType Leaf) {
                    $CompilerPath = $candidate
                    break
                }
            }
            if ($CompilerPath) { break }
        }
    }
}
if (!$CompilerPath -or !(Test-Path -LiteralPath $CompilerPath -PathType Leaf)) {
    throw 'Inno Setup compiler (ISCC.exe) not found. Install Inno Setup 6.3+ or 7, or supply -CompilerPath.'
}
$CompilerPath = (Get-Item -LiteralPath $CompilerPath).FullName

& (Join-Path $PSScriptRoot 'stage-release.ps1') -Mode $Mode
$stage = Join-Path $root ('build\release-stage\' + $Mode.ToLowerInvariant())
$out = Join-Path $root ('build\installer\' + $Mode.ToLowerInvariant())
New-Item -ItemType Directory -Path $out -Force | Out-Null
$setup = Join-Path $out 'RePaste-Setup-x64.exe'
$checksums = Join-Path $out 'SHA256SUMS.txt'
foreach ($path in @($setup, $checksums)) {
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Force }
}
$script = Join-Path $root 'installer\RePaste.iss'
& $CompilerPath "/DAppVersion=$Version" "/DStageDir=$stage" "/DInstallerDir=$out" $script
if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed (exit code $LASTEXITCODE)." }
if (!(Test-Path -LiteralPath $setup -PathType Leaf)) { throw 'Installer compilation did not produce the expected file.' }
$hash = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  RePaste-Setup-x64.exe" | Set-Content -LiteralPath $checksums -Encoding ascii
Write-Host "Installer: $setup"
Write-Host ("Size: {0:N2} MiB" -f ((Get-Item -LiteralPath $setup).Length / 1MB))
Write-Host "SHA256: $hash"
