# AES-128-CTR: część CPU, OpenMP i MPI

> **Szkic do sprawozdania.** Opisuje stan kodu w repozytorium i zawiera polecenia do zebrania wyników na komputerze. Pola oznaczone `[uzupełnić]` należy wypełnić danymi z plików CSV po uruchomieniu pomiarów. Nie wpisano tu niezweryfikowanych wyników.

## 1. Cel i zakres

Celem projektu jest porównanie szyfrowania plików AES w trybie CTR. W tej części opisano wariant sekwencyjny, równoległość OpenMP na jednym komputerze oraz podział pracy pomiędzy procesy MPI. Porównujemy czas samego szyfrowania danych w pamięci z czasem pełnego potoku plikowego, który obejmuje odczyt, obliczenia i zapis.

Program wykorzystuje AES-128, czyli klucz o długości 16 bajtów. Szyfrowanie i odszyfrowanie korzystają z tej samej operacji CTR. Program przyjmuje klucz i licznik początkowy jako 32 znaki szesnastkowe, a rozmiar bufora podaje się w bajtach. Ostatni fragment pliku może być krótszy niż 16 bajtów.

Ważna cecha trybu CTR jest taka, że liczniki kolejnych bloków można przetwarzać niezależnie. Dla każdej pozycji obliczany jest strumień klucza przez AES, a następnie łączony z danymi operacją XOR. Do szyfrowania i odszyfrowania używa się tego samego strumienia. CTR nie wykrywa zmian w zaszyfrowanym pliku, dlatego sam nie zapewnia kontroli integralności.

## 2. Zastosowane środowisko i biblioteka

Implementacja jest napisana w C17. Operację AES zapewnia OpenSSL EVP. Wariant serialny używa gotowego AES-128-CTR. To jest punkt odniesienia oparty na dojrzałej bibliotece; OpenSSL może korzystać z dostępnych instrukcji procesora, jeżeli są obsługiwane przez środowisko. Własnego AES, napisanego od podstaw lub z użyciem AES-NI, projekt obecnie nie zawiera.

Do budowania potrzebne są CMake, kompilator C z obsługą OpenMP oraz OpenSSL 3.x. Budowa wariantu MPI wymaga dodatkowo implementacji MPI dla C i programu `mpiexec`. Szczegóły konfiguracji MS-MPI w Windows opisano w `bench/CPU_MPI.md`.

**Konfiguracja użyta do pomiarów:**

- Procesor: `[uzupełnić]`
- Pamięć RAM: `[uzupełnić]`
- System operacyjny: `[uzupełnić]`
- Kompilator i wersja: `[uzupełnić]`
- OpenSSL i wersja: `[uzupełnić]`
- Implementacja MPI i wersja: `[uzupełnić, jeśli dotyczy]`

## 3. Wariant sekwencyjny

Wariant sekwencyjny przetwarza dane w jednym ciągu. W funkcji bibliotecznej EVP ustawiany jest algorytm AES-128-CTR, klucz i licznik początkowy. Dane mogą być przekazywane do OpenSSL w porcjach, a biblioteka prowadzi stan licznika między nimi.

Program plikowy odczytuje kolejną porcję, szyfruje ją, a następnie zapisuje do pliku wynikowego. Odszyfrowanie wykonuje się przez ponowne uruchomienie programu z tym samym kluczem i licznikiem, zamieniając plik wejściowy z wyjściowym. W ten sposób można sprawdzić, czy odzyskany plik jest identyczny z oryginałem.

Rozmiar bufora wpływa na wielkość pojedynczej porcji przekazywanej między plikiem i funkcją szyfrującą. Porcja jest zaokrąglana w dół do wielokrotności 16 bajtów; końcowy fragment może być niepełnym blokiem.

## 4. OpenMP

OpenMP rozdziela bloki szyfrowania pomiędzy wątki. Każdy wątek dostaje własny kontekst OpenSSL AES-ECB i oblicza strumień klucza dla przydzielonych liczników. Licznik bloku wyznacza się od wartości początkowej przez dodanie globalnego indeksu bloku. Dzięki temu wątki nie używają tego samego licznika.

