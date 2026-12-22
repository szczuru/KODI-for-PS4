# Kodi na PS4

**Baza wydania: `0.1.2`** (Kodi 22.0 RC2 Piers). Wersje pakietu są
niezależne od wersji Kodi; iteracje diagnostyczne są opisane w
`CHANGELOG.md`. Nic nie jest publikowane, dopóki nie przejdzie testów na
konsoli. Zobacz `VERSION`, `CHANGELOG.md` i `docs/STATUS.md`.

Ten fork nakłada na Kodi osobną serię poprawek dla PS4. Punktem odniesienia
w bliźniaczym projekcie PS4 jest commit `59ab555` (`0.1.6-alpha-1`) repozytorium
`washaka81/KODI-for-PS4`. Opis funkcji, różnic względem upstream, stanu
testów i sposobu zgłoszenia pull requesta znajduje się w
[`docs/UPSTREAM-DELTA.md`](docs/UPSTREAM-DELTA.md).

To natywny port Kodi na PlayStation 4. Jest budowany narzędziami OpenOrbis
i ma niewielką warstwę GLES2/EGL nad **sceGnm + sceVideoOut** (bez
Piglet/OpenGL).

Kod źródłowy Kodi **nie jest przechowywany w tym repozytorium**. Port jest
utrzymywany jako seria poprawek w `port/` i nakładany na czyste źródła Kodi;
`src/kodi` jest katalogiem roboczym, który można odtworzyć. Dzięki temu
zmiany pozostają blisko upstream i łatwiej je przeglądać.

## Stan projektu

Seria deweloperska jest budowana w GitHub Actions. Część opisanych niżej
wyników nie została jeszcze potwierdzona na PS4 Slim z firmware 9.00.
Dane runtime i logi znajdują się w `/data/kodi`.

Źródło płyty optycznej korzysta z systemowo udostępnionego systemu plików.
Źródło **USB (NTFS)** wykrywa partycje, do których Kodi ma dostęp przez API
urządzenia PS4, i otwiera NTFS przy użyciu przypiętej wersji biblioteki
NTFS-3G w trybie tylko do odczytu. Nie tworzy montowania systemowego w
katalogu takim jak `/mnt`. Szczegóły i ograniczenia są w
[`docs/UPSTREAM-DELTA.md`](docs/UPSTREAM-DELTA.md).

Aby przeglądać pendrive, otwórz **Wideo → Pliki → Dodaj źródło → Przeglądaj
→ USB (NTFS)**, a następnie wybierz partycję, np. `da1p1`. Możesz też dodać
ścieżkę Kodi `ntfs://usb/` jako źródło wideo. Pliki są otwierane tylko do
odczytu. Dodatek diagnostyczny `script.ps4.usbcheck` nie jest potrzebny do
przeglądania NTFS.

### Dekodowanie wideo w pakiecie deweloperskim

PS4 Slim z firmware 9.00 zwracała klatki z Videodec2 dla AVC 1080p oraz
HEVC Main i Main10 w 2160p. Odczyt gotowych klatek zajmował około 6 ms dla
UHD 8-bit i 10 ms dla Main10. Samo dekodowanie może nadal przekraczać
budżet czasu klatki, szczególnie przy materiale 60 kl./s o wysokim
bitrate. Dla obsługiwanych profili port prosi firmware o utworzenie
dekodera dla danego strumienia. Log potwierdza próbę wyboru; wpis
`Videodec2 first frame` potwierdza otrzymanie klatki. Szukaj też późniejszego
`hardware-fallback`. Nieobsługiwane wejścia i nieudane próby korzystają z
FFmpeg.

- H.264 Baseline, Main i High 8-bit do 1920×1088.
- HEVC Main 8-bit i Main10 10-bit do 4096×2160. Powierzchnia wideo jest
  konwertowana do 8-bit NV12. To nie włącza HDR ani wyjścia UHD.
- Dla powierzchni HEVC Main i Main10 o szerokości 3840 pikseli i wysokości
  1440–2160 pikseli podzielnej przez cztery używany jest odczyt o połowie
  rozmiaru. Strumienie Dolby Vision Profile 8 ze zwykłą warstwą HDR10 lub
  HLG mogą korzystać z tej ścieżki HEVC. Obsługa Dolby Vision i wyjście HDR
  pozostają niedostępne.
