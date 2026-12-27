Set-Location $PSScriptRoot
$compiler = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $compiler /nologo /codepage:65001 /target:winexe /platform:x64 /optimize+ /win32icon:Frame.ico /out:bin\Frame.exe Frame.cs
if ($LASTEXITCODE) { exit 1 }
& overlay\build.ps1
