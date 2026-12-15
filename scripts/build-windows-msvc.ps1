# Native Windows build and deployment for AnimeEffects + AnieThumbnail.
#
# Run this from a Visual Studio 2022 Developer PowerShell (or after the MSVC
# environment is in scope so cl.exe/ninja/cmake resolve). It builds the
# non-Qt/Qt dependency libraries into an install prefix in dependency order,
# configures AnimeEffects against Qt 6.12 + that prefix + the FFmpeg SDK,
# builds the app, provider and test targets, runs the unit + provider gates,
# and assembles a self-contained deployment folder with windeployqt plus the
# runtime DLLs windeployqt cannot know about (anie-ui and FFmpeg).
#
# Example:
#   .\scripts\build-windows-msvc.ps1 `
#       -QtDir C:\Qt\6.12.0\msvc2022_64 `
#       -FfmpegDir C:\ffmpeg-sdk\ffmpeg-n9.0-latest-win64-gpl-shared-9.0 `
#       -DepsSourceRoot C:\src `
#       -PkgConfig C:\tools\pkgconf\pkgconf.exe
#
# DepsSourceRoot must contain checkouts named psd-cores, command-core,
# brush-core, anie-ui and Catch2. Pass -SkipDeps to use an already populated
# DepsPrefix (it must contain the installed CMake packages and DLLs).
#
# The deployment folder is also the "AnimeEffects-Win" folder the Inno Setup
# script scripts/AEWinInstaller.iss expects (copy/rename it beside the .iss as
# described in README.md's Windows section).
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$QtDir,
    [Parameter(Mandatory = $true)]
    [string]$FfmpegDir,
    [string]$DepsSourceRoot = "",
    [string]$DepsPrefix = "",
    [string]$PkgConfig = "pkg-config",
    [string]$BuildDir = "",
    [string]$Config = "Release",
    [string]$DistDir = "",
    [int]$Parallel = [Environment]::ProcessorCount,
    [switch]$SkipDeps,
    [switch]$SkipTests,
    [switch]$SkipPackage
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

function Invoke-Checked {
    param(
        [Parameter(Mandatory = $true)][string]$Exe,
        [Parameter(Mandatory = $true)][string[]]$Arguments
    )
    Write-Host ">> $Exe $($Arguments -join ' ')"
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Exe failed with exit code $LASTEXITCODE"
    }
}

function Resolve-FullPath {
    param([Parameter(Mandatory = $true)][string]$Path)
    return [IO.Path]::GetFullPath($Path)
}

$repoRoot = Resolve-FullPath (Join-Path $PSScriptRoot "..")
$QtDir = Resolve-FullPath $QtDir
$FfmpegDir = Resolve-FullPath $FfmpegDir
if (-not $BuildDir) { $BuildDir = Join-Path $repoRoot "build-win" }
$BuildDir = Resolve-FullPath $BuildDir
if (-not $DepsPrefix) { $DepsPrefix = Join-Path $BuildDir "deps" }
$DepsPrefix = Resolve-FullPath $DepsPrefix
if (-not $DistDir) { $DistDir = Join-Path (Join-Path $BuildDir $Config) "AnimeEffects-Windows-x64" }
$DistDir = Resolve-FullPath $DistDir

if (-not (Test-Path (Join-Path $QtDir "bin\windeployqt.exe"))) {
    throw "Qt 6.12 not found at '$QtDir' (missing bin\windeployqt.exe). Pass -QtDir <Qt>\6.12.0\msvc2022_64."
}
if (-not (Test-Path (Join-Path $FfmpegDir "lib\pkgconfig\libavcodec.pc"))) {
    throw "FFmpeg SDK not found at '$FfmpegDir' (missing lib\pkgconfig\libavcodec.pc). Point -FfmpegDir at a shared Windows FFmpeg SDK."
}
if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { throw "cmake was not found on PATH." }
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) { throw "ninja was not found on PATH." }
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
    throw "cl.exe was not found; run this from a Visual Studio Developer PowerShell or a shell with the MSVC environment."
}

$pkgCommand = Get-Command $PkgConfig -ErrorAction SilentlyContinue
if (-not $pkgCommand) {
    throw "pkg-config '$PkgConfig' was not found on PATH. Pass -PkgConfig <path-to-pkgconf.exe>."
}
$pkgPath = $pkgCommand.Source
Invoke-Checked $pkgPath @("--version") | Out-Null

