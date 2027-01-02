# Builds and deploys the SeatHub client (D-15, D-16, D-43; ADR-0086).
#
# Packaging is a separate step: scripts\pack-seathub.ps1 turns the deploy folder into the Velopack
# release (Setup.exe, the full package and releases.win.json). Nothing here needs the Qt Installer
# Framework any more - SeatHub installs and updates through Velopack (ADR-0086).
#
# This is the recipe the fork was missing: the binary built, but nothing put it in a folder with
# the libraries it needs, so it would not launch. Upstream's scripts\build-arch.bat does exactly
# this job for upstream, and its deploy sequence is the reference this script follows. It calls
# `scripts\vswhere.exe -latest` without -requires, which resolves the machine's Visual Studio
# *Community* install; that install has no VC toolset directory at all, so build-arch.bat cannot
# run here. This script calls BuildTools' vcvars64.bat directly instead.
#
# Usage, from anywhere:
#     pwsh -File scripts\build-seathub.ps1                 # full build and deploy
#     pwsh -File scripts\build-seathub.ps1 -SkipBuild      # reuse the existing release build
#
# Output:
#     build\deploy-x64-release\                the complete, launchable client folder
#     build\velopack-libc-<version>\           Velopack's C library, fetched when absent (pinned URL and SHA-256)
#
# There is no build number here: D-46 keeps SeatHub's version and a monotonic build number in the
# feed row, and the number is a property of the *release*, not of the binary.

[CmdletBinding()]
param(
    [string]$QtDir = 'C:\Qt\6.11.2\msvc2022_64',
    [string]$VcVars = '',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$RepoRoot = Split-Path -Parent $PSScriptRoot
$BuildRoot = Join-Path $RepoRoot 'build'
$BuildFolder = Join-Path $BuildRoot 'build-x64-release'
$DeployFolder = Join-Path $BuildRoot 'deploy-x64-release'

function Step($text) { Write-Host "`n=== $text ===" -ForegroundColor Cyan }
function Require($path, $what) {
    if (-not (Test-Path -LiteralPath $path)) { throw "$what not found: $path" }
}

# Locates vcvars64.bat for an install that actually has the VC toolset.
#
# This is the bug that made upstream's scripts\build-arch.bat unusable here: it calls
# `vswhere.exe -latest` with no -requires, which resolves the machine's Visual Studio *Community*
# install, and that install has no VC toolset directory at all. -requires names the component that
# has to be present, so the answer is an install that can actually compile.
function Find-VcVars {
    foreach ($candidate in @(
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat'
    )) {
        if (-not (Test-Path -LiteralPath $candidate)) { continue }
        # A vcvars64.bat whose install has no VC toolset directory is worse than no answer at all:
        # that is exactly the Visual Studio Community install on this machine.
        $msvcRoot = Join-Path (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $candidate))) 'Tools\MSVC'
        if (Test-Path -LiteralPath $msvcRoot) { return $candidate }
    }

    $vswhere = Join-Path $PSScriptRoot 'vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $install = & $vswhere -latest -products * `
            -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
            -property installationPath 2>$null
        if ($install) {
            $found = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
            if (Test-Path -LiteralPath $found) { return $found }
        }
    }
    throw 'vcvars64.bat not found. Install the "Desktop development with C++" workload (which carries the MSVC v143 x64 toolset), or pass -VcVars.'
}

# ---------------------------------------------------------------- toolchain
Step 'Toolchain'
Require $QtDir "Qt directory (pass -QtDir)"
if (-not $VcVars) { $VcVars = Find-VcVars }
Require $VcVars "MSVC vcvars64.bat"

$qmake = Join-Path $QtDir 'bin\qmake.exe'
$windeployqt = Join-Path $QtDir 'bin\windeployqt.exe'
$jom = Join-Path $RepoRoot 'scripts\jom.exe'
foreach ($tool in @($qmake, $windeployqt, $jom)) { Require $tool "build tool" }

