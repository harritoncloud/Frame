# Builds bin\FrameOverlay.exe and bin\FrameView.dll. With -Test it builds the console checks instead and runs them side
# by side. They show no windows and take no hotkeys that anybody could press. -Run picks some of them, "none" only builds.
param([switch]$Test, [string[]]$Run)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$work = "$root\deps\overlay"
New-Item -ItemType Directory -Force -Path $work, "$root\bin" | Out-Null

# The compiler: a portable copy next to the repository, or an installed Visual Studio.
if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $setup = "$root\..\_tools\msvc\setup_x64.cmd"
    if (!(Test-Path $setup)) {
        $where = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
        if (!(Test-Path $where)) { throw 'Install Visual Studio Build Tools with the C++ workload.' }
        $setup = (& $where -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath) + '\VC\Auxiliary\Build\vcvars64.bat'
    }
    cmd /c "`"$setup`" >nul && set" | ForEach-Object {
        $name, $value = $_ -split '=', 2
        if ($value) { Set-Item "env:$name" $value }
    }
}

# What the encoder and the decoder of the graphics driver understand. The driver itself is not needed for building.
foreach ($header in @(
    @('nvEncodeAPI.h', 'DBDAA8BCBC2B9325BD24BC68B36170A8432411518040E8D4C8421608CF217425'),
    @('dynlink_cuda.h', '2C74CF9B0ACE0503CA18D2C43645D6CB1EC0DD7EA7163F7880BBA5141586F275'),
    @('dynlink_cuviddec.h', '583811DE4CFB34468BC39070C0DB6C67E832E48C9A4496208B4CF1A7D013AEDC'),
    @('dynlink_nvcuvid.h', '59790155910C3556720107385607154205983AD35C5395FCD1CB01AF6673A803'))) {
    $file = "$work\$($header[0])"
    if (!(Test-Path $file)) {
        Invoke-WebRequest -UseBasicParsing -Uri "https://raw.githubusercontent.com/FFmpeg/nv-codec-headers/n12.1.14.0/include/ffnvcodec/$($header[0])" -OutFile $file
    }
    if ((Get-FileHash $file).Hash -ne $header[1]) { throw "Unexpected SHA-256 for $file" }
}

$shader = "$PSScriptRoot\convert.hlsl"
$film = "$PSScriptRoot\film.hlsl"
$entries = @(
    @('vsScreen', 'vs_5_0', ''), @('vsPointer', 'vs_5_0', ''), @('psCopy', 'ps_5_0', ''), @('psCopyHdr', 'ps_5_0', 'psCopy'),
    @('psScale', 'ps_5_0', ''), @('psScaleHdr', 'ps_5_0', 'psScale'), @('psEnlarge', 'ps_5_0', ''), @('psLuma', 'ps_5_0', ''), @('psLumaSharp', 'ps_5_0', ''), @('psTint', 'ps_5_0', ''), @('psKeep', 'ps_5_0', ''), @('psChroma', 'ps_5_0', ''), @('psLumaLarge', 'ps_5_0', ''), @('psChromaLarge', 'ps_5_0', ''), @('psPicture', 'ps_5_0', ''), @('psPointer', 'ps_5_0', ''))
foreach ($name in 'psStored', 'psBegin', 'psLow', 'psMoments', 'psLine', 'psColour', 'psMissing', 'psAgain', 'psSoft', 'psBand', 'psPower', 'psGain', 'psSame', 'psLower', 'psWide', 'psTallLuma', 'psTallColour') { $entries += , @($name, 'ps_5_0', '', $film) }
foreach ($entry in $entries) {
    $out = "$work\$($entry[0]).h"
    $source = if ($entry[3]) { $entry[3] } else { $shader }
    if ((Test-Path $out) -and (Get-Item $out).LastWriteTime -gt (Get-Item $source).LastWriteTime) { continue }
    $name = if ($entry[2]) { $entry[2] } else { $entry[0] }
    $define = if ($entry[2]) { @('/D', 'HDR=1') } else { @() }
    & fxc.exe /nologo /O3 /T $entry[1] /E $name @define /Vn $entry[0] /Fh $out $source | Out-Null
    if ($LASTEXITCODE) { throw "Shader $($entry[0]) failed" }
}

$common = '/nologo', '/std:c++20', '/utf-8', '/EHsc', '/O2', '/MT', '/W4', '/wd4100', '/wd4201', '/wd4324', '/Gw', '/Zc:__cplusplus', '/permissive-',
    '/DUNICODE', '/D_UNICODE', '/D_WIN32_WINNT=0x0A00', '/DNTDDI_VERSION=0x0A00000B', '/I', $work
$libraries = 'd3d11.lib', 'dxgi.lib', 'dxguid.lib', 'd2d1.lib', 'dwrite.lib', 'dcomp.lib', 'dwmapi.lib', 'mfplat.lib', 'mfuuid.lib', 'wmcodecdspuuid.lib',
    'ole32.lib', 'oleaut32.lib', 'uuid.lib', 'user32.lib', 'gdi32.lib', 'shell32.lib', 'shlwapi.lib', 'advapi32.lib', 'avrt.lib', 'winmm.lib', 'pdh.lib',
    'version.lib', 'windowscodecs.lib', 'netapi32.lib', 'rstrtmgr.lib'

# The public SDK of NVIDIA FrameView comes with the NVIDIA App. Without it the statistics know a little less.
$view = "$env:ProgramFiles\NVIDIA Corporation\FrameViewSDK\SDK\Public_Release"
if (Test-Path "$view\FvSDK_x64.lib") {
    $common += '/external:W0', '/external:I', $view
    $libraries += "$view\FvSDK_x64.lib"
} else { Write-Warning 'NVIDIA FrameView SDK not found: no temperature and power of the processor, no voltage of the card.' }

# Compiles the sources that changed. A changed header rebuilds everything.
function Build-Objects([string]$folder, [string[]]$entries, [string[]]$extra) {
    New-Item -ItemType Directory -Force -Path $folder | Out-Null
    $sources = Get-ChildItem $PSScriptRoot -Filter *.cpp | Where-Object { $_.Name -notin 'main.cpp', 'view.cpp', 'tests.cpp' -or $_.Name -in $entries }
    $headers = @(Get-ChildItem $PSScriptRoot -Filter *.h) + @(Get-ChildItem $work -Filter *.h) + (Get-Item $PSCommandPath)
    $newest = ($headers | Measure-Object LastWriteTime -Maximum).Maximum
    $stale = $sources | Where-Object {
        $object = Get-Item "$folder\$($_.BaseName).obj" -ErrorAction SilentlyContinue
        !$object -or $object.LastWriteTime -lt $_.LastWriteTime -or $object.LastWriteTime -lt $newest
    }
    if ($stale) {
        & cl.exe @common @extra /c /MP "/Fo:$folder\" @($stale.FullName) | Where-Object { $_ -notmatch '^\w+\.cpp$' } | Out-Host
        if ($LASTEXITCODE) { throw 'Compilation failed' }
    }
    $sources | ForEach-Object { "$folder\$($_.BaseName).obj" }
}

if ($Test) {
    $objects = Build-Objects "$work\test" 'tests.cpp' @()
    & link.exe /nologo /INCREMENTAL:NO /SUBSYSTEM:CONSOLE "/OUT:$work\tests.exe" @objects @libraries /MANIFEST:EMBED "/MANIFESTINPUT:$PSScriptRoot\overlay.manifest"
    if ($LASTEXITCODE) { throw 'Link failed' }
    if ($Run -contains 'none') { exit 0 }
    # The driver allows only a few encoders at a time. The clips of "colors" are played by the second wave.
    # The later ones capture the real screen in real time, and one encoder manages about 320 pictures
    # of 2560x1440 a second for all of them.
    $waves = if ($Run) { , $Run } else {
        @('colors', 'sharp', 'enlarge', 'memory', 'tracks', 'sync 0', 'sync 1', 'sync 2', 'middle', 'crash', 'replay 0', 'replay 1', 'replay 2', 'length', 'counter', 'games', 'panel', 'nvidia', 'snip', 'clipboard', 'keys', 'statistics', 'desktop 3'),
        @('rate 0', 'rate 1', 'rate 2', 'modes 0', 'modes 1', 'modes 2'),
        @('clip-reader', 'clip-pictures 0', 'clip-pictures 1', 'clip-pictures 2', 'clip-pictures 3', 'clip-pictures 4', 'clip-exact', 'clip-playing 0', 'clip-playing 1', 'clip-trouble', 'explorer', 'view', 'sensors'),
        @('clip-parts 0', 'clip-parts 1', 'clip-parts 2', 'clip-parts 3', 'cut 0', 'cut 1', 'cut 2'),
        @('follow', 'start 120', 'shots', 'foreign'),
        @('start 60', 'app')
    }
    & "$root\checks.ps1" "$work\tests.exe" $waves
    exit $LASTEXITCODE
}
& rc.exe /nologo /fo "$work\overlay.res" "$PSScriptRoot\overlay.rc"
if ($LASTEXITCODE) { throw 'Resources failed' }
$objects = Build-Objects "$work\release" @('main.cpp', 'view.cpp') @('/GL')
$shared = $objects | Where-Object { $_ -notmatch '\\(main|view)\.obj$' }
& link.exe /nologo /LTCG /INCREMENTAL:NO /SUBSYSTEM:WINDOWS "/OUT:$root\bin\FrameOverlay.exe" "$work\release\main.obj" @shared @libraries /MANIFEST:NO "$work\overlay.res"
if ($LASTEXITCODE) { throw 'Link failed' }
# The player shows films with the same code. Out of a library, the linker takes only what is needed for that.
& lib.exe /nologo /LTCG "/OUT:$work\release\frame.lib" @shared
if (!$LASTEXITCODE) { & link.exe /nologo /LTCG /INCREMENTAL:NO /DLL "/OUT:$root\bin\FrameView.dll" "/IMPLIB:$work\release\FrameView.lib" "$work\release\view.obj" "$work\release\frame.lib" @libraries /MANIFEST:NO }
if ($LASTEXITCODE) { throw 'Link failed' }
