# Komplet pomiarów GPU (i CPU dla porównania) do raportu.
# Uruchomienie z katalogu projektu, po zbudowaniu z -DC01_ENABLE_GPU=ON:
#   .\bench\run_gpu_all.ps1
# Próbny, szybki przebieg (bez testu GPU, małe dane):
#   .\bench\run_gpu_all.ps1 -Quick
param(
    [string]$BuildDir,
    [int]$Runs = 5,
    [int]$ColdStarts = 10,
    [string]$OutDir,
    [switch]$Quick
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $root 'build\Release' }
$bin = (Resolve-Path $BuildDir).Path
if (-not $OutDir) {
    $suffix = if ($Quick) { '_proba' } else { '' }
    $OutDir = Join-Path $root ("results\gpu_{0}{1}" -f (Get-Date -Format 'yyyy-MM-dd_HHmm'), $suffix)
}
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$data = Join-Path $root 'data\bench'
$key = '000102030405060708090a0b0c0d0e0f'
$ctr = '00000000000000000000000000000000'
$buffers = '65536,1048576,4194304,16777216,67108864'
$memMiB = 256
if ($Quick) { $Runs = 1; $ColdStarts = 2; $buffers = '65536,4194304'; $memMiB = 16 }

function Invoke-Native([string]$Name, [string]$Exe, [string[]]$Arguments, [string]$LogFile) {
    Write-Host ""
    Write-Host "=== $Name" -ForegroundColor Cyan
    $start = Get-Date
    if ($LogFile) { & $Exe @Arguments | Tee-Object -FilePath (Join-Path $OutDir $LogFile) | Out-Host }
    else { & $Exe @Arguments | Out-Host }
    if ($LASTEXITCODE -ne 0) { throw "$Name zakonczone kodem $LASTEXITCODE" }
    Write-Host ("    ({0:N0} s)" -f ((Get-Date) - $start).TotalSeconds)
}

function New-InputFile([string]$Path, [long]$Bytes) {
    if ((Test-Path $Path) -and (Get-Item $Path).Length -eq $Bytes) { return }
    $block = [byte[]]::new(1MB)
    for ($i = 0; $i -lt $block.Length; $i++) { $block[$i] = [byte](($i * 31 + 7) -band 0xff) }
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Create, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try {
        for ($left = $Bytes; $left -gt 0; $left -= $block.Length) { $stream.Write($block, 0, [int][math]::Min($block.Length, $left)) }
    } finally { $stream.Dispose() }
}

$total = Get-Date

$cpu = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name.Trim()
$ram = [math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB, 1)
$os = Get-CimInstance Win32_OperatingSystem
$gpus = Get-CimInstance Win32_VideoController | ForEach-Object { "$($_.Name) (sterownik $($_.DriverVersion))" }
$plan = ((powercfg /getactivescheme) -join ' ') -replace '^.*:\s*', ''
$battery = Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue
$ac = if (-not $battery) { 'brak baterii' } elseif ($battery.BatteryStatus -eq 2) { 'tak' } else { 'NIE (praca na baterii)' }
$apps = Get-Process | Where-Object { $_.MainWindowTitle -and $_.ProcessName -notin @('powershell', 'pwsh', 'WindowsTerminal', 'explorer') } |
    ForEach-Object { $_.ProcessName } | Sort-Object -Unique
$system = @(
    "Data:            $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
    "Commit:          $(git -C $root rev-parse --short HEAD)"
    "Procesor:        $cpu"
    "RAM:             $ram GB"
    "GPU:             $($gpus -join '; ')"
    "System:          $($os.Caption) $($os.Version)"
    "Plan zasilania:  $plan"
    "Zasilacz:        $ac"
    "Otwarte okna:    $(if ($apps) { $apps -join ', ' } else { 'brak' })"
    "Powtorzenia:     $Runs (+1 rozgrzewka), zimne starty: $ColdStarts, bufory: $buffers"
    "Pliki testowe:   w pamieci podrecznej systemu (rozgrzewka przed kazda seria)"
)
$system | Set-Content -Encoding utf8 (Join-Path $OutDir 'system.txt')
$system | Out-Host
if ($ac -like 'NIE*') { Write-Warning 'Laptop pracuje na baterii - wyniki beda zanizone.' }
if ($apps) { Write-Warning "Otwarte aplikacje: $($apps -join ', ')" }

