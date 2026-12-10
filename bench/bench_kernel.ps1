param(
    [Parameter(Mandatory = $true)][string]$BenchCpu,
    [long[]]$SizesBytes = @([long](1MB), [long](4MB), [long](16MB), [long](64MB), [long](256MB)),
    [ValidateRange(1, 1024)][int[]]$ThreadCounts = @(1, 2, 4, 8),
    [ValidateRange(1, 100)][int]$Runs = 5,
    [Parameter(Mandatory = $true)][string]$OutputCsv,
    [Parameter(Mandatory = $true)][string]$SummaryCsv
)

# The C benchmark measures samples and calculates statistics. This wrapper only
# combines its CSV records for several sizes and thread settings.
$exe = (Resolve-Path -LiteralPath $BenchCpu).Path
$tempCsv = Join-Path ([IO.Path]::GetTempPath()) ("aesctr-kernel-{0}.csv" -f [guid]::NewGuid())
$oldThreadCount = $env:OMP_NUM_THREADS
$rawResults = @()
$summaryResults = @()

try {
    foreach ($bytes in $SizesBytes) {
        if ($bytes -le 0) { throw "Size must be positive: $bytes" }
        foreach ($mode in @('serial', 'openmp')) {
            $threadsToRun = if ($mode -eq 'serial') { @(1) } else { $ThreadCounts }
            foreach ($threads in $threadsToRun) {
                $env:OMP_NUM_THREADS = [string]$threads
                & $exe $bytes $Runs $tempCsv | Out-Null
                if ($LASTEXITCODE -ne 0) { throw "C benchmark failed for $mode, $bytes bytes, $threads threads" }
                $rows = Import-Csv -LiteralPath $tempCsv | Where-Object { $_.mode -eq $mode }
                foreach ($row in $rows) {
                    if ($row.record -eq 'sample') {
                        $rawResults += [pscustomobject]@{
                            Record = $row.record; Run = $row.run; Mode = $row.mode
                            Threads = $row.threads; SizeBytes = $row.bytes
                            Seconds = $row.seconds; ThroughputGBps = $row.gb_per_second
                        }
                    } elseif ($row.record -eq 'summary') {
                        $summaryResults += [pscustomobject]@{
                            Mode = $row.mode; Threads = $row.threads; SizeBytes = $row.bytes
                            Samples = $Runs; MedianSeconds = $row.median_seconds
                            MeanSeconds = $row.mean_seconds; StdDevSeconds = $row.stddev_seconds
                            MedianThroughputGBps = $row.gb_per_second
                        }
                    }
                }
            }
        }
    }
    $rawResults | Export-Csv -LiteralPath $OutputCsv -NoTypeInformation -Encoding utf8
    $summaryResults | Export-Csv -LiteralPath $SummaryCsv -NoTypeInformation -Encoding utf8
}
finally {
    $env:OMP_NUM_THREADS = $oldThreadCount
    Remove-Item -LiteralPath $tempCsv -Force -ErrorAction SilentlyContinue
}
