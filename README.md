# Frame

A fullscreen video player and photo viewer for Windows x64. Open a recording, drag the trim handles, and export a clip without switching apps.

**[Download Frame for Windows](https://github.com/harritoncloud/Frame/releases/latest/download/Frame-Setup.msi)**

The offline installer includes LibVLC, FFmpeg and FFprobe. It adds Frame to Start and Open with. You can also choose a desktop shortcut. Your default apps stay unchanged.

## Editing

Select the pencil to pause and edit. Drag either end of the timeline to select the clip. Click the codec button to cycle through H.264, HEVC and AV1. Frame tries NVIDIA NVENC first and falls back to software encoding.

| Preset | Output |
| --- | --- |
| Quality | Source frame rate and resolution, with padding for odd dimensions |
| Balanced | 1920 × 1080 at 60 fps, with padding to preserve aspect ratio |
| Discord | MP4 under 10 MB, with audio when available. Very long clips may need a shorter selection. |

**Fast trim** copies video when the selection aligns with keyframes and the output duration checks out. Otherwise Frame encodes the selection. Audio is encoded as AAC.

Open photos including WebP, HEIC, HEIF and AVIF, rotate them, then save a PNG or JPEG copy.

## Shortcuts

| Key | Action |
| --- | --- |
| Ctrl + O | Open a file |
| Space | Play or pause |
| Left / Right | Seek five seconds |
| F11 | Toggle fullscreen |
| Esc | Leave the editor or fullscreen |

## Build on Windows

Use 64-bit Windows PowerShell with .NET Framework 4.8 and tar.exe. Run these scripts from the project directory.

```powershell
.\prepare.ps1
.\build.ps1
.\build-setup.ps1
```

The outputs are `bin\Frame.exe` and `Frame-Setup.msi`. Keep the player with its runtime files. The installer uses WiX 3.14.1.

## Components

- [VideoLAN.LibVLC.Windows 3.0.21](https://www.nuget.org/packages/VideoLAN.LibVLC.Windows/3.0.21) · LGPL 2.1 or later
- [FFmpeg and FFprobe](https://ffmpeg.org/download.html) · [Gyan essentials build](https://www.gyan.dev/ffmpeg/builds/) · GPL 3 or later