- Plik `/data/kodi/videodec2-full-uhd` pozwala porównać pełny odczyt
  powierzchni. Dla Main i Main10 o szerokości 3840 pikseli plik
  `/data/kodi/videodec2-serial` wyłącza potokowanie dwóch klatek. Przy
  otwieraniu dekodera szukaj `videodec2: memory`, a co 24 klatki
  `videodec2: timing`. Odczyt z pamięci podręcznej raportuje `wc=0`.
- Klatki większe niż limit tekstury shim, czyli 4096 pikseli, są dekodowane
  programowo i skalowane do 1920×1080 przed wysłaniem do tekstury. Gdy UHD
  HEVC nie nadąża, może pomijać niektóre klatki niebędące referencjami przed
  kalibracją FPS. Na ścieżce sprzętowej szukaj
  `videodec2: skipped non-reference pictures`.
- Samo poprawne zapytanie o pamięć nie potwierdza utworzenia dekodera przez
  firmware. Po błędzie `CreateDecoder` seria deweloperska ponawia próbę
  HEVC z szeregowym potokiem i mniejszym limitem referencji. W logu Kodi
  sprawdź `videodec2: retry HEVC configuration`. Te ponowienia trzeba
  jeszcze sprawdzić na konsoli z plikami, które wcześniej przechodziły na
  dekodowanie programowe. Odtwarzanie 8K w czasie rzeczywistym nie jest
  zakładane.
- Nie trzeba tworzyć pliku włączającego. Aby wymusić dekodowanie
  programowe, utwórz pusty `/data/kodi/videodec2-off`; dla jednego kodeka
  użyj `videodec2-h264-off` lub `videodec2-hevc-off` w tym samym katalogu.
  Po zmianie pliku otwórz wideo ponownie. Usuń plik, aby przywrócić
  automatyczny wybór.

Wyjście audio PS4 żąda od ActiveAE stereofonicznego PCM float 48 kHz.
Opróżniony port MAIN jest ponownie używany między strumieniami i zamykany
przy zwalnianiu silnika audio. Nieudane porty są odrzucane. W `kodi.log`
szukaj `reusing MAIN port`.

### Stan portu

- Kodi kompiluje się, linkuje i uruchamia na PS4.
- Interfejs Estuary renderuje się przez shim GNM/GLES; działają tekst,
  menu i kontroler.
- Obraz wykorzystuje sprzętowy dekoder H.264 (Videodec2) na płaszczyźnie
  wideo. Strumienie 854×480 (SD/BT.601) i 1080p są renderowane tą samą
  ścieżką obrazu YUV2RGB z szybkością około 59,9 kl./s. Przypadek SD/BT.601
  został sprawdzony od początku do końca.
- Dźwięk to stereofoniczny PCM przez `sceAudioOut`. Strumienie na żywo
  korzystają z zegara audio jako zegara głównego A/V i sprzężenia zwrotnego
  zegara. Start jest synchronizowany z dźwiękiem już wysłanym do odtwarzania;
  wcześniejsze wahania resamplera rzędu jednej sekundy zniknęły. Jest
  watchdog ponownego buforowania, ale test z celowym zatrzymaniem transmisji
  pozostaje do wykonania.
- Sieć działa. FFmpeg korzysta z natywnego transportu HTTP(S)
  `libSceHttp`/`libSceSsl` dla HLS, DASH, MP4 i MPEG-TS; Curl nadal używa
  OpenSSL dla M3U, logotypów, EPG i dodatków. Natywny klient jest akceptowany
  przez WAF serwera CDN transmisji na żywo; po odczycie manifestu OpenSSL i
  mbedTLS są resetowane. Przełączniki: `/data/kodi/native-http` lub
  `native-https`. Zobacz `docs/ARCHITECTURE.md`.
- Informacje systemowe odczytują rzeczywistą pamięć, użycie/częstotliwość/
  temperaturę CPU oraz pamięć masową przez `statvfs("/user")` (bez
  AppContent, którego wywołanie może powodować awarię).