Po zaszyfrowaniu licznika wynik AES jest łączony z odpowiadającymi mu bajtami wejścia przez XOR. Dla ostatniego niepełnego bloku modyfikowana jest tylko liczba bajtów pozostałych w pliku. Pętla bloków OpenMP używa statycznego podziału pracy.

Równoległość obliczeń jest oddzielona od obsługi pliku. CPU używa dwóch buforów wejściowych i osobnego bufora wyjściowego. Dedykowany wątek odczytu wypełnia kolejny bufor, podczas gdy główny wątek przetwarza poprzedni (serialnie lub OpenMP) i zapisuje wynik w kolejności pliku.

## 5. MPI

Program MPI dzieli cały plik na sąsiadujące zakresy pełnych bloków 16-bajtowych. Każda ranga wyznacza swój pierwszy globalny blok i oblicza odpowiadający mu licznik jako licznik początkowy plus numer bloku. Podział uwzględnia resztę, gdy liczba bloków nie dzieli się równo przez liczbę rang. Ostatni niepełny blok trafia na rangę przetwarzającą koniec pliku.

Dane nie są składane przez `MPI_Gatherv`. Rangi otwierają pliki przez MPI-IO, odczytują przydzielone fragmenty `MPI_File_read_at` i zapisują wynik pod tymi samymi offsetami przez `MPI_File_write_at`. Zachowuje to pierwotną kolejność bajtów bez gromadzenia całego wyniku na jednej randze. Przed zapisem program sprawdza, czy zakres liczników potrzebny dla całego pliku mieści się w 128 bitach.

Raportowany czas pełnego potoku obejmuje MPI-IO i obliczenia. Mierzony jest po rozesłaniu konfiguracji, więc czas `MPI_Bcast` jest podany osobno i nie wchodzi do czasu potoku. Odczyt, szyfrowanie i zapis są również mierzone oddzielnie. Czasy potoku i etapów są raportowane jako maksimum z rang. Dane wejściowe nie są wysyłane z jednej rangi: każda ranga odczytuje swój fragment przez MPI-IO.

## 6. Testy poprawności

W teście jednostkowym wykorzystano opublikowany wektor AES-128-CTR z NIST SP 800-38A. Wynik szyfrowania porównywany jest bajt po bajcie z wartością oczekiwaną, a następnie sprawdzane jest odzyskanie tekstu jawnego.

Testy CPU obejmują również pusty plik/bufor, obsługę niepełnego bloku, przekroczenie zakresu licznika oraz zgodność wyniku OpenMP z wariantem serialnym. Test OpenMP sprawdza także odszyfrowanie w miejscu i porównuje wynik z danymi wejściowymi.

Wykonane wcześniej próby plikowe obejmowały rozmiary 0, 1, 15, 16, 17, 31, 32, 33 i 4099 bajtów dla serial/OpenMP oraz rozmiary 0, 17 i 4099 bajtów dla MPI przy 1 i 4 rangach. Sprawdzano zgodność pliku po odszyfrowaniu; próbowano również odrzucenia przepełnionego licznika MPI. Automatyczny test CTest obejmuje wektor NIST, przypadki brzegowe funkcji i porównanie OpenMP z serialnym. Próby MPI były ręcznymi testami programu, a nie osobnym testem CTest.

Komendę automatycznego testu można ponownie uruchomić po zbudowaniu:

```powershell
ctest --test-dir build -C Release --output-on-failure
```

Po zmianach CTest przechodzi w konfiguracji CPU (1/1) i MPI (1/1). Dodatkowo
sprawdzono round-trip pliku 4099 B z buforem 32 B: serial, OpenMP oraz wspólny
interfejs MPI uruchomiony z czterema rangami; odzyskane pliki były identyczne
bajt po bajcie z wejściem.

## 7. Pomiary i sposób zebrania wyników

### 7.1. Budowanie

Polecenia poniżej zakładają uruchomienie Developer PowerShell for Visual Studio w katalogu głównym repozytorium. OpenSSL musi być widoczny dla CMake. Jeśli nie jest, należy użyć konfiguracji vcpkg albo wskazać katalog instalacji OpenSSL zgodnie z `bench/CPU_MPI.md`.