# The MSVC environment has to be imported into this shell: the compiler, the linker and
# windeployqt's dependency walk all need it.
$env:PATH = "$(Join-Path $QtDir 'bin');$env:PATH"
cmd /c "`"$VcVars`" >nul 2>&1 && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}
Require (Join-Path $env:VCToolsInstallDir 'bin\Hostx64\x64\cl.exe') "MSVC x64 compiler"
Write-Host "Qt       : $((& $qmake -query QT_VERSION))"
Write-Host "MSVC     : $((& (Join-Path $env:VCToolsInstallDir 'bin\Hostx64\x64\cl.exe') 2>&1 | Select-String -Pattern 'Version' | Select-Object -First 1) -replace '\s+', ' ')"

# ---------------------------------------------------------------- version
# One place names the version the installer, the feed and the licenses agree on: the header the
# client itself compiles in (D-46). Parsing it beats keeping a second copy in this script.
$versionHeader = Get-Content -LiteralPath (Join-Path $RepoRoot 'app\seathub\seathub_version.h') -Raw
if ($versionHeader -notmatch 'SEATHUB_VERSION\s+"([^"]+)"') {
    throw 'SEATHUB_VERSION not found in app\seathub\seathub_version.h'
}
$Version = $Matches[1]
Write-Host "SeatHub  : $Version"

# Exact equality between the two homes of one release number (T-06.7-89, plan 06.7-21). The
# comparison against the built exe below only prefix-matches (`-notlike "$Version*"`), so 0.1.2
# would pass against 0.1.25 there. This check is what makes a mismatch fail the build instead of
# publishing a setup whose feed version disagrees with the client binary (A-90: both files move
# together, in one commit).
$versionTxtPath = Join-Path $RepoRoot 'app\version.txt'
Require $versionTxtPath 'app\version.txt'
$VersionTxt = (Get-Content -LiteralPath $versionTxtPath -Raw).Trim()
if ($VersionTxt -ne $Version) {
    throw "version files disagree: app\version.txt says '$VersionTxt' but app\seathub\seathub_version.h says '$Version'. Bump both together in one commit (A-90)."
}

# ---------------------------------------------------------------- sentry-native (06.3.1 D-02, D-18)
# Built here, not only in CI: this script is "the recipe of record" (see the header above), and
# two build recipes for the same dependency would drift. The pin (version + SHA-256) is mirrored
# from seathub-ops/pins.yaml `sentry_native` - the build verifies the digest itself rather than
# trusting that mirror, so a tampered download (T-06.3.1-19) is caught here regardless.
Step 'sentry-native 0.17.1 (crashpad)'
$SentryVersion = '0.17.1'
$SentryZipSha256 = 'e510b714ac0fb5c24b08011e07c5b13fa01c9bd0f40708356e4af022aa20c5a1'
$SentryRoot = Join-Path $BuildRoot "sentry-native-$SentryVersion"
$SentryInstallDir = Join-Path $SentryRoot 'install'
$SentryHeader = Join-Path $SentryInstallDir 'include\sentry.h'

if (Test-Path -LiteralPath $SentryHeader) {
    Write-Host "sentry-native $SentryVersion already installed at $SentryInstallDir (cache hit)"
}
else {
    New-Item -ItemType Directory -Force -Path $BuildRoot | Out-Null
    $SentryZipPath = Join-Path $BuildRoot 'sentry-native.zip'
    $SentryExtractDir = Join-Path $SentryRoot 'src'
    $SentryBuildDir = Join-Path $SentryRoot 'build'

    if (-not (Test-Path -LiteralPath $SentryZipPath)) {
        $SentryZipUrl = "https://github.com/getsentry/sentry-native/releases/download/$SentryVersion/sentry-native.zip"
        Write-Host "Downloading $SentryZipUrl"
        Invoke-WebRequest -Uri $SentryZipUrl -OutFile $SentryZipPath
    }
    $actualHash = (Get-FileHash -LiteralPath $SentryZipPath -Algorithm SHA256).Hash.ToLower()
    if ($actualHash -ne $SentryZipSha256) {
        Remove-Item -LiteralPath $SentryZipPath -Force
        throw "sentry-native.zip SHA-256 mismatch: expected $SentryZipSha256, got $actualHash (T-06.3.1-19: refusing a tampered or corrupted download)"
    }

    if (Test-Path -LiteralPath $SentryExtractDir) { Remove-Item -LiteralPath $SentryExtractDir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $SentryExtractDir | Out-Null
    Expand-Archive -LiteralPath $SentryZipPath -DestinationPath $SentryExtractDir -Force

    # The zip's top-level folder name is not assumed - find the source root by locating the
    # CMakeLists.txt that sits beside external\crashpad, the same way the version above is parsed
    # from seathub_version.h rather than hard-coded.
    $SentryCmakeLists = Get-ChildItem -Path $SentryExtractDir -Filter 'CMakeLists.txt' -Recurse |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.Directory.FullName 'external\crashpad') } |
        Select-Object -First 1
    if (-not $SentryCmakeLists) { throw "sentry-native source root not found under $SentryExtractDir (no CMakeLists.txt beside external\crashpad)" }
    $SentrySrcDir = $SentryCmakeLists.Directory.FullName

    # Ninja if Qt's copy is present (the SPIKE's proven recipe: 259 steps, about 1 minute), else
    # fall back to NMake Makefiles.
    $ninja = Join-Path (Split-Path -Parent (Split-Path -Parent $QtDir)) 'Tools\Ninja\ninja.exe'
    $generator = 'NMake Makefiles'
    if (Test-Path -LiteralPath $ninja) {
        $env:PATH = "$(Split-Path -Parent $ninja);$env:PATH"
        $generator = 'Ninja'
    }

    if (Test-Path -LiteralPath $SentryBuildDir) { Remove-Item -LiteralPath $SentryBuildDir -Recurse -Force }
    & cmake -S $SentrySrcDir -B $SentryBuildDir -G $generator -DCMAKE_BUILD_TYPE=RelWithDebInfo `
        -DSENTRY_BACKEND=crashpad -DSENTRY_TRANSPORT=winhttp -DSENTRY_BUILD_SHARED_LIBS=ON `
        -DSENTRY_BUILD_TESTS=OFF -DSENTRY_BUILD_EXAMPLES=OFF -DSENTRY_INTEGRATION_QT=OFF `
        -DSENTRY_BUILD_RUNTIMESTATIC=ON
    if ($LASTEXITCODE -ne 0) { throw "cmake configure (sentry-native) failed with exit code $LASTEXITCODE" }

    # SENTRY_INTEGRATION_QT must stay OFF (D-02): it installs its own qInstallMessageHandler and
    # would silently detach LogTee's single-installation contract.
    $cacheText = Get-Content -LiteralPath (Join-Path $SentryBuildDir 'CMakeCache.txt') -Raw
    if ($cacheText -notmatch 'SENTRY_INTEGRATION_QT:BOOL=OFF') {
        throw 'sentry-native CMake cache does not have SENTRY_INTEGRATION_QT:BOOL=OFF (D-02 requires the Qt integration stay off)'
    }

    & cmake --build $SentryBuildDir --config RelWithDebInfo
    if ($LASTEXITCODE -ne 0) { throw "cmake --build (sentry-native) failed with exit code $LASTEXITCODE" }

    & cmake --install $SentryBuildDir --prefix $SentryInstallDir --config RelWithDebInfo
    if ($LASTEXITCODE -ne 0) { throw "cmake --install (sentry-native) failed with exit code $LASTEXITCODE" }

    Require $SentryHeader 'sentry-native install (sentry.h)'
}

