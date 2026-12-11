# SPDownloader

Терминальный загрузчик Silver Palace для Windows. Поддерживает Global и Epic Games, докачку, проверку MD5 и загрузку по сохранённым манифестам.

## Запуск

Нужны CMake и Visual Studio 2022 Build Tools с Windows SDK.

```powershell
.\build.ps1
.\build\Release\SPDownloader.exe
```

- `←` / `→` — вкладки, `↑` / `↓` — выбор.
- `Enter` — проверить сборку, `D` — скачать или продолжить, `Esc` — остановить.
- `F2` — фильтр каталога, `I` — импорт манифеста JSON.

Для зашифрованного манифеста укажите ключ и IV в Base64 через `--manifest-key` и `--manifest-iv` или в `%LOCALAPPDATA%\SPDownloader\manifest-crypto.ini` (секция `[manifest]`, поля `key` и `iv`).

Список CLI-команд покажет `SPDownloader.exe --help`.
