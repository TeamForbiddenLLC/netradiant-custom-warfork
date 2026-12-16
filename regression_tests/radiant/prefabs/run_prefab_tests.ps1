param(
    [Parameter(Mandatory=$true)][string]$RadiantExe,
    [Parameter(Mandatory=$true)][string]$HostMapDir
)

# Runs the developer prefab self-test (-prefabtest <report> <host.map>) against
# every host_*.map in HostMapDir. Each report must end with "SUMMARY 0 failures".
$failed = 0
Get-ChildItem -Path $HostMapDir -Filter 'host_*.map' | ForEach-Object {
    $map = $_.FullName
    $report = Join-Path $HostMapDir ("report_" + $_.BaseName + ".txt")
    Remove-Item $report -ErrorAction SilentlyContinue
    Remove-Item "$report.roundtrip.map" -ErrorAction SilentlyContinue
    $p = Start-Process -FilePath $RadiantExe -ArgumentList @('-prefabtest', $report, $map) -PassThru -Wait
    $summary = Get-Content $report -ErrorAction SilentlyContinue | Select-Object -Last 1
    if ($p.ExitCode -ne 0 -or $summary -ne 'SUMMARY 0 failures') {
        Write-Host "FAIL $($_.Name) exit=$($p.ExitCode) last=$summary"
        $failed++
    } else {
        Write-Host "PASS $($_.Name)"
    }
}

if ($failed -ne 0) { exit 1 }
