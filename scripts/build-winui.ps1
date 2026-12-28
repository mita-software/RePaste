[CmdletBinding()]
param(
    [ValidateSet('Standard', 'Compatibility')]
    [string]$Mode = 'Standard',
    [ValidatePattern('^10\.0\.\d+\.\d+$')]
    [string]$SdkVersion,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$project = Join-Path $root 'winui\RePastePreview.vcxproj'
$programFilesX86 = [Environment]::GetEnvironmentVariable('ProgramFiles(x86)')
if (!$programFilesX86) { throw 'A Windows x64 development environment is required.' }
$vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'vswhere.exe not found.' }

# Keep the official VS 2022 path as the default. The desktop-only workaround
# is intentionally opt-in and limited to the toolset tested by the owner.
if ($Mode -eq 'Compatibility') {
    # Build Tools installations need not advertise the same component IDs
    # as the full IDE. Check the actual desktop v145 toolset and MSBuild.
    $instances = @(& $vswhere -all -prerelease -products '*' -property installationPath)
    if ($LASTEXITCODE -ne 0) { throw 'vswhere failed to enumerate Visual Studio installations.' }
    $install = $instances | Where-Object {
        $_ -and
        (Test-Path -LiteralPath (Join-Path $_ 'MSBuild\Current\Bin\MSBuild.exe') -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $_ 'MSBuild\Microsoft\VC\v180\Platforms\x64\PlatformToolsets\v145\Toolset.props') -PathType Leaf)
    } | Select-Object -First 1
    if (!$install) {
        throw "No installation with MSBuild and desktop v145 (v180) was found. Detected paths: $($instances -join '; ')"
    }
} else {
    $vsRange = '[17.0,18.0)'
    $install = & $vswhere -latest -products '*' -version $vsRange -requires Microsoft.Component.MSBuild Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    if ($LASTEXITCODE -ne 0 -or !$install) { throw "No matching Visual Studio C++/MSBuild installation ($vsRange). Choose the appropriate build mode." }
}
$msbuild = Join-Path $install 'MSBuild\Current\Bin\MSBuild.exe'
if (!(Test-Path -LiteralPath $msbuild -PathType Leaf)) { throw "MSBuild not found: $msbuild" }

$buildArgs = @($project, '/restore', '/m', '/p:Configuration=Release', '/p:Platform=x64')
$output = Join-Path $root 'build\winui\RePastePreview.exe'

if ($Mode -eq 'Compatibility') {
    $toolset = Join-Path $install 'MSBuild\Microsoft\VC\v180\Platforms\x64\PlatformToolsets\v145\Toolset.props'
    if (!(Test-Path -LiteralPath $toolset -PathType Leaf)) { throw 'Desktop v145 toolset not found.' }

    $kits = (Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' -Name KitsRoot10 -ErrorAction SilentlyContinue).KitsRoot10
    if (!$kits) { $kits = Join-Path $programFilesX86 'Windows Kits\10' }
    function Test-WindowsSdk([string]$version) {
        if ([version]$version -lt [version]'10.0.22000.0') { return $false }
        foreach ($relative in @("Include\$version\um\Windows.h", "Lib\$version\um\x64\kernel32.lib", "References\$version", "UnionMetadata\$version", "DesignTime\CommonConfiguration\Neutral\UAP\$version\UAP.props")) {
            if (!(Test-Path -LiteralPath (Join-Path $kits $relative))) { return $false }
        }
        return $true
    }
    if (!$SdkVersion) {
        $SdkVersion = Get-ChildItem -LiteralPath (Join-Path $kits 'Include') -Directory |
            Where-Object { $_.Name -match '^10\.0\.\d+\.\d+$' } |
            Sort-Object { [version]$_.Name } -Descending |
            Where-Object { Test-WindowsSdk $_.Name } |
            Select-Object -First 1 -ExpandProperty Name
    }
    if (!$SdkVersion -or !(Test-WindowsSdk $SdkVersion)) {
        throw 'No complete Windows SDK 10.0.22000.0 or newer found. Use -SdkVersion to select an installed SDK.'
    }

    # Separate all build/restore outputs from the standard build and from the
    # earlier manual workaround. No source files or system files are deleted.
    $compat = Join-Path $root 'build\winui-compat'
    if ($Clean -and (Test-Path -LiteralPath $compat)) {
        Remove-Item -LiteralPath $compat -Recurse -Force
    }
    $out = Join-Path $compat 'bin'
    $obj = Join-Path $compat 'obj'
    $gen = Join-Path $obj 'Generated Files'
    $nuget = Join-Path $compat 'nuget'
    $targets = Join-Path $PSScriptRoot 'msbuild\WinUI.Compatibility.targets'
    New-Item -ItemType Directory -Path $out, $obj, $gen, $nuget -Force | Out-Null
    $output = Join-Path $out 'RePastePreview.exe'

    Write-Host "Experimental compatibility build: v145, SDK $SdkVersion"
    $buildArgs += @(
        '/p:PlatformToolset=v145',
        "/p:WindowsTargetPlatformVersion=$SdkVersion",
        "/p:TargetPlatformVersion=$SdkVersion",
        '/p:ApplicationType=',
        '/p:ApplicationTypeRevision=',
        '/p:RuntimeIdentifier=win-x64',
        '/p:RuntimeIdentifiers=win-x64',
        '/p:RePasteCompatibilityBuild=true',
        "/p:OutDir=$out/",
        "/p:IntDir=$obj/",
        "/p:IntermediateOutputPath=$obj/",
        "/p:BaseIntermediateOutputPath=$nuget/",
        "/p:MSBuildProjectExtensionsPath=$nuget/",
        "/p:GeneratedFilesDir=$gen/",
        "/p:XamlGeneratedOutputPath=$gen/",
        "/p:ForceImportAfterCppTargets=$targets",
        '/t:BuildGenerateSources;ComputeReferenceCLInput;MarkupCompilePass1;MarkupCompilePass2;BuildCompile;CompileXamlGeneratedFiles;Build'
    )
} else {
    Write-Host 'Standard WinUI build: VS 2022/v143'
    if ($SdkVersion) {
        $buildArgs += "/p:WindowsTargetPlatformVersion=$SdkVersion"
    }
    if ($Clean) { $buildArgs += '/t:Rebuild' }
}

Push-Location $root
try {
    Write-Host "MSBuild: $msbuild"
    & $msbuild @buildArgs
    if ($LASTEXITCODE -ne 0) { throw "WinUI build failed (exit code $LASTEXITCODE)." }
    if (!(Test-Path -LiteralPath $output -PathType Leaf)) { throw "Build did not produce $output" }
    Write-Host "Built: $output"
} finally {
    Pop-Location
}
