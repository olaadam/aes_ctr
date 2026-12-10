# AES-128-CTR: CPU, MPI i OpenCL

Projekt szyfruje i odszyfrowuje pliki algorytmem AES-128-CTR. Zawiera wariant
serialny oparty na OpenSSL EVP, równoległy wariant OpenMP oraz opcjonalne backendy
MPI i OpenCL.

CTR zapewnia poufność, ale nie wykrywa modyfikacji danych. Dla każdego szyfrowania
tym samym kluczem trzeba użyć unikalnego licznika początkowego. Przykładowe klucze
i liczniki w poleceniach służą wyłącznie do testów.

## Wymagania

- CMake 3.16 lub nowszy
- kompilator C17 z obsługą OpenMP
- OpenSSL 3.x z biblioteką Crypto
- opcjonalnie: implementacja MPI dla C i `mpiexec`
- opcjonalnie: OpenCL SDK i urządzenie obsługujące OpenCL

W Windows użyj Developer PowerShell dla Visual Studio z workloadem **Desktop
development with C++**. Jeśli CMake nie znajdzie OpenSSL lub MPI, zobacz instrukcje
w `bench/CPU_MPI.md`.

## Budowanie CPU

```powershell
cmake -S . -B build -DC01_ENABLE_GPU=OFF -DC01_ENABLE_MPI=OFF
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Testy sprawdzają wektor NIST AES-CTR, niepełny blok, granicę licznika oraz
zgodność OpenMP z wariantem serialnym.

## Szyfrowanie pliku

Program przyjmuje plik wejściowy, plik wyjściowy, 16-bajtowy klucz AES-128,
16-bajtowy licznik w postaci hex, rozmiar bufora w bajtach i tryb `serial`,
`omp` lub `gpu` (po włączeniu OpenCL). W trybach CPU używa dwóch buforów
wejściowych: wątek odczytuje następną porcję, gdy główny wątek przetwarza i
zapisuje poprzednią.

```powershell
build\Release\aesctr.exe input.bin encrypted.bin `
  --key 000102030405060708090a0b0c0d0e0f `
  --ctr 00000000000000000000000000000000 `
  --buf 1048576 --mode omp
```

Odszyfrowanie używa tej samej operacji z tym samym kluczem i licznikiem,
zamieniając pliki wejściowy i wyjściowy:

```powershell
build\Release\aesctr.exe encrypted.bin recovered.bin `
  --key 000102030405060708090a0b0c0d0e0f `
  --ctr 00000000000000000000000000000000 `
  --buf 1048576 --mode omp
```

## Pomiary CPU i MPI

`bench_cpu.exe` mierzy serialne i OpenMP szyfrowanie bufora w pamięci.
`bench_pipeline_cpu.exe` mierzy cały potok plikowy w C dla różnych wejść,
rozmiarów bufora i liczb wątków; `bench/bench_cpu.ps1` tylko przekazuje
konfigurację programu. Szczegółowe polecenia są w
[`bench/CPU_MPI.md`](bench/CPU_MPI.md).

MPI jest opcjonalne (`-DC01_ENABLE_MPI=ON`). Wspólny program `aesctr` uruchamia
się przez `mpiexec`, wybierając `--mode mpi`; rangi dzielą bloki pliku, liczą
liczniki od globalnego indeksu i zapisują dane na pierwotnych offsetach. Tryb
obliczeń wewnątrz rang domyślnie jest serialny; można wybrać OpenMP przez
`--cpu-mode omp`:

```powershell
mpiexec -n 4 .\build-mpi\Release\aesctr.exe input.bin encrypted.bin `
  --key 000102030405060708090a0b0c0d0e0f `
  --ctr 00000000000000000000000000000000 `
  --buf 1048576 --mode mpi
```

`aesctr_mpi.exe` pozostaje zgodnym wstecznie aliasem. Do pomiarów skalowania
służy `bench/bench_mpi.ps1`.

## OpenCL

OpenCL jest domyślnie wyłączone. Włącz je przez `-DC01_ENABLE_GPU=ON`.
Backend GPU ma osobny benchmark i testy; instrukcje oraz dotychczasowe wyniki są
w [`bench/GPU_OPENCL.md`](bench/GPU_OPENCL.md).

## Układ projektu

- `include/` — publiczne interfejsy
- `src/crypto/` — OpenSSL EVP i OpenMP
- `src/cli/` — program do plików dla CPU
- `src/mpi/` — program plikowy MPI
- `src/backends/` — jądro i backend OpenCL
- `tests/` — testy CPU i GPU
- `bench/` — programy, skrypty i instrukcje pomiarów
- `results/` — zapisane wyniki benchmarków; lokalne pliki testowe są ignorowane przez Git
