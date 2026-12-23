# Building PaneScout

Use Windows x64 with Visual Studio 2022 or Build Tools 2022. Select **Desktop development with C++**, the MSVC x64 tools, a Windows SDK and the CMake tools including Ninja. CMake 3.24 or newer is required.

```powershell
git clone https://github.com/wangh00/PaneScout.git
cd PaneScout
.\scripts\build.cmd
.\dist\PaneScout.exe
```

The script uses vswhere to locate MSVC and selects the x64 environment. It configures Ninja for Release, uses the static MSVC runtime and stages the executable in `dist`. Build files go in `.cache/build`. The script sets its temporary directories inside `.cache`.

The portable executable embeds the license. To create an optional local ZIP, run `.\scripts\package.cmd`. It reads the product version from the executable. The ZIP contains `PaneScout.exe` and `LICENSE`. Extract it to a writable folder before launching.

## Interface translations

Edit the matching keys in [resources/locales](../resources/locales). CMake checks all three JSON catalogs and generates the text identifiers and UTF-16 string table in the build directory. Rebuild the executable to include changes.

## Smoke check

Run the same x64 executable on Windows 10 version 1607 (14393), Enterprise LTSC 2019 (17763) and Enterprise LTSC 2021 (19044). Build with a current SDK and keep the C++ target at `NTDDI_WIN10_RS1`. Link Windows Runtime JSON through `runtimeobject.lib` so desktop APIs keep their desktop imports.

1. Open two sample folders. Switch panes with Tab and verify that navigation stays independent.
2. Put a PDF in a subfolder. Search for `ext:pdf` with Ctrl+K, then compare with Ctrl+Shift+F using the extension field.
3. Toggle preview repeatedly while switching between a small text file and a PNG. Check the address bar, filter icons and current preview.
4. Copy a sample file to the opposite pane and run directory comparison. Check that the matching file is reported correctly.
5. Switch between monitors at different scales. Check the toolbar and dialogs with per-monitor DPI on 1607 and per-monitor V2 on LTSC 2019 and 2021. Open and close Preview repeatedly with animations enabled.
6. Create a ZIP containing two files, including a Chinese filename. Check the Windows compressed-folder handler when system tar is absent and the task panel when it is present. Reopen the archive and compare the file contents.
7. Save a workspace, restart and restore it. Repeat an indexed search after renaming a file as a standard user.

## Release process

Update the version in [CMakeLists.txt](../CMakeLists.txt) and add a section to [the changelog](../CHANGELOG.md). The resource compiler uses that version for the Windows file properties. After verifying the build on main, push a matching tag such as `v0.6.0`. The release workflow verifies the version and publishes only the x64 `PaneScout.exe` asset if a release does not already exist.

[Architecture](architecture.md) · [Keyboard shortcuts](shortcuts.md)