$env:Path = @(
    (Join-Path $QtDir "bin"),
    (Join-Path $DepsPrefix "bin"),
    (Join-Path $FfmpegDir "bin"),
    $env:Path
) -join ";"
$env:PKG_CONFIG_PATH = Join-Path $FfmpegDir "lib\pkgconfig"

function Build-Dependency {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][string]$SourceDir,
        [string[]]$Options = @()
    )
    if (-not (Test-Path (Join-Path $SourceDir "CMakeLists.txt"))) {
        throw "Dependency source '$Name' was not found at '$SourceDir' (expected CMakeLists.txt). Set -DepsSourceRoot to the folder containing psd-cores, command-core, brush-core, anie-ui and Catch2."
    }
    $build = Join-Path (Join-Path $DepsPrefix "_build") $Name
    $configure = @(
        "-S", $SourceDir,
        "-B", $build,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_INSTALL_PREFIX=$DepsPrefix",
        "-DCMAKE_PREFIX_PATH=$QtDir;$DepsPrefix"
    ) + $Options
    Invoke-Checked "cmake" $configure
    Invoke-Checked "cmake" @("--build", $build, "--parallel", "$Parallel")
    Invoke-Checked "cmake" @("--install", $build)
}

if (-not $SkipDeps) {
    if (-not $DepsSourceRoot) {
        throw "Pass -DepsSourceRoot <folder containing psd-cores, command-core, brush-core, anie-ui and Catch2>, or -SkipDeps with an already installed -DepsPrefix."
    }
    $DepsSourceRoot = Resolve-FullPath $DepsSourceRoot
    Write-Host "== Building dependency packages into $DepsPrefix =="

    # psd-core needs zlib only for ZIP-compressed PSD channels; fetch its
    # pinned zlib so a stock Windows toolchain has full PSD support.
    Build-Dependency -Name "psd-cores" -SourceDir (Join-Path $DepsSourceRoot "psd-cores") -Options @(
        "-DPSD_CORE_BUILD_TESTS=OFF",
        "-DPSD_CORE_BUILD_TOOLS=OFF",
        "-DPSD_CORE_WARNINGS_AS_ERRORS=OFF",
        "-DPSD_CORE_FETCH_ZLIB=ON"
    )
    Build-Dependency -Name "command-core" -SourceDir (Join-Path $DepsSourceRoot "command-core") -Options @(
        "-DCOMMAND_CORE_BUILD_TESTS=OFF",
        "-DCOMMAND_CORE_BUILD_EXAMPLES=OFF"
    )
    Build-Dependency -Name "brush-core" -SourceDir (Join-Path $DepsSourceRoot "brush-core") -Options @(
        "-DBRUSH_CORE_BUILD_TESTS=OFF",
        "-DBRUSH_CORE_BUILD_TOOLS=OFF",
        "-DBRUSH_CORE_WARNINGS_AS_ERRORS=OFF"
    )
    Build-Dependency -Name "anie-ui" -SourceDir (Join-Path $DepsSourceRoot "anie-ui") -Options @(
        "-DANIE_UI_BUILD_TESTS=OFF",
        "-DANIE_UI_BUILD_EXAMPLES=OFF"
    )
    Build-Dependency -Name "Catch2" -SourceDir (Join-Path $DepsSourceRoot "Catch2") -Options @(
        "-DCATCH_DEVELOPMENT_BUILD=OFF",
        "-DCATCH_INSTALL_DOCS=OFF",
        "-DCATCH_INSTALL_EXTRAS=OFF",
        "-DBUILD_TESTING=OFF"
    )
}