# D-04's build assertion (SV-D2, 06.3.1-RESEARCH-SPIKE-CRASHPAD.md § 8): crashpad_wer.dll must not
# depend on VCRUNTIME140.dll. It is loaded by WerFault from outside SeatHub's own folder, so an
# app-local CRT deploy does not help it; SENTRY_BUILD_RUNTIMESTATIC=ON is what removes the
# dependency, and this assertion holds every run, cache hit or not, to catch a future sentry-native
# upgrade that changes that default back.
$crashpadWerDll = Join-Path $SentryInstallDir 'bin\crashpad_wer.dll'
Require $crashpadWerDll 'crashpad_wer.dll (sentry-native install)'
$dumpbin = Join-Path $env:VCToolsInstallDir 'bin\Hostx64\x64\dumpbin.exe'
Require $dumpbin 'dumpbin.exe'
$dependents = & $dumpbin /dependents $crashpadWerDll
if ($LASTEXITCODE -ne 0) { throw "dumpbin /dependents failed with exit code $LASTEXITCODE" }
if (($dependents | Out-String) -match 'VCRUNTIME140') {
    throw "crashpad_wer.dll depends on VCRUNTIME140.dll; SENTRY_BUILD_RUNTIMESTATIC=ON should remove this dependency (D-04, D-18 SV-D2)"
}

