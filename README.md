# SPDownloader

Silver Palace downloader for Windows. Supports Global and Epic Games, resumable downloads, MD5 verification, and local manifests.

## Run

Download the Windows x64 ZIP from [Releases](https://github.com/elisartix/SPDownloader/releases/latest), extract it, and run `SPDownloader.exe`. Run `SPDownloader.exe --help` for CLI options.

- `←` / `→` switch tabs. `↑` / `↓` select a row.
- `Enter` inspects a build. `D` starts or resumes a download. `Esc` stops it.
- `F2` filters builds. `I` imports a JSON manifest.

Encrypted manifests require a Base64 key and IV. Use `--manifest-key` and `--manifest-iv`, or set `key` and `iv` under `[manifest]` in `%LOCALAPPDATA%\SPDownloader\manifest-crypto.ini`.

## Build

Install CMake and Visual Studio 2022 Build Tools with the Windows SDK, then run `.\build.ps1`. The executable is in `build\Release`.
