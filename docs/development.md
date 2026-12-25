# Building Wclar

Use Windows x64 with Visual Studio 2022 or Build Tools 2022. Select **Desktop development with C++**, the MSVC x64 tools, a Windows SDK and the CMake tools including Ninja. CMake 3.24 or newer is required.

```powershell
git clone https://github.com/wangh00/Wclar.git
cd Wclar
.\scripts\build.cmd
.\dist\Wclar.exe
```

The script uses vswhere to locate MSVC and selects the x64 environment. It configures Ninja for Release, uses the static MSVC runtime and stages the executable in `dist`. The first build downloads pinned libcurl and libssh2 archives, checks their SHA-256 hashes and links both libraries statically. Build files and temporary directories stay in `.cache`. For paths with non-ASCII characters the script uses a temporary drive letter when available.

The portable executable embeds the license. To create an optional local ZIP, run `.\scripts\package.cmd`. It reads the product version from the executable. The ZIP contains `Wclar.exe` and `LICENSE`. Extract it before launching. User data is stored in `%USERPROFILE%\.wclar`.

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

Update the version in [CMakeLists.txt](../CMakeLists.txt) and add a changelog entry with bullet points under **### English** and **### 中文说明**. After verifying the build on main, push a matching version tag. The release workflow verifies the tag against the EXE version and publishes `Wclar.exe` and `update.json` together. Pages copies the signed manifest from that release. The workflow also uploads an identical `PaneScout.exe` for v0.9.x clients. Preserve the signed `PaneScout` product ID, the restart event name, the old GitHub repository redirect and the GitHub release manifest for these clients. Wclar v1.0.1 checks https://wclar.whyyzs.de/update.json first and falls back to GitHub.

Only the signing step receives the repository secret `PANESCOUT_UPDATE_KEY` (base64 PKCS#8, ECDSA P-256). The script checks the corresponding public key against `resources/update-key.bin` before signing the UTF-8 payload with SHA-256 and a 64-byte P1363 signature. A missing or mismatched key stops publication. Keep private keys out of the repository. Existing clients trust the embedded public key, so replacing it requires a migration plan.

[Architecture](architecture.md) · [Keyboard shortcuts](shortcuts.md)