- Przy pierwszym uruchomieniu tworzony jest profil sprzętu i telewizora:
  model, firmware, język, format daty i czasu, strefa czasowa, tryb HDMI,
  bezpieczny obszar ekranu, możliwości HDR10 i sieć. Kodi stosuje
  konsolową zmienną `TZ` i pasującą lokalizację.
- Dodatek `pvr.iptvsimple` 22.6.5 (PVR API 9.2.0) jest dołączony i działa
  z M3U/HLS/TS. Seria deweloperska (`--diag`) buduje również
  `inputstream.adaptive` 22.3.24 dla DASH/HLS. Widevine CDM i
  `inputstream.ffmpegdirect` nie są dostępne na PS4.
- Aplikacje PS4 można uruchamiać z Kodi wbudowaną funkcją
  `LaunchPS4App(titleId)` (`sceLncUtilLaunchApp`) lub dodatkiem
  `script.ps4.launcher`.
- Obsługa Pythona działa. CPython 3.14.6 jest kompilowany dla Orbis,
  statycznie linkowany z Kodi, a pakiet zawiera bibliotekę standardową.
  Działają usługi i wtyczki (inicjalizacja interpretera trwa około
  70–162 ms). Zobacz `docs/ARCHITECTURE.md`.
- Shim GLES jest budowany z `-O2 -march=btver2` i rutynami SSE/SSSE3/SSE4.1
  do wysyłania tekstur i UV czcionek. Jest mniejszy niż kompilacja `-O0`.
  Zobacz `docs/ARCHITECTURE.md`.

### 0.1.2-alpha1

Ta wersja alpha zbiera sprawdzone zmiany obrazu SD/BT.601:

- Kanał SD/BT.601 używa tego samego bazowego shadera YUV2RGB co kanały
  BT.709, macierzy YUV źródła i spakowanego FBO o szerokości 896 pikseli.
- Synchronizacja A/V transmisji na żywo opiera się na faktycznie
  odtwarzanym dźwięku i sprzężeniu zwrotnym zegara audio; watchdog po
  dłuższym zatrzymaniu opróżnia bufor i ponawia synchronizację startową.
- W lokalnym katalogu kalibracyjnym są statyczne wzorce 1080p/4K jasności,
  koloru i kontrastu. Ścieżka obrazu mierzy wartości z dokładnością ±2
  poziomów względem źródła.
- Do zrobienia: dokładna liniowa konwersja barw BT.601→BT.709, presja na
  pamięć `flex` przy obciążeniu 395 kanałami, wyjście 4K/HDR i pełna obsługa
  dodatków. Przeniesienie zmian z serii deweloperskiej do serii wydaniowej
  jest w toku; ta alpha jest budowana z serii deweloperskiej.

Pakiet PKG jest ogólny; przykładowe M3U i logotypy są danymi użytkownika i
nie są dołączane. Zobacz `docs/STATUS.md`, `docs/ARCHITECTURE.md`,
`docs/BUILD.md` i `CHANGELOG.md`.

## Dokumentacja

- Stan i znane ograniczenia: `docs/STATUS.md`
- Architektura i warstwy translatora: `docs/ARCHITECTURE.md`
- Budowanie i pakowanie: `docs/BUILD.md`
- Proces wydania: `docs/RELEASE.md`
- Zasady programowania: `docs/coding-rules.md`
- Standardy społeczności: `docs/COMMUNITY-STANDARDS.md`
- Prywatność: `PRIVACY.md`
- Proces portowania: `port/README.md`
- Różnice względem upstream i instrukcja PR: `docs/UPSTREAM-DELTA.md`
- Historia zmian: `CHANGELOG.md`

## Wymagania

- Linux (toolchain OpenOrbis działa pod Linuksem; na macOS/Windows użyj
  Dockera/WSL).
- Narzędzia hosta: `git`, `curl`, `tar`, `clang`, `cmake`, `make`, `ar`,
  `python3`, `pkg-config`, `glslc` i pliki developerskie PCRE2
  (`libpcre2-8`) używane przy budowaniu hostowego SWIG.