$env:SEATHUB_SENTRY_DIR = $SentryInstallDir
Write-Host "sentry-native install: $SentryInstallDir"

# ---------------------------------------------------------------- velopack_libc (ADR-0086)
# Velopack's C library (MIT), the version and update source docs/evidence/m001/velopack-proof.md recorded.
# Fetched into build\ when absent. GitHub publishes no checksum file for this asset, so the SHA-256 below
# is the digest T082 computed over the exact 30,774,789-byte download; the build verifies it itself and
# refuses a tampered or corrupted download. The pin is mirrored from the same evidence, like sentry-native's.
Step 'velopack_libc 1.2.161 (Velopack C library)'
$VelopackVersion = '1.2.161'
$VelopackZipSha256 = '31de8f2cf05a47bd5328a9f98b0c41aec1582156f6075f1058b26941f7f17c20'
$VelopackRoot = Join-Path $BuildRoot "velopack-libc-$VelopackVersion"
$VelopackHeader = Join-Path $VelopackRoot 'include\Velopack.h'
$VelopackDll = Join-Path $VelopackRoot 'lib\velopack_libc_win_x64_msvc.dll'
$VelopackImportLib = Join-Path $VelopackRoot 'lib\velopack_libc_win_x64_msvc.dll.lib'

if ((Test-Path -LiteralPath $VelopackHeader) -and (Test-Path -LiteralPath $VelopackDll) -and (Test-Path -LiteralPath $VelopackImportLib)) {
    Write-Host "velopack_libc $VelopackVersion already extracted at $VelopackRoot (cache hit)"
}
else {
    New-Item -ItemType Directory -Force -Path $BuildRoot | Out-Null
    $VelopackZipPath = Join-Path $BuildRoot "velopack_libc_$VelopackVersion.zip"
    if (-not (Test-Path -LiteralPath $VelopackZipPath)) {
        $VelopackZipUrl = "https://github.com/velopack/velopack/releases/download/$VelopackVersion/velopack_libc_$VelopackVersion.zip"
        Write-Host "Downloading $VelopackZipUrl"
        Invoke-WebRequest -Uri $VelopackZipUrl -OutFile $VelopackZipPath
    }
    $actualVelopackHash = (Get-FileHash -LiteralPath $VelopackZipPath -Algorithm SHA256).Hash.ToLower()
    if ($actualVelopackHash -ne $VelopackZipSha256) {
        Remove-Item -LiteralPath $VelopackZipPath -Force
        throw "velopack_libc zip SHA-256 mismatch: expected $VelopackZipSha256, got $actualVelopackHash (refusing a tampered or corrupted download)"
    }
    if (Test-Path -LiteralPath $VelopackRoot) { Remove-Item -LiteralPath $VelopackRoot -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $VelopackRoot | Out-Null
    Expand-Archive -LiteralPath $VelopackZipPath -DestinationPath $VelopackRoot -Force
    Require $VelopackHeader 'Velopack.h (velopack_libc zip)'
    Require $VelopackDll 'velopack_libc_win_x64_msvc.dll (velopack_libc zip)'
    Require $VelopackImportLib 'velopack_libc_win_x64_msvc.dll.lib (velopack_libc zip)'
}
# app\app.pro reads this at qmake time, like SEATHUB_SENTRY_DIR above.
$env:SEATHUB_VELOPACK_DIR = $VelopackRoot
Write-Host "velopack_libc: $VelopackRoot"

# ---------------------------------------------------------------- look fonts
# The fonts of the RentaPC look (D-10): fetched and SHA-256 checked here, compiled into SeatHub.exe,
# never committed. Their licence texts are copied beside the others below.
Step 'Look fonts'
$LookFontsDir = Join-Path $BuildRoot 'fonts'
& (Join-Path $PSScriptRoot 'fetch-fonts.ps1') -OutDir $LookFontsDir
# app\app.pro reads this at qmake time.
$env:SEATHUB_FONTS_DIR = $LookFontsDir

# ---------------------------------------------------------------- build
if (-not $SkipBuild) {
    Step "Build (release, all of moonlight-qt.pro: app, AntiHooking, soundio)"
    New-Item -ItemType Directory -Force -Path $BuildFolder | Out-Null
    Push-Location $BuildFolder
    try {
        & $qmake (Join-Path $RepoRoot 'moonlight-qt.pro')
        if ($LASTEXITCODE -ne 0) { throw "qmake failed with exit code $LASTEXITCODE" }

        # app.pro bakes app\version.txt into DEFINES (VERSION_STR) and into the generated Windows
        # resource file at *qmake* time, and qmake reads that file through $$cat(), which registers
        # no dependency on it. So the top-level qmake above leaves app\Makefile alone when only the
        # version changed, and the build silently ships the previous version - measured: the
        # Makefile kept `-DVERSION_STR=\"6.1.0\"` and `/VERSION:6.1` after version.txt said 0.1.0,
        # and SeatHub.exe reported 6.1.0.0. Regenerating app's Makefile unconditionally is what makes
        # a version bump actually reach the binary's file-version resource.
        # The top-level qmake above writes only the top-level Makefile. `moonlight-qt.pro` is
        # TEMPLATE = subdirs, and on a subdirs project the per-subdirectory Makefiles are
        # generated by make, not by that qmake call - the generated `sub-app-release` rule
        # opens with `@if not exist app\ mkdir app\`. So build-x64-release\app does not exist
        # yet on a clean tree and the forced app qmake below cannot cd into it. This is only
        # invisible locally because line 120 reuses the build folder and never cleans it, so
        # app\ survives from an earlier run. CI starts cold every time, which is why this
        # script failed there on its first execution and had never failed here.
        New-Item -ItemType Directory -Force -Path (Join-Path $BuildFolder 'app') | Out-Null
        Push-Location (Join-Path $BuildFolder 'app')
        try {
            & $qmake (Join-Path $RepoRoot 'app\app.pro')
            if ($LASTEXITCODE -ne 0) { throw "qmake (app) failed with exit code $LASTEXITCODE" }
        }
        finally { Pop-Location }

        & $jom release
        if ($LASTEXITCODE -ne 0) { throw "jom failed with exit code $LASTEXITCODE" }
    }
    finally { Pop-Location }

    # Claim nothing the compiler did not do: the shipped binary must report the version this script
    # packages, or the release feed's comparison and the file properties disagree with the installer.
    $builtExe = Join-Path $BuildFolder 'app\release\SeatHub.exe'
    $builtVersion = (Get-Item $builtExe).VersionInfo.FileVersion
    if ($builtVersion -notlike "$Version*") {
        throw "built $builtExe reports file version $builtVersion, expected $Version"
    }
    Write-Host "Built client file version: $builtVersion"
}
else {
    Write-Host 'Skipping the build (-SkipBuild); reusing the existing release build.'
}

$clientExe = Join-Path $BuildFolder 'app\release\SeatHub.exe'
$antiHookingDll = Join-Path $BuildFolder 'AntiHooking\release\AntiHooking.dll'
Require $clientExe "built client"
Require $antiHookingDll "built AntiHooking.dll"

# ---------------------------------------------------------------- deploy
Step 'Deploy: the folder the client needs to launch'
if (Test-Path -LiteralPath $DeployFolder) { Remove-Item -LiteralPath $DeployFolder -Recurse -Force }
New-Item -ItemType Directory -Force -Path $DeployFolder | Out-Null

# 1. The prebuilt libraries upstream ships in libs\ (FFmpeg, dav1d, libplacebo, opus, SDL2,
#    OpenSSL, discord-rpc). Scripts\build-arch.bat does the same copy.
Copy-Item -Path (Join-Path $RepoRoot 'libs\windows\lib\x64\*.dll') -Destination $DeployFolder -Force

# 2. AntiHooking is a separate subproject of moonlight-qt.pro, so its DLL is not beside the client.
Copy-Item -LiteralPath $antiHookingDll -Destination $DeployFolder -Force

# 3. The gamepad mapping database is read at runtime from beside the executable.
Copy-Item -LiteralPath (Join-Path $RepoRoot 'app\SDL_GameControllerDB\gamecontrollerdb.txt') -Destination $DeployFolder -Force

# 4. Qt itself. The flag list is upstream's (build-arch.bat, Qt 6.5+ branch) with one deliberate
#    difference: --no-opengl-sw is dropped, so the software OpenGL fallback stays. SeatHub runs on
#    machines we do not control and a missing GL driver must degrade, not fail.
$QtDeployArgs = @(
    '--dir', $DeployFolder,
    '--release',
    '--qmldir', (Join-Path $RepoRoot 'app\gui'),
    '--no-compiler-runtime',         # replaced below by the Microsoft-signed redistributable DLLs
    '--no-sql',                      # no SQL driver is used
    '--no-ffmpeg',                   # FFmpeg comes from libs\windows\lib\x64, not from Qt
    '--no-system-d3d-compiler',      # ship Qt's D3Dcompiler_47.dll
    '--no-system-dxc-compiler',
    '--skip-plugin-types', 'qmltooling,generic',
    '--no-quickcontrols2fusion',
    '--no-quickcontrols2imagine',
    '--no-quickcontrols2universal',
    '--no-quickcontrols2fusionstyleimpl',
    '--no-quickcontrols2imaginestyleimpl',
    '--no-quickcontrols2universalstyleimpl',
    '--no-quickcontrols2windowsstyleimpl',
    $clientExe
)
& $windeployqt @QtDeployArgs
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed with exit code $LASTEXITCODE" }

# 5. The style implementations windeployqt still copies - the client uses the Basic style only.
foreach ($dropped in @(
        'qml\QtQuick\Controls\Fusion', 'qml\QtQuick\Controls\Imagine',
        'qml\QtQuick\Controls\Universal', 'qml\QtQuick\Controls\Windows',
        'qml\QtQuick\NativeStyle')) {
    $path = Join-Path $DeployFolder $dropped
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force }
}

