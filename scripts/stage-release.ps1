[CmdletBinding()]
param(
    [ValidateSet('Standard', 'Compatibility')]
    [string]$Mode = 'Standard'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$source = Join-Path $root 'build\winui'
if ($Mode -eq 'Compatibility') {
    $source = Join-Path $root 'build\winui-compat\bin'
}
$stage = Join-Path $root ('build\release-stage\' + $Mode.ToLowerInvariant())

# Never modify the build tree or user data. Recreate only this fixed staging
# directory. Refuse an incomplete build before replacing an existing stage.
if (!(Test-Path -LiteralPath (Join-Path $source 'RePaste.exe') -PathType Leaf)) {
    throw "RePaste.exe not found in $source. Build WinUI first."
}
$source = (Get-Item -LiteralPath $source).FullName.TrimEnd('\')
$developmentExtensions = @(
    '.pdb', '.lib', '.exp', '.obj', '.ilk', '.pch', '.tlog', '.log',
    '.ipdb', '.iobj', '.idb', '.res', '.lastbuildstate'
)
$inputFiles = @(Get-ChildItem -LiteralPath $source -Recurse -Force -File)
$excluded = @()
$included = @()
foreach ($file in $inputFiles) {
    $relative = $file.FullName.Substring($source.Length + 1)
    if ($file.Extension -in $developmentExtensions -or
        $relative -in @('RePastePreview.exe', 'RePastePreview.exe.manifest', 'RePastePreview.exe.config')) {
        $excluded += $file
    } else {
        $included += $file
    }
}

if (Test-Path -LiteralPath $stage) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Path $stage -Force | Out-Null

# Preserve the runtime tree, including DLLs, PRI/XBF resources, metadata,
# localization and third-party license files. Do not guess which SDK
# components can be pruned based on imports alone.
foreach ($file in $included) {
    $relative = $file.FullName.Substring($source.Length + 1)
    $destination = Join-Path $stage $relative
    $directory = Split-Path -Parent $destination
    if (!(Test-Path -LiteralPath $directory -PathType Container)) {
        New-Item -ItemType Directory -Path $directory -Force | Out-Null
    }
    Copy-Item -LiteralPath $file.FullName -Destination $destination -Force
}
if (!(Test-Path -LiteralPath (Join-Path $stage 'RePaste.exe') -PathType Leaf)) {
    throw 'Release staging did not produce RePaste.exe.'
}

$before = ($inputFiles | Measure-Object Length -Sum).Sum
$after = ($included | Measure-Object Length -Sum).Sum
Write-Host ("Build output: {0} files, {1:N2} MiB" -f $inputFiles.Count, ($before / 1MB))
Write-Host ("Staged:       {0} files, {1:N2} MiB" -f $included.Count, ($after / 1MB))
Write-Host ("Excluded:     {0} files, {1:N2} MiB" -f $excluded.Count, (($before - $after) / 1MB))
foreach ($file in $excluded) {
    Write-Host ("  Excluded: " + $file.FullName.Substring($source.Length + 1))
}
Write-Host "Release stage: $stage"
