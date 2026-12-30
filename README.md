# Frame

Records games, keeps the last minutes ready to save, and plays and cuts the clips. For Windows x64.

**[Download Frame for Windows](https://github.com/harritoncloud/Frame/releases/latest/download/Frame-Setup.msi)**

The offline installer includes LibVLC and FFmpeg. It adds Frame and Frame Overlay to Start, and Frame to Open with. You can also choose a desktop shortcut. Your default apps stay unchanged.

## Overlay

Press Alt + Z in a game or on the desktop. The overlay starts with Windows and waits in the notification area. Its menu has five pages:

- **Capture** starts a recording and saves a replay. The microphone and the sound of the computer are switched here.
- **Gallery** shows your clips and screenshots and plays them.
- **In-game interface** chooses what the statistics show, where they are and which messages appear.
- **NVIDIA** has the basic settings of the graphics driver. It is there if you have an NVIDIA card.
- **Settings** hold the bit rate, the resolution and the codec, the keys, the folder, and the color and size of the menu.

The menu opens where you closed it. A gear opens the details of a setting. Drag the bottom right corner of the menu to make it larger or smaller.

What it does:

- **Recording** in H.264, HEVC or AV1, encoded by the graphics card. The default is H.264 at 120 fps and the resolution of the monitor. You can type any other number of FPS that the monitor and the card keep up with, and choose a resolution from 720p to 4K and 8K. H.264 ends at 4K. A picture that is larger than the monitor is enlarged, and YouTube gives such a video more quality. Set the bit rate with a slider. With CBR every second gets the same share, so a minute at 60 Mbit/s is always 450 MB. ABR keeps the rate on average and gives fast scenes more of it. VBR makes smaller files when little moves. Video stores color at half the resolution, and that smears thin red and blue lines. Frame makes up for it, so they stay crisp. AV1 costs a game more FPS than the other two. If the computer crashes, the file keeps everything but about the last second.
- **Instant replay** keeps the last 3 minutes in memory and writes nothing to the disk until you save them. Switch it on in the menu. It then runs in games and on the desktop. The frame rate of clips is always constant, so video editors take them as they are. At 1440p and the default bit rate it takes up to 1.35 GB of RAM, less while little moves. A shorter replay takes less.
- **Sound** of the computer and of your microphone, mixed on the first track and separate on the next two.
- **Statistics** in games and on the desktop. FPS with 1% and 0.1% lows, frame time and a graph. Load, temperature, clock, power, voltage, fan and memory of the graphics card. Load, temperature, clock and power of the processor. RAM. Show them as a column, side by side, in one line or as a bar along the edge of the screen, with a graph of the size and kind you like. The line and the bar can also show the name and the time.
- **Scissors** freeze the screen and cut out a rectangle, any shape, a window or everything. The piece is in the clipboard at once. You can draw on it with a pen, a marker and an eraser, or save it. A delay gives you time to open a menu first.
- **NVIDIA settings** without opening NVIDIA's own panel. Display: resolution, refresh rate, scaling and G-SYNC of the monitor on which the menu is open. Color: brightness, contrast, gamma, vibrance and hue. 3D, for all games: low latency, an FPS limit, V-Sync, power, textures and the shader cache. These are the settings of the driver itself, so they also hold while Frame is closed, and NVIDIA's panel shows the same values. A new resolution goes back after 15 seconds unless you keep it. A game notices a 3D setting when it starts.
- **Clips and screenshots** go to `Videos\Frame`, with a folder for each game. Explorer shows a picture for each clip, also for HEVC and AV1, which Windows cannot open by itself.

| Key | Action |
| --- | --- |
| Alt + Z | Open or close the menu |
| Alt + F9 | Start or stop a recording |
| Alt + F10 | Save the instant replay |
| Alt + Shift + F10 | Turn instant replay on or off |
| Alt + F1 | Take a screenshot |
| Alt + F2 | Open or close the scissors |
| Alt + R | Show or hide statistics |

You can change every key in the settings. NVIDIA App uses the same ones, so turn its overlay off or choose others.

A key that is in use elsewhere turns red. If Windows holds it, such as Win + Shift + S, a lock appears beside it. Click the lock to use the key in Frame. Explorer restarts once, and Windows gives up every key with Win and that letter. In this example Win + S no longer opens the search, but Win + Q still does. If you choose another key later, Windows gets its own back the next time you sign in.

You need Windows 10 version 2004 or later. Recording and instant replay need an NVIDIA graphics card. Screenshots, the scissors and the player work with any card. Run games borderless or in a window, otherwise the menu cannot appear on top of them.

### Clips in the menu

Click a clip in the gallery and it plays there. The arrows on both sides switch to the next or previous clip. The graphics card decodes H.264, HEVC and AV1. The microphone symbol leaves your voice out. The symbol with the scissors opens the clip in the player, ready to be cut.

| Key | Action |
| --- | --- |
| Space or a click | Play or pause |
| Left / Right | Seek five seconds |
| Page Up / Page Down | Previous or next clip |
| Up / Down or the mouse wheel | Volume |
| M | Mute |
| F or a double click | Full screen |
| Backspace | Back to the gallery |

### Scissors

| Key | Action |
| --- | --- |
| Enter or Ctrl + C | Copy and close |
| Ctrl + S | Save next to the screenshots |
| Ctrl + Shift + S | Save as |
| Ctrl + Z / Ctrl + Y | Undo or redo |
| Ctrl + N | New picture of the screen |
| Shift while drawing | Straight line |
| Right mouse button | Choose another area |
| Esc | Close |

Whatever you have drawn is in the clipboard when the scissors close. Drag the edges of a piece to change its size. A piece of any shape is transparent around it.

### Where the statistics come from

If the NVIDIA App is installed, Frame uses the FrameView service that comes with it. The service reports the frames of games, the temperature and power of the processor and the voltage of the card. It runs together with a driver of NVIDIA, and only while the statistics are shown. You do not need administrator rights for it.

The service passes on the frames only once a second, so the FPS is about two seconds behind. Windows reports them at once, but only with a permission. Press **Faster FPS** on the In-game interface page and confirm with administrator rights. You do this once.

Without the NVIDIA App the temperature and power of the processor and the voltage of the card are missing, and the button is called **Allow in games**. Without the permission, and on the desktop, Frame then counts the pictures that reach the monitor, so the FPS cannot exceed the refresh rate.

Frame itself reads the picture of the monitor from Windows. It puts nothing into games and installs no driver.

Screenshots and recordings show the menu and the statistics, and recordings also show the notifications. You can hide each of them in the settings. The recording icon never appears there.

## Player and editor

Frame plays videos and photos from Explorer in full screen. The arrows on both sides switch to the next or previous file in the folder. A clip with a separate microphone track plays and exports with or without your voice.

An NVIDIA graphics card plays MP4 and MOV files with H.264, HEVC and AV1. LibVLC plays all others, and on computers without such a card it plays everything. When you pause in the editor, you always see exactly the picture at the mark. FFmpeg reads it from your file while LibVLC plays. With an NVIDIA card, and for MPEG streams such as TS on every computer, a temporary copy is made in the background so that this goes faster. It is deleted when you open another file or close the player. Your own file is what gets cut.

### Cutting

The symbol with the scissors opens the editor. In there the scissors cut the video at the white mark, also while it plays. Cut wherever something begins or ends. The cross below a piece takes it out, and the plus in a gap brings back what is missing there. The pieces that are left follow each other without a transition. Drag the ends of a piece to change them. The mouse wheel over the line moves the mark by one picture.

| Key | Action |
| --- | --- |
| E | Open the editor |
| S | Cut at the mark |
| Delete | Take the piece out |
| I / O | The piece begins or ends here |
| Left / Right or the mouse wheel over the line | One picture, with Shift one second |
| Up / Down | Previous or next cut |
| Home / End | First or last picture |
| Ctrl + Z / Ctrl + Y | Undo or redo |
| Ctrl + S | Save |
| Esc | Stop the saving, or leave the editor |

| Quality | Output |
| --- | --- |
| Original | Frame rate and resolution of the video, with padding for odd dimensions |
| 8K (YouTube) | Enlarged to 8K and a little crisper, with what YouTube's compression is going to take away added beforehand. YouTube uses its better encoder for videos that come in 8K, so more detail is left, in its 1440p version, too. The file gets 240 Mbit/s. Needs an NVIDIA graphics card |
| 1080p 60 FPS | 1920 × 1080, with padding to preserve the aspect ratio |
| 10 MB (Discord) | MP4 under 10 MB, with audio when available. Very long clips may need a shorter selection |

With **Auto** the video keeps its quality. Clips that Frame has recorded can be cut at any picture in about a second. Only what lies between a cut and the next key frame, less than a second, is encoded again. All other videos are encoded by NVIDIA NVENC, or by the processor if there is no such card. With CBR, ABR and VBR you choose the bit rate yourself. Audio is encoded as AAC.

### Photos and keys

Open photos including WebP, HEIC, HEIF and AVIF, rotate them, then save a PNG or JPEG copy.

| Key | Action |
| --- | --- |
| Ctrl + O | Open a file |
| Space | Play or pause |
| Left / Right | Seek five seconds |
| Page Up / Page Down | Previous or next file |
| Up / Down or the mouse wheel | Volume |
| F11 or a double click | Full screen |
| Esc | Leave the editor or full screen |

## Build on Windows

Use 64-bit Windows PowerShell with .NET Framework 4.8, tar.exe, and Visual Studio Build Tools with the C++ workload. Run these scripts from the project directory.

```powershell
.\prepare.ps1
.\build.ps1
.\build-setup.ps1
```

The outputs are `bin\Frame.exe`, `bin\FrameOverlay.exe`, `bin\FrameView.dll` and `Frame-Setup.msi`. Keep the programs with their runtime files. The installer uses WiX 3.14.1.

The FrameView SDK is taken from the folder of the NVIDIA App. Without it the overlay is built without the values that come from there.

`overlay\build.ps1 -Test` builds and runs the console checks of the overlay, `build.ps1 -Test` those of the player. They need the graphics card and FFprobe, which is not part of the installer. Those of the overlay record the screen for a few seconds. `icon.ps1` draws `Frame.ico`.

## Components

- [VideoLAN.LibVLC.Windows 3.0.21](https://www.nuget.org/packages/VideoLAN.LibVLC.Windows/3.0.21) · LGPL 2.1 or later
- [FFmpeg](https://ffmpeg.org/download.html) · [Gyan essentials build](https://www.gyan.dev/ffmpeg/builds/) · GPL 3 or later
- [NVIDIA FrameView SDK](https://www.nvidia.com/en-us/geforce/technologies/frameview/), linked into the overlay · NVIDIA SDK license
- [NVAPI](https://github.com/NVIDIA/nvapi), the interface of the graphics driver. NVIDIA does not document all of it. The rest is known from [NVIDIA Profile Inspector](https://github.com/Orbmu2k/nvidiaProfileInspector), [GsyncStatusTrayToggle](https://github.com/Fr0stX76/GsyncStatusTrayToggle) and [ChromaSwitch](https://github.com/Miffyyyyy/ChromaSwitch). Frame uses none of their code
- Four headers from [nv-codec-headers](https://github.com/FFmpeg/nv-codec-headers) 12.1.14.0 for the encoder and decoder of the graphics driver, used for building · MIT

Frame is not affiliated with or endorsed by NVIDIA.