# 6. The application itself.
Copy-Item -LiteralPath $clientExe -Destination $DeployFolder -Force

# 6b. sentry-native with crashpad (06.3.1 D-02, D-18): the DLL, the out-of-process handler and the
#     WER helper module. Never the .pdb files (D-12-pdb: symbols upload to Sentry's CI step, never
#     ship to a customer PC).
foreach ($sentryFile in @('sentry.dll', 'crashpad_handler.exe', 'crashpad_wer.dll')) {
    Copy-Item -LiteralPath (Join-Path $SentryInstallDir "bin\$sentryFile") -Destination $DeployFolder -Force
}

# 6c. Velopack's C library, under the exact file name the built client imports (read from the exe itself, so
#     a rename in a later library version fails the build here, not on a customer PC). Update.exe and the
#     install, update and uninstall hooks all run through this DLL (ADR-0086).
$velopackImports = (& $dumpbin /dependents $clientExe | Out-String)
if ($LASTEXITCODE -ne 0) { throw "dumpbin /dependents $clientExe failed with exit code $LASTEXITCODE" }
$velopackImportMatch = [regex]::Match($velopackImports, '(?im)^\s+(velopack[^\s]*\.dll)\s*$')
if (-not $velopackImportMatch.Success) { throw "$clientExe does not import a velopack DLL; app.pro did not link velopack_libc" }
$velopackDeployName = $velopackImportMatch.Groups[1].Value
Copy-Item -LiteralPath $VelopackDll -Destination (Join-Path $DeployFolder $velopackDeployName) -Force
Write-Host "Velopack library deployed as $velopackDeployName"