- `./build.sh --all` pobiera toolchain OpenOrbis, jeśli go brakuje, pobiera
  Kodi z commita wskazanego w `port/base.conf`, buduje SWIG i biblioteki
  docelowe, nakłada serię portu, kompiluje i pakuje aplikację.
- Aby użyć istniejącego toolchaina, ustaw `PS4SDK` lub `OO_PS4_TOOLCHAIN`.
- Do pakowania potrzebny jest `PkgTool.Core` z toolchaina OpenOrbis.
  `pkg_build` może wymagać OpenSSL 1.1; jeśli dystrybucja go nie zawiera,
  ustaw `LD_LIBRARY_PATH` na zgodną kopię.

## Szybki start

```bash
git clone -b codex/ps4-baseline https://github.com/szczuru/KODI-for-PS4.git
cd KODI-for-PS4

# Toolchain + Kodi + zależności + port + kompilacja + PKG.
# --diag buduje serię deweloperską 0.1.2-alpha1.
./build.sh --all --diag
```

Użyj `./build.sh --all` dla serii wydaniowej, a kolejnych uruchomień
`./build.sh` dla kompilacji przyrostowej. Pierwsze uruchomienie pobiera
toolchain (około 152 MB) i buduje zależności docelowe, więc trwa dłużej.

Pakiet PKG trafia do `dist/kodi-ps4-<wersja>.pkg`; skrypt wyświetla też
sumę SHA-256. Przed pakowaniem uruchamia kontrolę prywatności i nigdy nie
dołącza `userdata`, list M3U/EPG, logów, baz danych ani kluczy. Repozytorium
nie przechowuje gotowych plików binarnych.

### Systemy operacyjne

- **Linux:** natywnie (jedyna platforma obsługiwana przez toolchain
  OpenOrbis).
- **Windows:** użyj **WSL2** z Ubuntu. Natywny Git Bash nie uruchomi
  linuksowego toolchaina PS4.
- **macOS:** użyj Dockera z linuksowym obrazem zawierającym `clang`,
  `cmake`, `make`, `python3` i podłączony toolchain:
  ```bash
  export PS4SDK=/path/to/PS4Toolchain
  export KODI_PS4_DOCKER_IMAGE=your-linux-image
  ./build.sh
  ```
  Bez Dockera użyj maszyny wirtualnej z Linuksem.

### GitHub i wersje

`./build.sh --tag` tworzy lokalny tag `v<wersja>`. Publikowanie na GitHubie
odbywa się wyłącznie poleceniem `./build.sh --push --validated`, po
sprawdzeniu PKG na konsoli i przejrzeniu logów. Skrypt nie publikuje danych
użytkownika; zobacz `PRIVACY.md`.

## Układ portu

```text
port/base.conf   commit Kodi, na który nakładany jest port
port/patches/    uporządkowana seria poprawek (zwykłe diffy)
port/series      kolejność poprawek
port/overlay/    nowe pliki nieobjęte poprawkami
port/addons/     dodatki dołączane do pakietu, których nie ma w Kodi
scripts/         narzędzia budowania, pakowania i utrzymania portu
tools/gnm-engine shim GLES2/EGL i testowy silnik GNM
cmake/           pliki toolchaina PS4
```

`port/addons/script.ps4.launcher` jest kopiowany do pakietu przez
`scripts/package-port.sh`; `scripts/build-pvr-iptvsimple.sh` instaluje
`pvr.iptvsimple` wraz z całym katalogiem `resources/`.

## PVR / IPTV

`pvr.iptvsimple` jest budowany poza drzewem Kodi z przypiętego commita
(`f917044`, wersja 22.6.5). Pakiet zawiera dodatek i jego
`resources/instance-settings.xml`, więc w opcji **Konfiguruj** widoczne są
kategorie General, EPG, Channel logos, Timeshift i Advanced.

`scripts/build-pvr-iptvsimple.sh` buduje dodatek i instaluje go w drzewie
kompilacji Kodi; `scripts/package-port.sh` uruchamia go automatycznie.
Wymaga `pugixml` i docelowego `liblzma`, które buduje
`scripts/setup-m1-deps.sh`.

