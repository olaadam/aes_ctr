# CPU i MPI: budowanie oraz pomiary

Polecenia zakładają PowerShell uruchomiony w katalogu głównym projektu.
Ścieżki zapisano ze znakami `/`, które są obsługiwane przez PowerShell i CMake
także w Windows.

## Budowanie i testy CPU

Wymagane są CMake, kompilator C17 z OpenMP oraz OpenSSL 3.x.

```powershell
cmake -S . -B build -DC01_ENABLE_GPU=OFF -DC01_ENABLE_MPI=OFF
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## Benchmark jądra CPU

`bench_cpu.exe` mierzy szyfrowanie danych w pamięci, bez obsługi plików.
`bench_kernel.ps1` uruchamia go dla kolejnych rozmiarów i ustawień OpenMP,
a następnie zapisuje próbki i podsumowanie CSV.

```powershell
New-Item -ItemType Directory -Force results | Out-Null
./bench/bench_kernel.ps1 `
  -BenchCpu ./build/Release/bench_cpu.exe `
  -SizesBytes 1048576,4194304,16777216,67108864,268435456 `
  -ThreadCounts 1,2,4,8 -Runs 5 `
  -OutputCsv ./results/cpu_kernel_samples.csv `
  -SummaryCsv ./results/cpu_kernel_summary.csv
```

## Benchmark całego potoku CPU

`bench_pipeline_cpu.exe` mierzy odczyt, szyfrowanie i zapis. Używa tego samego
podwójnie buforowanego potoku co program `aesctr`: wątek odczytu napełnia
naprzemiennie dwa bufory wejściowe, podczas gdy główny wątek przetwarza i zapisuje
poprzednią porcję. Rozmiar bufora musi być co najmniej 16 bajtów; pojemność
porcji jest zaokrąglana w dół do wielokrotności bloku AES.

```powershell
New-Item -ItemType Directory -Force results | Out-Null
./bench/make_bench_inputs.ps1 -OutputDirectory ./data/bench
$inputs = Get-ChildItem ./data/bench/input_*.bin | ForEach-Object FullName
./bench/bench_cpu.ps1 `
  -BenchPipeline ./build/Release/bench_pipeline_cpu.exe `
  -InputFile $inputs `
  -Key 000102030405060708090a0b0c0d0e0f `
  -Counter 00000000000000000000000000000000 `
  -BufferBytes 65536,1048576,4194304 `
  -ThreadCounts 1,2,4,8 -Runs 5 `
  -RawCsv ./results/cpu_pipeline_samples.csv `
  -SummaryCsv ./results/cpu_pipeline_summary.csv
```

## Budowanie MPI

MPI wymaga implementacji MPI dla C oraz `mpiexec` (np. MS-MPI w Windows).

```powershell
cmake -S . -B build-mpi -DC01_ENABLE_GPU=OFF -DC01_ENABLE_MPI=ON
cmake --build build-mpi --config Release
```

Jeśli CMake nie wykrywa MS-MPI automatycznie, można podać standardowe ścieżki
instalacji jawnie:

```powershell
$mpiInclude = 'C:/Program Files (x86)/Microsoft SDKs/MPI/Include'
$mpiLibrary = 'C:/Program Files (x86)/Microsoft SDKs/MPI/Lib/x64/msmpi.lib'
$mpiExec = 'C:/Program Files/Microsoft MPI/Bin/mpiexec.exe'

cmake -S . -B build-mpi -G 'Visual Studio 17 2022' -A x64 `
  -DC01_ENABLE_GPU=OFF -DC01_ENABLE_MPI=ON `
  -DMPI_C_HEADER_DIR="$mpiInclude" `
  -DMPI_C_LIB_NAMES=msmpi `
  -DMPI_msmpi_LIBRARY="$mpiLibrary" `
  -DMPIEXEC_EXECUTABLE="$mpiExec"
cmake --build build-mpi --config Release
```

## Wspólny interfejs MPI i benchmark skalowania

MPI uruchamia się przez ten sam program `aesctr`, pod `mpiexec` i z opcją
`--mode mpi`. Rangi domyślnie używają wariantu serialnego; `--cpu-mode omp`
wybiera OpenMP wewnątrz każdej rangi.

```powershell
& 'C:/Program Files/Microsoft MPI/Bin/mpiexec.exe' -n 4 `
  ./build-mpi/Release/aesctr.exe input.bin encrypted.bin `
  --key 000102030405060708090a0b0c0d0e0f `
  --ctr 00000000000000000000000000000000 `
  --buf 1048576 --mode mpi
```

`bench_mpi.ps1` automatyzuje pomiary dla plików, liczby rang i wielkości
buforów. Skrypt uruchamia wspólny `aesctr.exe` przez `mpiexec`; właściwe pomiary
oraz statystyki wykonuje program MPI w C.

```powershell
New-Item -ItemType Directory -Force results | Out-Null
./bench/make_bench_inputs.ps1 -OutputDirectory ./data/bench
$inputs = Get-ChildItem ./data/bench/input_*.bin | ForEach-Object FullName
./bench/bench_mpi.ps1 `
  -Mpiexec 'C:/Program Files/Microsoft MPI/Bin/mpiexec.exe' `
  -Aesctr ./build-mpi/Release/aesctr.exe `
  -InputFile $inputs `
  -Key 000102030405060708090a0b0c0d0e0f `
  -Counter 00000000000000000000000000000000 `
  -Ranks 1,2,4 -BufferBytes 65536,1048576,4194304 `
  -Mode serial -Runs 5 `
  -RawCsv ./results/mpi_scaling_samples.csv `
  -SummaryCsv ./results/mpi_scaling_summary.csv
```

`-Mode omp` zamiast `-Mode serial` włącza OpenMP wewnątrz rang. Surowe przebiegi
trafiają do `mpi_scaling_samples.csv`, a statystyki do
`mpi_scaling_summary.csv`. Raportowany jest czas konfiguracji rozesłanej przez
MPI oraz czasy odczytu, szyfrowania i zapisu; dane są zapisywane pod globalnymi
offsetami, więc ich kolejność w pliku wyjściowym jest zachowana.