# 7. The Microsoft-signed VC++ runtime, copied from the redistributable directory and NOT harvested:
#    repackaging the unsiged build-tree copies would break their signature.
#    The redist folder is versioned separately from the toolset (14.44.35112 against a 14.44.35207
#    toolset here) and the MSVC redist root also holds a non-numeric `v143` directory, so the
#    version is taken from VCToolsRedistDir when vcvars64 set it, and any non-numeric sibling is
#    skipped when it did not.
$crtDir = $null
if ($env:VCToolsRedistDir -and (Test-Path -LiteralPath $env:VCToolsRedistDir)) {
    $crtDir = Get-ChildItem -Path (Join-Path $env:VCToolsRedistDir 'x64') -Directory -Filter 'Microsoft.VC*.CRT' |
        Select-Object -First 1
}
if (-not $crtDir) {
    $redistRoot = Join-Path (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $env:VCToolsInstallDir))) 'Redist\MSVC'
    $crtDir = Get-ChildItem -Path $redistRoot -Directory |
        Where-Object { $_.Name -match '^\d+(\.\d+)*$' } |
        Sort-Object { [version]$_.Name } -Descending |
        ForEach-Object { Get-ChildItem -Path (Join-Path $_.FullName 'x64') -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue } |
        Select-Object -First 1
}
if (-not $crtDir) { throw 'VC++ redistributable CRT directory not found; run from a vcvars64 environment' }
Copy-Item -Path (Join-Path $crtDir.FullName '*.dll') -Destination $DeployFolder -Force
Write-Host "VC++ runtime from: $($crtDir.FullName)"

