$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$tools = 'deps\wix314\tools'
if (!(Test-Path "$tools\light.exe")) {
    Invoke-WebRequest -UseBasicParsing https://api.nuget.org/v3-flatcontainer/wix/3.14.1/wix.3.14.1.nupkg -OutFile deps/wix314.zip
    if ((Get-FileHash deps/wix314.zip).Hash -ne '15D50463C73DCE31FBEA5440AC33AF47E92D54D4188166D207E9E39577B8FE0F') { throw 'WiX checksum mismatch' }
    Expand-Archive deps/wix314.zip deps/wix314 -Force
}
$ns = 'http://schemas.microsoft.com/wix/2006/wi'
$refs = [Text.StringBuilder]::new()
$hash = [Security.Cryptography.SHA256]::Create()
function Get-FrameId([string]$name) {
    $bytes = $hash.ComputeHash([Text.Encoding]::UTF8.GetBytes("FrameSetup/$name"))
    [Guid]::new([byte[]]$bytes[0..15])
}
# What a player of files on this computer has no use for: the network, discs, sending, making files, scripts.
$unused = 'plugins\\(access_output|stream_out|mux|services_discovery|lua|visualization|video_splitter|keystore|meta_engine|stream_extractor)(\\|$)',
    'plugins\\access\\(?!lib(filesystem|idummy|access_concat)_)', 'plugins\\misc\\(?!libxml_)', 'plugins\\codec\\lib(aom|x26410b|twolame|fluidsynth|zvbi|vpx)_', 'plugins\\demux\\lib(gme|demux_chromecast|adaptive)_',
    'plugins\\spu\\lib(remoteosd|rss)_', 'plugins\\text_renderer\\libsapi_', 'plugins\\video_output\\lib(caca|flaschen)_', 'plugins\\plugins\.dat$', '\.txt$' -join '|'
function Write-FrameDirectory([string]$relative) {
    $guid = Get-FrameId $relative
    $id = 'C' + $guid.ToString('N')
    [void]$refs.AppendLine("<ComponentRef Id='$id'/>")
    "<Component Id='$id' Guid='$guid'><RegistryValue Root='HKCU' Key='Software\Frame\Files' Name='$id' Type='integer' Value='1' KeyPath='yes'/>"
    $files = Get-ChildItem -LiteralPath "bin\$relative" -File | Where-Object { "$relative\$($_.Name)" -notmatch $unused }
    if (!$relative) {
        $files = foreach ($name in 'Frame.exe','FrameOverlay.exe','FrameView.dll','ffmpeg.exe','libvlc.dll','libvlccore.dll') { Get-Item "bin\$name" }
        $files += Get-Item deps/VLC-LGPL.txt,deps/ffmpeg-9.1-essentials_build/LICENSE
    }
    foreach ($file in $files) {
        $fid = 'F' + (Get-FrameId "$relative/$($file.Name)").ToString('N')
        if ($file.Name -eq 'Frame.exe') { $fid = 'FrameExe' }
        if ($file.Name -eq 'FrameOverlay.exe') { $fid = 'OverlayExe' }
        $src = [Security.SecurityElement]::Escape($file.FullName)
        "<File Id='$fid' Source='$src'/>"
    }
    "<RemoveFolder Id='Remove$id' On='uninstall'/>"
    '</Component>'
    foreach ($dir in Get-ChildItem -LiteralPath "bin\$relative" -Directory) {
        if (!$relative -and $dir.Name -notin 'plugins','hrtfs') { continue }
        $child = $dir.FullName.Substring($PSScriptRoot.Length+5)
        if ($child -match $unused) { continue }
        $did = 'D' + (Get-FrameId $child).ToString('N')
        if ($child -eq 'plugins') { $did = 'PluginsDir' }
        "<Directory Id='$did' Name='$($dir.Name)'>"
        Write-FrameDirectory $child
        '</Directory>'
    }
}
$payload = Write-FrameDirectory ''
$formats = foreach ($ext in 'mp4 mov webm mkv avi m4v wmv ts jpg jpeg png bmp tif tiff gif heic heif webp avif'.Split(' ')) {
    "<RegistryValue Key='SupportedTypes' Name='.$ext' Type='string' Value=''/>"
}
foreach ($key in 'formats','payload','refs') {
    $content = (Get-Variable -Name $key -ValueOnly) -join "`n"
    Set-Content "deps/$key.wxi" "<Include xmlns='$ns'>$content</Include>" -Encoding UTF8
}
& "$tools\candle.exe" -nologo -arch x64 -out deps\Setup.wixobj Setup.wxs
if ($LASTEXITCODE) { throw 'Compilation failed' }
& "$tools\light.exe" -nologo -sice:ICE61 -sice:ICE91 -ext WixUIExtension -cultures:en-us -spdb -out Frame-Setup.msi deps\Setup.wixobj
if ($LASTEXITCODE) { throw 'Link failed' }

