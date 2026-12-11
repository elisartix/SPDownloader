# SPDownloader

Консольный загрузчик игровых пакетов Silver Palace (launch-server).

Умеет сам проходить цепочку:

1. `POST /api/v2/launch/getGameDataV7` по протоколу LYS (ECDH P-256 + AES-256-GCM);
2. скачивать и расшифровывать `zip_manifest_*_encrypt.json` (AES-192-CBC);
3. скачивать чанки с докачкой через HTTP Range и проверкой MD5;
4. по желанию склеивать чанки в один zip и распаковывать через 7-Zip.

Работает с CDN напрямую: в текущей конфигурации `openCdnAuth=false`, поэтому
подписанные URL не нужны — достаточно `Range`-запроса к `sppkgprod`.

## Сборка

Нужны CMake ≥ 3.20 и MSVC (Visual Studio 2022 Build Tools) + Windows SDK.

```powershell
# из папки SPDownloader
.\build.ps1
# либо вручную
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Готовый бинарник: `build\Release\SPDownloader.exe`.

## Интерактивный режим

Запустите `SPDownloader.exe` без аргументов в Windows Terminal или PowerShell.
Откроется полноэкранный терминальный интерфейс с каталогом сборок, действиями,
настройками и журналом. Во время загрузки видны прогресс, скорость и ETA.

```powershell
.\build\Release\SPDownloader.exe
```

| Клавиши | Действие |
|---|---|
| `←` / `→` или `Tab` / `Shift+Tab` | Переключить вкладку |
| `↑` / `↓`, `Enter` | Выбрать строку и выполнить действие |
| `P` / `D` / `V` / `M` / `X` | Информация, загрузка, проверка MD5, сборка ZIP, распаковка |
| `Esc` / `Ctrl+C` | Остановить загрузку, сохранив сегменты для докачки |
| `F2`, `I` / `B` | Фильтр каталога, импорт JSON в архив или в тестовые сборки |
| `O` / `F` | Изменить папку выбранной сборки или открыть её в Проводнике |
| `Q` | Выйти |

TUI использует каталог и папки из `%LOCALAPPDATA%\SPDownloader\settings.ini`.
Чтобы выбрать другой каталог настроек, запустите `SPDownloader.exe menu --data-dir <dir>`.
Для разового запуска с JSON используйте `SPDownloader.exe menu --manifest <file> --out <dir>`.
Укажите `--cdn-base <url>`, если архивный манифест содержит относительные ссылки и использует другой CDN.

Команды с аргументами работают в обычном CLI. `SPDownloader-cli.exe` остаётся совместимым именем для скриптов.

## Каналы и версии

| ID | Канал | Пакет по данным API на 11 декабря 2026 |
|---|---|---|
| `official` | Global | 1.0.0.0, 42 чанка, 41,66 ГиБ |
| `epic` | Epic Games | 1.0.0.0, 6 чанков, 5,91 ГиБ |
| `he` | HE / XQ | Экспериментальный канал, может требовать авторизацию |

API выдаёт один текущий полный пакет на канал. `--base-version` передаёт версию установленного клиента для определения стратегии обновления. Проверенные запросы с `0.0.0.0` и `1.0.0.0` вернули одинаковый манифест внутри каждого канала.

Выбирайте Global или Epic Games на вкладке «Сборки». При проверке канала загрузчик сохраняет снимок манифеста и его CDN. `F2` переключает фильтры, включая «Архив», где можно выбрать конкретный снимок. `I` импортирует ранее сохранённый JSON. Скачивание старой сборки возможно, пока её чанки доступны на CDN.

```powershell
SPDownloader.exe versions
SPDownloader.exe info --edition official
SPDownloader.exe info --edition epic
SPDownloader.exe info --manifest "D:\SilverPalace\old-manifest.json"
```

## Быстрый старт

```powershell
# показать версию, количество чанков, размер, CDN и URL манифеста
SPDownloader.exe info

# скачать всё в D:\SilverPalace (4 потока по умолчанию, MD5 включён)
SPDownloader.exe download --out "D:\SilverPalace" --threads 8

# докачать только недостающие чанки (продолжает уже скачанное)
SPDownloader.exe download --out "D:\SilverPalace"

# проверить уже скачанное
SPDownloader.exe verify --out "D:\SilverPalace"

# распаковать (7z понимает многотомный .zip.001 напрямую)
SPDownloader.exe extract --out "D:\SilverPalace"

