param(
    [Parameter(Mandatory = $true)][string]$Mpiexec,
    [Parameter(Mandatory = $true)][string]$Aesctr,
    [Parameter(Mandatory = $true)][string[]]$InputFile,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{32}$')][string]$Key,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{32}$')][string]$Counter,
    [int[]]$Ranks = @(1, 2, 4, 8),
    [ValidateRange(16, 2147483647)][int[]]$BufferBytes = @(65536, 1048576, 4194304),
    [ValidateSet('serial', 'omp')][string]$Mode = 'serial',
    [ValidateRange(1, 100)][int]$Runs = 5,
    [Parameter(Mandatory = $true)][string]$RawCsv,
    [Parameter(Mandatory = $true)][string]$SummaryCsv
)

# The MPI program performs timing, repetition, and statistics in C. This script
# only sweeps input files, rank counts, and buffer sizes.
$launcher = (Resolve-Path -LiteralPath $Mpiexec).Path
$exe = (Resolve-Path -LiteralPath $Aesctr).Path
foreach ($csv in @($RawCsv, $SummaryCsv)) {
    $parent = Split-Path -Parent $csv
    if ($parent) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
    Set-Content -LiteralPath $csv -Value '' -NoNewline
}
$tempOutput = Join-Path ([IO.Path]::GetTempPath()) ("aesctr-mpi-bench-{0}.bin" -f [guid]::NewGuid())

try {
    foreach ($file in $InputFile) {
        $source = (Resolve-Path -LiteralPath $file).Path
        $fileBytes = (Get-Item -LiteralPath $source).Length
        foreach ($rankCount in $Ranks) {
            if ($rankCount -lt 1) { throw "Rank count must be positive" }
            foreach ($buffer in $BufferBytes) {
                if (($buffer -band 15) -ne 0) { throw "Buffer size $buffer must be divisible by 16" }
                Write-Output ("Benchmark: {0} bytes, {1} ranks, {2}-byte buffer" -f $fileBytes, $rankCount, $buffer)
                & $launcher -n $rankCount $exe $source $tempOutput `
                    --key $Key --ctr $Counter --buf $buffer --mode mpi --cpu-mode $Mode `
                    --runs $Runs --raw-csv $RawCsv --summary-csv $SummaryCsv
                if ($LASTEXITCODE -ne 0) { throw "MPI benchmark failed for $fileBytes bytes and $rankCount ranks (exit $LASTEXITCODE)" }
            }
        }
    }
}
finally {
    Remove-Item -LiteralPath $tempOutput -Force -ErrorAction SilentlyContinue
}