# 8. No portable.dat, deliberately. Upstream writes one for its portable build so the app keeps
#    its settings beside itself; SeatHub must keep them under the customer's profile, because that
#    is the state D-45 tells the uninstaller to remove.

# 9. Open Sans' own licence (D-15): shipped beside the client, not merged into the GPL/written-offer
#    licence page below, since the OFL is a separate licence for a separate, unmodified asset.
$licensesDir = Join-Path $DeployFolder 'licenses'
New-Item -ItemType Directory -Force -Path $licensesDir | Out-Null
Copy-Item -LiteralPath (Join-Path $RepoRoot 'app\seathub\fonts\OFL.txt') -Destination (Join-Path $licensesDir 'OpenSans-OFL.txt') -Force

# 10. The GPL text and the corresponding-source offer. The Qt Installer Framework licence page used to show
#     them; Velopack's Setup has no licence page, so they travel inside the app folder instead (Pitfall 9: a
#     licence file on its own does not discharge the source obligation, so the offer ships with it).
Copy-Item -LiteralPath (Join-Path $RepoRoot 'GPL-3.0.txt') -Destination (Join-Path $licensesDir 'GPL-3.0.txt') -Force
# 10-08 Task 3: the shipped offer names the exact commit this build came from. The repository copy
# holds @COMMIT@; the copy beside the binary gets `git rev-parse HEAD` and never ships the placeholder.
$offerSource = Join-Path $RepoRoot 'installer\WRITTEN-OFFER.txt'
$offerText = [IO.File]::ReadAllText($offerSource)
$builtCommit = ''
try { $builtCommit = ((& git -C $RepoRoot rev-parse HEAD 2>$null) -join "`n").Trim() } catch { $builtCommit = '' }
if ($LASTEXITCODE -ne 0 -or -not $builtCommit) { throw 'WRITTEN-OFFER.txt: git rev-parse HEAD failed, so the built commit is unknown' }
if ($builtCommit -notmatch '^[0-9a-f]{40}$') { throw "WRITTEN-OFFER.txt: git rev-parse HEAD gave '$builtCommit', not a 40-digit commit" }
$offerText = $offerText.Replace('@COMMIT@', $builtCommit)
if ($offerText.Contains('@COMMIT@')) { throw 'WRITTEN-OFFER.txt still holds @COMMIT@ after naming the built commit' }
[IO.File]::WriteAllText((Join-Path $licensesDir 'WRITTEN-OFFER.txt'), $offerText, (New-Object Text.UTF8Encoding($false)))