```powershell
cmake -S . -B build -DC01_ENABLE_GPU=OFF -DC01_ENABLE_MPI=OFF
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Wariant MPI buduje się osobno. Jeśli MS-MPI nie jest automatycznie wykrywany, użyj ścieżek do własnej instalacji zgodnie z instrukcją w `bench/CPU_MPI.md`.

```powershell
cmake -S . -B build-mpi -DC01_ENABLE_GPU=OFF -DC01_ENABLE_MPI=ON
cmake --build build-mpi --config Release
```

### 7.2. Samo szyfrowanie w pamięci: serial i OpenMP

Benchmark pomiarowy jest napisany w C (`bench/bench_cpu.c`); `bench/bench_kernel.ps1` służy wyłącznie do uruchomienia pięciu rozmiarów i zebrania jego CSV. Dla każdej wielkości C wykonuje pięć właściwych pomiarów; pierwsze wywołanie jest rozgrzewkowe i nie jest liczone. Surowy CSV zawiera osobny wiersz dla każdego pomiaru, a drugi CSV podsumowuje medianę, średnią i odchylenie standardowe. Ustawienia w przykładzie dają 25 próbek dla serialu oraz 25 dla każdego testowanego ustawienia liczby wątków OpenMP.

```powershell
New-Item -ItemType Directory -Force results | Out-Null
.\bench\bench_kernel.ps1 `
  -BenchCpu .\build\Release\bench_cpu.exe `
  -SizesBytes 1048576,4194304,16777216,67108864,268435456 `
  -ThreadCounts 1,2,4,8 -Runs 5 `
  -OutputCsv .\results\cpu_kernel_samples.csv `
  -SummaryCsv .\results\cpu_kernel_summary.csv
```

Wyniki surowe: `results/cpu_kernel_samples.csv`; podsumowanie: `results/cpu_kernel_summary.csv`. Zawierają rozmiar danych, tryb, liczbę wątków, numer pomiaru, czas i GB/s. W przykładzie każdy rozmiar ma pięć powtórzeń. Można ograniczyć lub zmienić listę `-ThreadCounts`, jeśli komputer ma mniej rdzeni.

Wykonano pięć pomiarów dla każdego rozmiaru. Pierwsze wywołanie było rozgrzewkowe i zostało pominięte. Poniżej podano mediany przepustowości; komplet pięciu czasów dla każdej pozycji znajduje się w CSV.

| Dane | Serial, 1 wątek [GB/s] | OpenMP, 8 wątków [GB/s] |
|---:|---:|---:|
| 1 MiB | 7,277 | 0,750 |
| 4 MiB | 8,598 | 2,467 |
| 16 MiB | 6,957 | 2,560 |
| 64 MiB | 5,990 | 3,060 |
| 256 MiB | 6,615 | 2,468 |

W tych pomiarach wariant serialny miał wyższą przepustowość niż OpenMP z ośmioma wątkami. Wariant OpenMP poprawiał się przy większej liczbie wątków, ale nie pokonał serialnego. Surowe czasy, mediany, średnie i odchylenia standardowe są w `results/cpu_kernel_samples.csv` i `results/cpu_kernel_summary.csv`.

### 7.3. Cały potok plikowy CPU i wpływ bufora

Skrypt `bench/make_bench_inputs.ps1` przygotowuje pięć plików wejściowych o rozmiarach 1, 4, 16, 64 i 256 MiB, zapisując rzeczywiste dane zamiast tworzyć pliki rzadkie. Benchmark potoku jest napisany w C (`bench/bench_pipeline_cpu.c`); `bench/bench_cpu.ps1` jest tylko wygodnym launcherem przekazującym parametry. C mierzy odczyt, szyfrowanie i zapis, zachowuje każdy przebieg w surowym CSV i oblicza medianę, średnią oraz odchylenie standardowe. Pięć plików razy pięć powtórzeń daje 25 próbek dla każdej kombinacji trybu, liczby wątków i bufora. Wyjście benchmarku zawiera rozmiar danych, nie ścieżkę pliku.

Najpierw utwórz zestaw plików, a potem przekaż je do pomiaru. Dla powtarzalnego porównania serial i OpenMP używane są te same dane wejściowe.

