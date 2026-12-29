# Builds bin\Frame.exe, the player, and what the folder of the overlay makes. With -Test it builds the console checks of
# the player instead and runs them. They show no windows and make no sound. -Run picks some of them, "none" only builds.
param([switch]$Test, [string[]]$Run)
Set-Location $PSScriptRoot
$compiler = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
$options = '/nologo', '/codepage:65001', '/platform:x64', '/optimize+'
$sources = 'Frame.cs', 'Edit.cs', 'View.cs', 'Film.cs', 'Export.cs', 'Cut.cs'
if ($Test) {
    # The checks of the overlay make clips for these.
    if (!(Test-Path deps\overlay\tests.exe)) { & overlay\build.ps1 -Test -Run none }
    & $compiler $options /target:exe /main:Tests /out:deps\FrameTests.exe $sources FrameTests.cs PlayTests.cs HandTests.cs SpeedTests.cs StressTests.cs
    if ($LASTEXITCODE) { exit 1 }
    if ($Run -contains 'none') { exit 0 }
    # The last two waves make up new films each time. A number that they print brings the same film again.
    $seed = Get-Random -Maximum 1000000
    $waves = if ($Run) { , $Run } else {
        @('film', 'parts'),
        @('save 0', 'save 1', 'save 2', 'save 3'),
        @('tints 0', 'tints 1', 'tints 2', 'tints 3'),
        @('direct 0', 'direct 1', 'direct 2'),
        @('play 0', 'play 1'),
        @('play 2', 'play 3'),
        @('play 4', 'paused'),
        @('whole 0', 'whole 1', 'mouse', 'drawn'),
        @('hand 0', 'hand 2', 'hand 3'),
        @('hand 1'),
        @("chance $seed 9", "chance $($seed + 1) 9", "clips $seed 4", "stroll $seed 5", "copies $seed 2", "copies $($seed + 1) 2"),
        @("vlc $seed 3", "vlc $($seed + 1) 3", "vlc $($seed + 2) 3", "vlc $($seed + 3) 3")
    }
    & .\checks.ps1 deps\FrameTests.exe $waves
    exit $LASTEXITCODE
}
& $compiler $options /target:winexe /win32icon:Frame.ico /out:bin\Frame.exe $sources
if ($LASTEXITCODE) { exit 1 }
& overlay\build.ps1