# 11. The licences of the look's fonts, which are compiled into SeatHub.exe and are not under the GPL.
Copy-Item -LiteralPath (Join-Path $LookFontsDir 'FFL.txt') -Destination (Join-Path $licensesDir 'Fontshare-FFL.txt') -Force
Copy-Item -LiteralPath (Join-Path $LookFontsDir 'OFL.txt') -Destination (Join-Path $licensesDir 'GeistMono-OFL.txt') -Force

# ---------------------------------------------------------------- verify deploy
Step 'Verify the deploy folder'
$missing = @()
foreach ($required in @('SeatHub.exe', 'AntiHooking.dll', 'gamecontrollerdb.txt', 'Qt6Core.dll',
        'Qt6Quick.dll', 'Qt6WebSockets.dll', 'Qt6Svg.dll', 'SDL2.dll', 'avcodec-61.dll', 'opus.dll',
        'libssl-3-x64.dll', 'msvcp140.dll', 'vcruntime140.dll',
        'sentry.dll', 'crashpad_handler.exe', 'crashpad_wer.dll', $velopackDeployName)) {
    if (-not (Test-Path -LiteralPath (Join-Path $DeployFolder $required))) { $missing += $required }
}
foreach ($requiredDir in @('platforms', 'imageformats', 'tls', 'qml')) {
    if (-not (Test-Path -LiteralPath (Join-Path $DeployFolder $requiredDir))) { $missing += "$requiredDir\" }
}
foreach ($licenceFile in @('OpenSans-OFL.txt', 'GPL-3.0.txt', 'WRITTEN-OFFER.txt',
        'Fontshare-FFL.txt', 'GeistMono-OFL.txt')) {
    if (-not (Test-Path -LiteralPath (Join-Path $DeployFolder "licenses\$licenceFile"))) { $missing += "licenses\$licenceFile" }
}
if ($missing.Count -gt 0) { throw "deploy folder is incomplete, missing: $($missing -join ', ')" }
$deploySize = (Get-ChildItem -LiteralPath $DeployFolder -Recurse -File | Measure-Object -Property Length -Sum).Sum
Write-Host ('OK - {0:N1} MB' -f ($deploySize / 1MB))

Write-Host "`nDone." -ForegroundColor Green
Write-Host "  deploy   : $DeployFolder"
Write-Host "`nNext: pwsh -File scripts\pack-seathub.ps1 packs the deploy folder into the Velopack release"
Write-Host "(Setup.exe, the full package and releases.win.json). The release is unsigned (D-43): Windows"
Write-Host "may show its unknown-publisher warning for a browser download of Setup.exe; the install itself"
Write-Host "is per user and raises no administrator prompt (ADR-0086)."