```powershell
New-Item -ItemType Directory -Force results | Out-Null
.\bench\make_bench_inputs.ps1 -OutputDirectory .\data\bench
$inputs = Get-ChildItem .\data\bench\input_*.bin | ForEach-Object FullName
.\bench\bench_cpu.ps1 `
  -BenchPipeline .\build\Release\bench_pipeline_cpu.exe `
  -InputFile $inputs `
  -Key 000102030405060708090a0b0c0d0e0f `
  -Counter 00000000000000000000000000000000 `
  -BufferBytes 65536,1048576,4194304 `
  -ThreadCounts 1,2,4,8 -Runs 5 `
  -RawCsv .\results\cpu_pipeline_samples.csv `
  -SummaryCsv .\results\cpu_pipeline_summary.csv
```

Wyniki surowe: `results/cpu_pipeline_samples.csv`; podsumowanie: `results/cpu_pipeline_summary.csv`. Program C wykonuje rozgrzewkę przed pięcioma mierzonymi przebiegami. Dla każdej kombinacji trybu, liczby wątków i bufora jest 25 wyników (pięć rozmiarów pliku razy pięć powtórzeń). CSV podaje rozmiar w bajtach, bez lokalizacji pliku.

Uwaga: zapisane CSV i poniższa tabela pochodzą z wcześniejszej wersji synchronicznej. Po dodaniu podwójnego buforowania trzeba ponownie wykonać pomiary przed wykorzystaniem tych liczb w końcowym raporcie.

Wyniki dla bufora 1 MiB:

| Plik | Serial, mediana [s] | Serial [GB/s] | OpenMP, 4 wątki: mediana [s] | OpenMP [GB/s] |
|---:|---:|---:|---:|---:|
| 1 MiB | 0,0018 | 0,572 | 0,0018 | 0,571 |
| 4 MiB | 0,0048 | 0,881 | 0,0069 | 0,612 |
| 16 MiB | 0,0135 | 1,244 | 0,0257 | 0,652 |
| 64 MiB | 0,0490 | 1,368 | 0,0921 | 0,729 |
| 256 MiB | 0,1990 | 1,349 | 0,4543 | 0,591 |

W tym potoku serial był szybszy od OpenMP z czterema wątkami dla większości rozmiarów. Wynik obejmuje odczyt, obliczenia i zapis, a powtarzane odczyty mogą korzystać z pamięci podręcznej systemu.

### 7.4. MPI i skalowanie

Program MPI jest uruchamiany przez wspólny interfejs `aesctr` pod `mpiexec` z `--mode mpi`; opcjonalne `--cpu-mode omp` wybiera OpenMP wewnątrz rang. Program wykonuje powtórzenia, mierzy czasy i oblicza statystyki. `bench/bench_mpi.ps1` uruchamia go dla kolejnych rozmiarów plików, rang i buforów.

```powershell
New-Item -ItemType Directory -Force results | Out-Null
.\bench\make_bench_inputs.ps1 -OutputDirectory .\data\bench
$inputs = Get-ChildItem .\data\bench\input_*.bin | ForEach-Object FullName
.\bench\bench_mpi.ps1 `
  -Mpiexec 'C:\Program Files\Microsoft MPI\Bin\mpiexec.exe' `
  -Aesctr .\build-mpi\Release\aesctr.exe `
  -InputFile $inputs `
  -Key 000102030405060708090a0b0c0d0e0f `
  -Counter 00000000000000000000000000000000 `
  -Ranks 1,2,4 -BufferBytes 65536,1048576,4194304 `
  -Mode serial -Runs 5 `
  -RawCsv .\results\mpi_scaling_samples.csv `
  -SummaryCsv .\results\mpi_scaling_summary.csv
