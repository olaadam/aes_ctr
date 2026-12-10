param(
    [Parameter(Mandatory = $true)][string]$BenchPipeline,
    [Parameter(Mandatory = $true)][string[]]$InputFile,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{32}$')][string]$Key,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{32}$')][string]$Counter,
    [ValidateRange(16, 2147483647)][int[]]$BufferBytes = @(4096, 65536, 262144, 1048576, 4194304),
    [ValidateRange(1, 1024)][int[]]$ThreadCounts = @(1, 2, 4, 8),
    [ValidateRange(1, 100)][int]$Runs = 5,
    [Parameter(Mandatory = $true)][string]$RawCsv,
    [Parameter(Mandatory = $true)][string]$SummaryCsv
)

# This is only a command-line convenience wrapper. Timing and statistics are in C.
$exe = (Resolve-Path -LiteralPath $BenchPipeline).Path
$arguments = @()
foreach ($file in $InputFile) { $arguments += @('--input', (Resolve-Path -LiteralPath $file).Path) }
$arguments += @(
    '--key', $Key,
    '--ctr', $Counter,
    '--buffers', ($BufferBytes -join ','),
    '--threads', ($ThreadCounts -join ','),
    '--runs', [string]$Runs,
    '--raw', $RawCsv,
    '--summary', $SummaryCsv
)
& $exe @arguments
exit $LASTEXITCODE
