# Runs console checks in waves, those of one wave side by side. Ends with the number of those that found a fault.
param([string]$Program, [object[]]$Waves)
$bad = 0
foreach ($wave in $Waves) {
    $running = foreach ($part in $wave) {
        $info = New-Object Diagnostics.ProcessStartInfo $Program, $part
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.RedirectStandardOutput = $true
        $info.StandardOutputEncoding = [Text.Encoding]::UTF8
        $process = [Diagnostics.Process]::Start($info)
        [pscustomobject]@{ Process = $process; Output = $process.StandardOutput.ReadToEndAsync() }
    }
    foreach ($item in $running) {
        $item.Process.WaitForExit()
        $item.Output.Result.TrimEnd()
        if ($item.Process.ExitCode) { $bad++ }
    }
}
exit $bad