Write-Host "== Configuring AnimeEffects =="
$aeConfigure = @(
    "-S", $repoRoot,
    "-B", $BuildDir,
    "-G", "Ninja Multi-Config",
    "-DCMAKE_PREFIX_PATH=$QtDir;$DepsPrefix",
    "-DPSD_CORE_PREFIX=$DepsPrefix",
    "-DCOMMAND_CORE_PREFIX=$DepsPrefix",
    "-DBRUSH_CORE_PREFIX=$DepsPrefix",
    "-DANIE_UI_PREFIX=$DepsPrefix",
    # State the package dirs too: when a build tree already exists, an old
    # *_DIR cache entry would otherwise win over the prefix hints.
    "-Dpsd-core_DIR=$(Join-Path $DepsPrefix 'lib\cmake\psd-core')",
    "-Dcommand-core_DIR=$(Join-Path $DepsPrefix 'lib\cmake\command-core')",
    "-Dbrush-core_DIR=$(Join-Path $DepsPrefix 'lib\cmake\brush-core')",
    "-Danie-ui_DIR=$(Join-Path $DepsPrefix 'lib\cmake\anie-ui')",
    "-DCatch2_DIR=$(Join-Path $DepsPrefix 'lib\cmake\Catch2')",
    "-DPKG_CONFIG_EXECUTABLE=$pkgPath",
    "-DAE_ALLOW_FREE_CODECS_ONLY=ON"
)
Invoke-Checked "cmake" $aeConfigure
Write-Host "== Building AnimeEffects, AnieThumbnail and tests =="
Invoke-Checked "cmake" @("--build", $BuildDir, "--config", $Config, "--parallel", "$Parallel")

if (-not $SkipTests) {
    Write-Host "== Running unit gates =="
    Invoke-Checked "ctest" @("--test-dir", $BuildDir, "-C", $Config, "--output-on-failure", "-L", "unit")
    Write-Host "== Running Windows thumbnail provider gate =="
    Invoke-Checked "ctest" @("--test-dir", $BuildDir, "-C", $Config, "--output-on-failure", "-R", "^thumbnail_provider$")
}

if (-not $SkipPackage) {
    $exeCandidates = @(
        (Join-Path (Join-Path $BuildDir $Config) "AnimeEffects.exe"),
        (Join-Path (Join-Path (Join-Path $BuildDir "src\gui") $Config) "AnimeEffects.exe"),
        (Join-Path (Join-Path $BuildDir "src\gui") "AnimeEffects.exe")
    )
    $exe = $exeCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $exe) { throw "AnimeEffects.exe was not found under '$BuildDir' after the build." }

    $providerCandidates = @(
        (Join-Path (Join-Path $BuildDir $Config) "AnieThumbnail.dll"),
        (Join-Path (Join-Path (Join-Path $BuildDir "src\thumbnail") $Config) "AnieThumbnail.dll"),
        (Join-Path (Join-Path $BuildDir "src\thumbnail") "AnieThumbnail.dll")
    )
    $provider = $providerCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $provider) { throw "AnieThumbnail.dll was not found under '$BuildDir' after the build." }

    Write-Host "== Deploying to $DistDir =="
    if (Test-Path $DistDir) { Remove-Item -Path $DistDir -Recurse -Force }
    New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
    Copy-Item -Path $exe -Destination $DistDir -Force
    Copy-Item -Path $provider -Destination $DistDir -Force

    $windeployqt = Join-Path $QtDir "bin\windeployqt.exe"
    $qmlDir = Join-Path (Join-Path $repoRoot "src") "gui\qml"
    Invoke-Checked $windeployqt @(
        "--release",
        "--compiler-runtime",
        "--dir", $DistDir,
        "--qmldir", $qmlDir,
        $exe
    )

    # windeployqt deploys Qt only. The shared anie-ui kit and the FFmpeg
    # avcodec/format/util/swscale/swresample DLLs are application runtime
    # dependencies it cannot discover from Qt metadata.
    $depsBin = Join-Path $DepsPrefix "bin"
    if (Test-Path $depsBin) {
        Get-ChildItem -Path (Join-Path $depsBin "*.dll") | ForEach-Object {
            Copy-Item -Path $_.FullName -Destination $DistDir -Force
        }
    }
    $ffmpegBin = Join-Path $FfmpegDir "bin"
    if (Test-Path $ffmpegBin) {
        Get-ChildItem -Path (Join-Path $ffmpegBin "*.dll") | ForEach-Object {
            Copy-Item -Path $_.FullName -Destination $DistDir -Force
        }
    }

    $dllCount = (Get-ChildItem -Path $DistDir -Filter *.dll -Recurse | Measure-Object).Count
    Write-Host "Deployed $exe and $provider to $DistDir ($dllCount DLLs)."
    Write-Host "Run AnimeEffects.exe from that folder, or register AnieThumbnail.dll with regsvr32 /s /n /i:user `"$DistDir\AnieThumbnail.dll`" for portable Explorer thumbnails."
}
