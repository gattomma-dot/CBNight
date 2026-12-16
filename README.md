# CBNight

CBNight is a two-PC Valorant colorbot/triggerbot. It reads a cropped game frame over UDP, detects a configured enemy outline color, and sends mouse input through a MAKCU board.

## Layout

- `src/` - main C++ app, ImGui UI, detector, MAKCU/aim code, and tests (`src/tests/`).
- `src/third_party/abcurves_lib/` - ABCurves runtime DLL/headers used by the aim planner.
- `tools/` - local helper scripts (`fake_sender`, `video_check`).
- `references/` - local reference material only (not required for build/test).
- `docs/` - project notes.

## Build

```powershell
& "D:\Visual Studio Prodotto\MSBuild\Current\Bin\MSBuild.exe" `
  "E:\Colorbot\src\CB.vcxproj" `
  /p:Configuration=Release /p:Platform=x64
```

Output: `src\x64\Release\CB.exe` (post-build copies `abcurves.dll` and required MSVC runtime DLLs next to the executable).

Or launch the built app:

```bat
cb.bat
```

## Tests

```bat
src\tests\run.bat
```

The test runner builds and executes the full local test suite.

## Notes

- `CB.ini` and `CB.profile` are created next to `CB.exe` on first run.
- Build/test artifacts and local reference scratch are ignored by `.gitignore`.