Włącz dodatek w **Ustawienia → PVR i telewizja → Klienci PVR**, a następnie
ustaw adres/ścieżkę M3U i opcjonalnie adres XMLTV EPG. Wewnętrzny odtwarzacz
FFmpeg obsługuje HLS/TS. Wersje deweloperskie zawierają natywny,
statycznie linkowany `inputstream.adaptive` dla DASH/HLS i ClearKey. Znajdziesz
go w **Dodatki → Moje dodatki → InputStream VideoPlayer → InputStream
Adaptive**. Odtwarzanie na konsoli wymaga dalszej weryfikacji; Widevine i
`inputstream.ffmpegdirect` nie są zaimplementowane.

## Dodatki Pythona

Kodi zawiera CPython; wtyczki Pythona nie są kompilowane do kodu natywnego.
`scripts/build-python-ps4.sh` kompiluje CPython 3.14.6 dla Orbis do
`/tmp/kodi-deps-ps4` (statyczna biblioteka `libpython`, nagłówki i biblioteka
standardowa), a `scripts/configure-kodi-ps4.sh` automatycznie włącza
`ENABLE_PYTHON=ON`, gdy wykryje te pliki. Biblioteka standardowa jest
pakowana do `system/python/lib/python3.14`; `XBPython` ustawia tam
`PYTHONHOME`.

Dołączone są `_ssl`, `_hashlib`, `_socket`, `_sqlite3`, `zlib`, `_lzma`,
`_decimal`, `pyexpat`, `_elementtree`, `hashlib` i standardowe moduły
napisane w czystym Pythonie. Brakujące moduły to m.in. `_ctypes` (libffi)
i `_uuid`. Zobacz `docs/ARCHITECTURE.md`.

Wbudowana funkcja `LaunchPS4App` działa bez Pythona; można przypisać ją do
przycisku albo wywołać z ulubionych/JSON-RPC.

Zainstalowane aplikacje pojawiają się w **Strona główna → Gry**, w sekcji
**Gry** oraz w **Dodatki → Moje dodatki → Dodatki programów → PS4 App
Launcher**. Wersje deweloperskie przy starcie skanują zainstalowane tytuły
i ich nazwy, a listę zapisują w `/data/kodi/ps4-installed-apps.json`. Aby
zmienić nazwę, dodaj wpis z `title_id` i `name` do
`special://userdata/ps4-apps.json`.

Podczas skanowania Kodi odczytuje `/user/appmeta/<TITLE_ID>/icon0.png`.
Skompresowane ikony pozostają w pamięci i omijają plikową pamięć podręczną
miniatur. Brakujące, za duże lub odrzucone ikony zastępuje domyślna grafika
gry. Po zainstalowaniu aplikacji lub zmianie jej ikony uruchom Kodi ponownie.

## Aktualizacja Kodi

```bash
./scripts/kodi-port.sh update origin/master
```

Polecenie sprawdza, czy seria poprawek pasuje do nowej bazy, i aktualizuje
`base.conf` tylko wtedy, gdy wszystkie poprawki można nałożyć. Przy
konfliktach pozostawia drzewo robocze do rozwiązania i wyświetla polecenie
`finalize`. Szczegóły: `port/README.md`.

## Społeczność

- Współtworzenie: `CONTRIBUTING.md`
- Kodeks postępowania: `CODE_OF_CONDUCT.md`
- Zasady bezpieczeństwa: `SECURITY.md`
- Prywatność i dane: `PRIVACY.md`
- Licencja i informacje o komponentach zewnętrznych: `LICENSE`, `NOTICE.md`
- Szablony zgłoszeń i pull requestów: `.github/`
- Stan standardów społeczności: `docs/COMMUNITY-STANDARDS.md`

## Licencja

Kodi jest objęte licencją GPL-2.0-or-later. To repozytorium jest
rozprowadzane na licencji GNU GPL v3.0; zobacz `LICENSE` i `NOTICE.md`.
Komponenty zewnętrzne w `tools/gnm-engine/shared/src/libs` i
`tools/liborbispkg` zachowują własne licencje. Wkład do repozytorium jest
przyjmowany na warunkach licencji repozytorium.