```

Jeżeli `mpiexec.exe` znajduje się w innej lokalizacji, popraw argument `-Mpiexec`. Wyniki: `results/mpi_scaling_samples.csv` i `results/mpi_scaling_summary.csv`. C wykonuje jeden przebieg rozgrzewkowy i pomija go w statystykach. Dla każdej kombinacji pliku, liczby rang i bufora jest 25 mierzonych powtórzeń. CSV podaje rozmiar w bajtach, bez ścieżek. `-Mode omp` dodatkowo włącza OpenMP wewnątrz rang i stanowi osobną konfigurację.

Wyniki dla bufora 1 MiB:

| Plik | Mediana 1 ranga [s] | Mediana 4 rang [s] | 1 ranga [GB/s] | 4 rangi [GB/s] |
|---:|---:|---:|---:|---:|
| 1 MiB | 0,0098 | 0,0140 | 0,107 | 0,075 |
| 4 MiB | 0,0201 | 0,0216 | 0,208 | 0,194 |
| 16 MiB | 0,0323 | 0,0373 | 0,520 | 0,449 |
| 64 MiB | 0,1003 | 0,0779 | 0,669 | 0,861 |
| 256 MiB | 0,3872 | 0,4448 | 0,693 | 0,603 |

Większa liczba rang nie przyspieszyła każdego testu. Czasy etapów MPI-IO, szyfrowania i zapisu oraz koszt rozesłania konfiguracji znajdują się w CSV; czas `MPI_Bcast` jest raportowany oddzielnie od potoku.

### 7.5. Dodatkowe sprawdzenie pliku po szyfrowaniu

Poniższe polecenia tworzą zaszyfrowany plik, odszyfrowują go i porównują wejście z odzyskanymi danymi. `Compare-Object` nie wypisze różnic, jeśli pliki są identyczne; warunek zakończy się błędem w razie różnicy.

```powershell
$key = '000102030405060708090a0b0c0d0e0f'
$ctr = '00000000000000000000000000000000'
.\build\Release\aesctr.exe .\results\cpu-pipeline-1m.bin .\results\cipher.bin --key $key --ctr $ctr --buf 1048576 --mode omp
.\build\Release\aesctr.exe .\results\cipher.bin .\results\recovered.bin --key $key --ctr $ctr --buf 1048576 --mode omp
if ((Get-FileHash .\results\cpu-pipeline-1m.bin).Hash -ne (Get-FileHash .\results\recovered.bin).Hash) { throw 'Plik po odszyfrowaniu różni się od oryginału' }
```

## 8. Interpretacja wyników

Wynik samego szyfrowania w pamięci pokazuje koszt operacji kryptograficznej bez plikowego wejścia i wyjścia. Wynik całego potoku obejmuje także dysk oraz koszt wywołań programu. Te wartości odpowiadają więc na różne pytania i należy pokazywać je osobno.

Przy małej liczbie danych uruchomienie dodatkowych wątków lub rang może nie przyspieszyć pracy, ponieważ dochodzi koszt ich uruchomienia i synchronizacji. Przy większych plikach wynik może zależeć od przepustowości dysku, bufora i liczby wątków/rang. Wnioski należy oprzeć na zebranych CSV, podając rozmiar pliku i konfigurację.

**Wnioski z własnych pomiarów:** `[uzupełnić po zebraniu CSV: wpływ wątków, rang i bufora; porównać kernel z całym potokiem]`.

## 9. Zarys części GPU

Część GPU wykorzystuje OpenCL i osobne jądro AES-128-CTR. Praca dzieli się na bloki licznika, a pomiary obejmują czas jądra oraz transfer danych do i z urządzenia. Benchmark pozwala badać różne wielkości partii. Szczegóły implementacji, testów i dostępnych wyników należy opisać w oddzielnej części raportu na podstawie `bench/GPU_OPENCL.md`. W niniejszym szkicu nie rozwijamy jeszcze tej części.

## 10. Ograniczenia i stan realizacji

- Dostępny jest wariant CPU oparty na OpenSSL EVP oraz wariant OpenMP; nie ma własnego AES.
- Plikowy potok CPU używa dwóch buforów i nakłada odczyt kolejnej porcji na przetwarzanie oraz zapis poprzedniej.
- MPI dzieli pracę przez zakresy bloków i MPI-IO z globalnymi offsetami. Nie używa `MPI_Scatterv`/`MPI_Gatherv`.
- Benchmarki zapisują surowe przebiegi oraz medianę, średnią i odchylenie standardowe w plikach podsumowania.
- Program sprawdza przepełnienie zakresu liczników w ramach przetwarzanego pliku. Użytkownik nadal odpowiada za to, aby nie użyć ponownie tego samego klucza i nakładającego się zakresu licznika w osobnych szyfrowaniach.
- Tryb CTR zapewnia poufność, ale nie wykrywa modyfikacji danych.