Invoke-Native 'Test CPU (wektory)' (Join-Path $bin 'test_ctr.exe') @() 'test_ctr.txt'
if (-not $Quick) { Invoke-Native 'Test GPU T1-T7 (ok. 2-3 min)' (Join-Path $bin 'test_gpu.exe') @() 'test_gpu.txt' }

Write-Host ""
Write-Host "=== Pliki testowe w $data" -ForegroundColor Cyan
& (Join-Path $root 'bench\make_bench_inputs.ps1') -OutputDirectory $data | Out-Host
$files = @(Get-ChildItem (Join-Path $data 'input_*MiB.bin') | Sort-Object Length | ForEach-Object FullName)
if ($Quick) { $files = @($files | Select-Object -First 2) }
$gpuFiles = $files
if (-not $Quick) {
    $big = Join-Path $data 'input_1GiB.bin'
    New-InputFile $big 1GB
    $gpuFiles = $files + $big
}

Invoke-Native "Jadro GPU i wielkosc partii ($memMiB MiB w pamieci)" (Join-Path $bin 'bench_gpu.exe') `
    @("$memMiB", "$Runs", (Join-Path $OutDir 'gpu_kernel_batches.csv')) 'gpu_kernel_batches.txt'
Invoke-Native "Diagnostyka transferow ($memMiB MiB)" (Join-Path $bin 'bench_transfer.exe') `
    @("$memMiB", "$Runs", (Join-Path $OutDir 'gpu_transfer.csv')) 'gpu_transfer.txt'

Write-Host ""
Write-Host "=== Zimny start OpenCL ($ColdStarts osobnych procesow)" -ForegroundColor Cyan
$tmpRaw = Join-Path $OutDir 'tmp_raw.csv'; $tmpSum = Join-Path $OutDir 'tmp_sum.csv'
$cold = for ($i = 1; $i -le $ColdStarts; $i++) {
    & (Join-Path $bin 'bench_pipeline_gpu.exe') $tmpRaw $tmpSum 1 16 | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "zimny start $i zakonczony kodem $LASTEXITCODE" }
    $row = Import-Csv $tmpSum | Where-Object Mode -eq 'opencl-start-cold'
    [pscustomobject]@{ Run = $i; Seconds = [double]$row.MedianSeconds }
}
Remove-Item $tmpRaw, $tmpSum
$cold | Export-Csv -NoTypeInformation -Encoding utf8 (Join-Path $OutDir 'gpu_start_cold.csv')
$sorted = @($cold.Seconds | Sort-Object)
$med = if ($sorted.Count % 2) { $sorted[[int]($sorted.Count / 2)] } else { ($sorted[$sorted.Count / 2 - 1] + $sorted[$sorted.Count / 2]) / 2 }
Write-Host ("    mediana: {0:N3} s (min {1:N3}, max {2:N3})" -f $med, $sorted[0], $sorted[-1])

Invoke-Native 'Caly potok GPU (copy, zerocopy)' (Join-Path $bin 'bench_pipeline_gpu.exe') `
    (@((Join-Path $OutDir 'gpu_pipeline_samples.csv'), (Join-Path $OutDir 'gpu_pipeline_summary.csv'), "$Runs", $buffers) + $gpuFiles) `
    'gpu_pipeline.txt'

$cpuArgs = @()
foreach ($f in $files) { $cpuArgs += '--input', $f }
$cpuArgs += '--key', $key, '--ctr', $ctr, '--buffers', $buffers, '--threads', '1,2,4,8', '--runs', "$Runs",
    '--raw', (Join-Path $OutDir 'cpu_pipeline_samples.csv'), '--summary', (Join-Path $OutDir 'cpu_pipeline_summary.csv')
Invoke-Native 'Caly potok CPU dla porownania (serial, OpenMP)' (Join-Path $bin 'bench_pipeline_cpu.exe') $cpuArgs 'cpu_pipeline.txt'

Write-Host ""
Write-Host ("Gotowe w {0:N1} min. Wyniki: {1}" -f ((Get-Date) - $total).TotalMinutes, $OutDir) -ForegroundColor Green
