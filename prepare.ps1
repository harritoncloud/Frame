$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force -Path deps,bin | Out-Null
function Get-FramePackage($path, $url, $digest) {
    if (!(Test-Path -LiteralPath $path)) {
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $path
    }
    if ((Get-FileHash -LiteralPath $path).Hash -ne $digest) {
        throw "Unexpected SHA-256 for $path"
    }
}
Get-FramePackage deps/vlc.zip https://api.nuget.org/v3-flatcontainer/videolan.libvlc.windows/3.0.21/videolan.libvlc.windows.3.0.21.nupkg 814AC28DE8AB1544E98816388858FBF1FEADD386928742885728959B43C1B0AB
Get-FramePackage deps/ff.zip https://www.gyan.dev/ffmpeg/builds/packages/ffmpeg-9.1-essentials_build.zip B9BBBB3ACECE000CBEEC994F856649354E52C773807841E78908374B24D658FD
Get-FramePackage deps/VLC-LGPL.txt https://raw.githubusercontent.com/videolan/vlc/3.0.x/COPYING.LIB DC626520DCD53A22F727AF3EE42C770E56C97A64FE3ADB063799D8AB032FE551
tar.exe -xf deps/vlc.zip -C bin --strip-components 2 build/x64
if ($LASTEXITCODE) { throw 'LibVLC extraction failed' }
tar.exe -xf deps/ff.zip -C deps ffmpeg-9.1-essentials_build/LICENSE
if ($LASTEXITCODE) { throw 'FFmpeg license extraction failed' }
tar.exe -xf deps/ff.zip -C bin --strip-components 2 ffmpeg-9.1-essentials_build/bin/ffmpeg.exe ffmpeg-9.1-essentials_build/bin/ffprobe.exe
if ($LASTEXITCODE) { throw 'FFmpeg extraction failed' }