# склеить в один zip (необязательно)
SPDownloader.exe merge --out "D:\SilverPalace" --merge-out "D:\SilverPalace\full_package.zip"
```

Можно продолжить загрузку, которую начал официальный лаунчер: укажите его папку

```powershell
SPDownloader.exe download --out "D:\SilverPalaceGamesGlobal\Silver Palace\Downloading\_1.0.0.0\Majordata"
```

Уже готовые чанки (`size == manifest.size`) будут проверены по MD5 и пропущены.

## Основные опции

| Опция | Назначение |
|---|---|
| `--out <dir>` | папка для чанков (по умолчанию `.`) |
| `--edition <id>` | канал `official`, `epic`, `he` |
| `--threads <n>` | сколько чанков качать одновременно (по умолчанию 4) |
| `--conns <n>` | соединений на один чанк, Range-сегменты (по умолчанию 4) |
| `--chunks <spec>` | только выбранные чанки, например `1-5,9,20-42` |
| `--no-verify` | не считать MD5 (быстрее, менее надёжно) |
| `--force` | перекачать даже существующие файлы |
| `--retries <n>` | повторов на чанк (по умолчанию 5) |
| `--timeout <sec>` | сетевой таймаут (по умолчанию 60) |
| `--cdn <n>` / `--cdn-base <url>` | выбрать CDN-узел из `mainPackageCdnNodes` |
| `--proxy <url>` / `--system-proxy` | прокси (по умолчанию прямое соединение) |
| `--manifest <file\|url>` | свой манифест вместо запроса к API |
| `--game-data <file>` | сохранённый ответ `getGameDataV7` |
| `--save-game-data <f>` / `--save-manifest <f>` | сохранить расшифрованный JSON |
| `--merge` / `--extract` / `--remove-parts` | действия после скачивания |

Полный список: `SPDownloader.exe help`.

### Скорость

Скорость = `--threads × --conns` параллельных HTTP-соединений. Один поток
качает один чанк, внутри чанка `--conns` Range-сегментов (по 1/4 гибибайта
при `--conns 4`). По умолчанию 4 × 4 = 16 соединений; на быстром канале
можно поднять до `--threads 6 --conns 6` и т.п. Сегменты складываются в
`<chunk>.c<conns>.partN` и после проверки MD5 склеиваются в итоговый чанк.

```powershell
# быстрее
SPDownloader.exe download --out "D:\SilverPalace" --threads 6 --conns 6
```

При обрыве докачиваются только незавершённые сегменты; уже готовые чанки
перепроверяются по MD5 и пропускаются.

## Как это устроено

### LYS

- Клиент генерирует эфемерную пару P-256 и отправляет `Lys-Client-Pub`
  (SPKI DER, base64) и тело: `base64(IV(12) || AES-256-GCM(ct || tag))`.
- Ключ шифрования — `SHA256(ECDH_shared_X)`.
- Сервис для лаунчера — `launch-server` (важно: не `launch` и не `web`;
  для них сервер отвечает `Server private key is not configured`).
- Публичный ключ сервера извлечён из `launchbase_dynamic.dll`
  (`HeCryptoLaunchManager::serverPubKeyB64`). При обновлении лаунчера ключ
  может смениться — его можно передать через `--server-key <base64 SPKI>`.
- Ответ: `{"code":0,"data":"<base64(IV||ct||tag)>"}`; ошибки — `code != 0`.

### Манифест

- `fullPackageManifest.manifestFileUrl` — относительный путь на CDN.
- `manifestFileMd5` — MD5 зашифрованного файла (проверяется автоматически).
- Зашифрованные манифесты используют AES-CBC. Укажите доступные вам ключ и IV в Base64 через `--manifest-key` и `--manifest-iv` или в локальном `%LOCALAPPDATA%\SPDownloader\manifest-crypto.ini`. При запуске с `--data-dir` приложение ищет этот файл в указанном каталоге. Для обычного JSON ключ и IV не требуются.

  ```ini
  [manifest]
  key=<base64>
  iv=<base64>
  ```

- После расшифровки — JSON:
  `full_package.chunks[]` с `index`, `offset`, `size`, `full_md5`, `file_name`, `url`.

### CDN

- `mainPackageCdnNodes` — список базовых URL (`sppkgprod`, `sppkgob`, ...).
- Итоговый URL чанка = `base + chunk.url`.
- `Range: bytes=<have>-` → `206 Partial Content`; докачка с места обрыва.
- `openCdnAuth=false` в текущем ответе — подпись не требуется.

## Структура

```
SPDownloader/
├─ CMakeLists.txt
├─ build.ps1
├─ src/
│  ├─ main.cpp          CLI и выполнение команд
│  ├─ tui.cpp           интерактивный терминальный интерфейс
│  ├─ tui_catalog.*     каталог сборок, манифесты и настройки
│  ├─ tui_console.*     управление экраном и вводом Windows
│  ├─ http.*            WinHTTP: POST/GET, Range, стриминг в файл
│  ├─ crypto.*          BCrypt: ECDH P-256, AES-GCM/CBC, MD5, base64
│  ├─ lys.*             LYS-клиент launch-API
│  ├─ manifest.*        расшифровка и разбор манифеста
│  ├─ downloader.*      пул потоков, докачка, MD5, прогресс, merge/extract
│  ├─ json.*            минимальный JSON-парсер
│  └─ util.*            пути, размеры, hex, UUID, chunk-spec
```

## Локальная проверка

```powershell
python -m pip install pywinpty pyte
python tests/terminal_smoke.py build/Release
```

Тест запускает приложение в Windows ConPTY и использует временный HTTP-сервер с тестовым архивом.

## Примечания

- Инструмент предназначен для резервного копирования и исследования контента,
  к которому у вас есть законный доступ. Не используйте его для обхода
  авторизации или распространения чужих материалов.
- 7-Zip не обязателен: `extract` ищет `7z.exe` в PATH, в
  `C:\Program Files\7-Zip` и в папке лаунчера; путь можно задать
  через `--sevenzip`.
