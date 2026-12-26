<p align="center"><img src="resources/icons/Wclar.png" width="104" alt="Wclar"></p>
<h1 align="center">Wclar</h1>
<p align="center">A portable Windows file manager with indexed search and two independent panes.</p>
<p align="center">
  <a href="https://github.com/wangh00/Wclar/releases/latest/download/Wclar.exe"><strong>Download for Windows x64</strong></a> ·
  <a href="README.zh-CN.md">简体中文</a> ·
  <a href="docs/shortcuts.md">Keyboard shortcuts</a> ·
  <a href="https://wclar.whyyzs.de/">Website</a> ·
  <a href="CHANGELOG.md">Changelog</a>
</p>

![Studio and Delivery folders open side by side in Wclar](docs/images/dual-pane-en.png)

Open a project on the left and a delivery folder on the right. Search across folders, preview a file with **Space**, then copy your selection to the other pane with **Ctrl+Shift+C**. Save the workspace to restore both sets of tabs, paths, search scopes and queries, column filters, sort order, scroll positions and up to 256 selected items per tab.

## Get started

1. Download [Wclar.exe](https://github.com/wangh00/Wclar/releases/latest/download/Wclar.exe) to a convenient location.
2. Double-click **Wclar.exe** to run it. The [license](LICENSE) is embedded in the executable.
3. Open a drive from **This PC**, or pass a folder to the executable.

```powershell
.\Wclar.exe "D:\Projects"
```

Run the same executable again or press **Ctrl+N** to open another window. Windows keep separate tabs and queries, and share the folder size cache and search index for identical scopes. Use `.\Wclar.exe --new-process` to start a separate process. You can append a folder path. Close the other windows before installing an update.

**Windows x64.** The minimum compatibility target is Windows 10 version 1607, with a focus on Windows 10 Enterprise LTSC 2019 (1809) and LTSC 2021 (21H2). Testing on these three releases is still pending. Windows 10 22H2 or Windows 11 is recommended. Wclar runs alongside File Explorer without an installer, account or background service.

### Language and view

Starting with v0.7.0, Wclar follows the Windows display language. It supports Simplified Chinese, Traditional Chinese and English, and uses English for other languages. Click the gear at the bottom left or press **Ctrl+,** to switch languages immediately, show hidden items or file extensions, and change list density. The selection is saved in `%USERPROFILE%\.wclar\settings.json`. Windows dialogs and third-party commands use their own language settings.

Open **Settings → Appearance** to choose an accent color and set motion to Standard, Reduced or Off. You can adjust the transparency of the sidebar and top bar independently. Choose a wallpaper to cover the window with one centered, cropped image and adjust the transparency of the content area. Keep the original image in place. Wclar stores only its path.

### Windows, paths and network locations

- Click **Quick access** to customize the list. Right-click a folder or drop it on the heading to pin it. Wclar tracks renamed and moved folders and can follow drive letter changes when it identifies the original volume.
- Right-click a tab to duplicate it, move it to a new window, or close other tabs or tabs to its right. Bulk closing keeps pinned tabs. Drag tabs between panes or between windows in the same process.
- Right-click a tab to pin it against accidental middle-clicks and Ctrl+W. **Restore windows and tabs at startup** is off by default. If enabled, windows closed up to 10 seconds apart reopen together. Wclar saves the session in `%USERPROFILE%\.wclar\windows.json`. An explicit startup path or `--new-process` skips restoration.
- Press **Alt+Down** to see navigation history. **Typed paths** retains up to 16 folders or servers entered in the address bar. Clear them from that submenu.
- In **This PC → Network → Network locations**, add `\\server` or `\\server\share` to Quick access. Press **Alt+Up** at a share root to browse its server. **Esc** cancels a pending address lookup.
- Choose **View → Folder template** for general items, pictures, music or videos. Pictures show dimensions, music shows duration and videos show both. Subfolders of the Windows media folders inherit the corresponding media folder view unless they have a saved view of their own.

### Remote connections

Choose **Tools → Remote connections → Add connection** in the sidebar, enter a name, protocol and server URL, then select **Save and connect**. Windows Credential Manager stores the connection for the current user. Use the same menu to reopen, edit or remove a connection. Removing a connection leaves server files intact.

| Protocol | Example URL | Sign-in |
| --- | --- | --- |
| FTP | `ftp://host:21/files` | Username and password over an unencrypted connection |
| FTPS | `ftp://host:21` or `ftps://host:990` | Select FTPS for explicit or implicit TLS respectively. A PEM CA certificate is optional |
| SFTP | `sftp://host:22/home/user` | Password or private key. Verify the SSH host fingerprint on first use. Tested with RSA PEM keys |
| WebDAV | `https://host/dav` | Username and password or app password |
| S3 | `https://s3.us-east-1.amazonaws.com/bucket` | Include the bucket in the URL and enter the region, access key ID and secret access key |

Open one local and one remote folder in dual-pane mode. Drag items between panes or press **Ctrl+Shift+C** to copy files and folders. Right-click to upload, download, create, rename or permanently delete items. Double-click a file to choose its download folder. Use the task list to pause, cancel or retry failed copies.

Ordinary copies keep existing files. On retry, Wclar compares existing files byte for byte and skips identical copies. If you edit a connection, submit pending jobs for that connection again. To replace changed files, use **Compare folders → Sync** and confirm the direction and number of replacements. Full compare reads remote contents for equal-sized files.

Remote names must be valid on Windows. S3 uses single PUT uploads. Folder renames copy all objects before removing the originals. If cleanup fails, check both locations. Remote deletion bypasses the Recycle Bin.

### Color tags

Right-click one or more files or folders and choose a color from **Tags**. Repeat to add another color or toggle a selected color off. Colors appear side by side at the right edge of the Name column. Click a color or **All tags** in the sidebar to open tagged items or reveal their locations. Removing a tag leaves the file intact.

Wclar stores tags by path in `%USERPROFILE%\.wclar\settings.json`. Moving or renaming a folder in Wclar updates tags for its contents as well. For external moves and renames, Wclar uses system notifications and file identities to locate tagged items when available.

![Files and folders from several locations grouped under the blue tag](docs/images/tags-en.png)

### Folder sizes and Downloads

Open **Settings → Folder sizes** to choose Smart, Automatic, On hover, Manual only or Off. Smart scans visible folders on SSDs after scrolling stops. On hard disks and unidentified fixed drives, hover over a folder to measure it. Network and removable drives default to manual calculation. Right-click a folder to calculate or refresh its size.

Sizes sum logical file lengths and follow the hidden items setting. The Size column stays blank until a complete result is available. Confirmed empty folders show `0 B`. Clear the `%USERPROFILE%\.wclar\FolderSize` cache in Settings. Disk usage and complete size information from a current-folder search index can also populate the cache.

On local NTFS drives with a readable change journal, windows and panes in the same process share one directory tree. Measuring a parent saves completed subfolders, and measuring a child first lets a later parent scan reuse it. Completed branches survive cancellation. Changes update affected branches and roll up to their parents.

The cache holds up to 30,000 independent roots. Their subtree details share a 32 MiB database budget. Wclar rebuilds missing parent relationships on demand when upgrading from the older cache format.

When you revisit a folder on a local fixed drive or restart Wclar, a background check uses the NTFS change journal to confirm cached sizes for visible folders. Unchanged totals appear as soon as they are verified. Changed or unverifiable totals stay blank until updated under the selected policy. Automatic calculation starts about half a second after scrolling stops. In Manual only mode, right-click to refresh. Network totals expire after 60 seconds. With network calculation enabled in Smart or Automatic mode, visible folders refresh on demand.

Downloads shows files and folders together, newest first. In Details or an icon view, right-click and choose **View → Group by** to group by name, date modified, type or size. Search results can also be grouped by parent folder. Click a heading to collapse or expand it. Choose **None** to hide the headings. Each folder remembers its view, sorting and columns.

Use the drop-down arrows in column headers to combine filters. Under **View → Columns**, add the parent folder, date taken, dimensions, artist, album, bit rate, duration, authors, title, rating, owner, size on disk or sync status. Wclar reads extra properties on demand. Filter for blank or populated fields, text, dates, ratings, size on disk or sync status. Right-click a file and choose **Edit properties** to change its title, authors or rating if its Windows property handler supports writing. Choose **Share** to open the Windows share panel. Windows supplies cloud status and installed sync providers supply cloud actions in the context menu. Press **Alt+Shift+P** for the details pane or **F11** for full screen.

## Find files

| What you know | Shortcut | Search scope |
| --- | --- | --- |
| The file is in this list | **Ctrl+F** | Filter visible entries |
| You remember some text, a size or a date | **Ctrl+Shift+F** | Search this folder and its subfolders by contents, name, extension, size and modification time |
| You know part of the name | **Ctrl+K** | Index this folder and its subfolders |
| You forgot which drive it is on | **Ctrl+Shift+K** | Index local fixed drives |

![Indexed search for PDFs with a blue tag](docs/images/search-en.png)

Indexed search matches **names**, including full pinyin and initials for simplified and traditional Chinese characters. Try `xiangmu` or `xm` for `项目`. The first scan builds a local index. Later searches reuse it. Wclar can read the NTFS master file table and USN journal when the volume and permissions allow it. It can also enumerate directories. **F5** rebuilds the active index.

Indexed and recursive searches apply column filters to all matches before showing the first 10,000 in the selected sort order. **Load more** shows another 10,000 and reuses cached matches when available. Saving the workspace also saves how many results you loaded.

In **Settings → Search**, exclude folder names or full paths from the index, such as `node_modules;.git;D:\Cache`. A simple name query can show similar names if there are no direct matches. Start with `'` to disable that fallback.

**Search file contents.** In the current folder, press **Ctrl+K** and type `content:"connection timeout" ext:log,txt`. Details view highlights the matching phrase beside each filename. For the search form, press **Ctrl+Shift+F** and enter a phrase in **Contents**. Try `connection timeout` with extensions `log,txt`. Wclar reads plain text in chunks, ignores case and skips links and online-only files. It does not index file contents. Press **Esc** to stop.

**Save a search.** Press **Ctrl+S** after searching or filtering. Choose **More actions → Saved searches** to rerun it in a new tab with the original scope and filters. Save under the same name to update it. Removing a search keeps your files.

| Query | Matches |
| --- | --- |
| `design !draft ext:pdf,docx` | PDF or Word files containing “design” and excluding “draft” |
| `IMG_????.jpg` | JPG names with four characters after IMG_ |
| `type:image;video size:1mb..10mb dm:7d` | Images or videos from the last seven days, between 1 and 10 MiB |
| `~rprt` | Names with the letters r, p, r and t in that order |
| `size:>100mb ext:zip,7z` | ZIP and 7z archives larger than 100 MB |
| `dm:today folder:` | Folders modified today |
| `dm:yesterday`, `dm:week`, `dm:month` | Items modified yesterday, this week or this month |
| `dm:2026-01-01..2026-01-31` | Modified in January, including both dates. A single date also works |
| `path:"Project A" tag:blue` | Items tagged blue with Project A in the parent path. Multiple tags must all match |
| `xmht` | Names such as 项目合同, by pinyin initials |
| `D: "launch plan"` | The phrase “launch plan” on D within the selected scope |

<details>
<summary>Search without query syntax</summary>

Use **Ctrl+Shift+F** to combine fields. Choose the last 1, 7 or 30 days, or enter your own interval. Blank fields impose no restriction.

![Conditional search dialog with a seven-day window](docs/images/filters.png)
</details>

## Organize a project

- **Verify files.** Select one or more files and press **Ctrl+Shift+H**. Paste a reference checksum to compare it with the selected file. Wclar recognizes SHA-256, SHA-1 and MD5 by length.
- **Customize commands.** In **Settings → Shortcuts**, select a command and press a new key combination or Backspace, then click **Apply**. Hiding a command from the context menu keeps its shortcut active.
- **Organize files across folders.** Open a color in the sidebar, select the items you need and right-click to copy, move or rename them. Press **Delete** in a color view to remove just that tag. In **All tags**, it clears all colors from the selection.
- **[Compare text files](docs/images/text-diff-en.png).** Select two plain text files or one per pane, then open **Text comparison** in the sidebar. You can also choose the files there. Use **Changes only** or jump between differences. Each file can contain up to 200,000 lines and occupy up to 8 MiB.
- **Compare and sync folders.** Open a folder in each pane and choose **Compare folders**. Wclar pairs entries by relative path. **Quick compare** checks size and modification time. **Full compare** checks equal-sized files byte by byte. Save your comparison settings and exclusion patterns as a preset. Select items or leave the selection empty to use the filtered results. Click **Sync**, choose a direction and decide whether to add missing items only or also replace changed files. Review the destination and counts before confirming. Replacements use the source version and cannot be undone. Wclar keeps destination-only items and skips type conflicts.
- **Review files.** Press **Space** to preview images, text and PDFs or play supported audio and video. Find text or change its encoding, rotate images or view them at actual size. Press **F2** to rename one item in place or review a batch rename. Save regular expressions, case and extension changes as a preset.
- **Keep your place.** Open a folder from indexed search and press **Alt+Left** to return to the same query, selection and scroll position. Middle-click a folder to open it in a new tab instead.
- **Undo and redo.** Windows in the same process share up to 32 reversible actions. Wclar asks before replaying an action from another window. If an overwrite, merge or permanent deletion cannot be undone, Wclar asks before undoing an earlier action. Retrying a partial undo only affects unfinished items.
- **Control transfers.** Drag to a folder, tab or pinned location. Open **Tasks** to pause, resume or cancel a copy or move. Independent jobs can run together. Under **…**, select a running job to pause, resume or cancel it. Use the same menu to set a speed limit, enable completion notifications, reorder waiting jobs, cancel one or all pending jobs, or clear the last 1,000 records. Retrying a copy or move checks the source identity to avoid acting on a replacement file with the same name.
- **Choose where to paste.** Right-click a folder to paste inside it. **Ctrl+V** pastes into the current directory and **Ctrl+Shift+V** creates shortcuts. Paste clipboard text or images as files, or paste attachments from apps that provide file streams. Windows handles device items.
- **Inspect disk usage.** One scan shows folder sizes, the 200 largest files, file types and items to review. Switch views without rescanning. Select the skipped count to see paths and reasons or retry unreadable folders. Totals cover measured logical sizes and count hard links once per path.
- **Create archives.** Right-click one or more files or folders and choose **Compress to ZIP**. When Wclar detects WinRAR, 7-Zip or Bandizip, its submenu offers the app’s compression options and quick archive commands. Quick compression adds a number if the filename is taken. On systems without `tar.exe`, Windows handles naming and progress through **Send to → Compressed (zipped) folder**.
- **Browse and extract archives.** Open a ZIP, 7z, RAR, CAB or TAR archive to browse its folders. When Windows cannot display it directly, Wclar uses the system archive reader to list entries and extract a selected file, folder or the entire archive. Supported formats depend on Windows and the archive.
- **Windows context menu.** Press **Shift+F10** to use installed shell extensions. Wclar loads them in a separate process and limits menu loading to eight seconds. The timeout does not apply to file operations.

| Folder view | Image preview |
| --- | --- |
| [![Folder view](docs/images/home-en.png)](docs/images/home-en.png) | [![Image preview](docs/images/preview-en.png)](docs/images/preview-en.png) |

## Local data and updates

The version beside **Settings** identifies the running build. Starting with v0.9.0, Wclar can update itself. Users of v0.8.1 and earlier need to replace the EXE once.

Open **Settings → Software update** to choose **Turn off automatic updates**, **Check for updates daily** or **Download automatically, install on exit**. By default, Wclar checks daily and marks Settings with a red dot when an update is available. You decide when to install. Installing on exit leaves Wclar closed. You can check manually in all three modes.

Wclar checks the website first, then GitHub. Downloads go directly to GitHub unless you select the third-party gh-proxy.com route. The built-in public key verifies the signed manifest before the app checks the EXE size and SHA-256. The cache and previous executable stay in `%USERPROFILE%\.wclar\Updates`. Use manual updates when running elevated or from a read-only directory.

Wclar stores settings, tags, workspaces, search indexes, folder size caches and rename recovery records in `%USERPROFILE%\.wclar`. Copies of the app running under the same Windows account share this folder. Distribute only the executable.

**Upgrading from PaneScout.** In v0.9.0 or later, use **Settings → Software update**. In-place updates keep the original filename so shortcuts still work. The release includes an identical `PaneScout.exe` for older updaters. For a new installation, download only `Wclar.exe`.

On first launch Wclar imports settings, pins, tags, workspaces, saved windows, update preferences and rename recovery records from `%USERPROFILE%\.panescout`. It reuses compatible index snapshots and folder size data where possible. The old settings stay in place. Existing `.wclar` profiles take precedence. For v0.8.1 or earlier, keep the old `Data` directory next to the new executable for first launch.

## Build

The first build downloads pinned libcurl and libssh2 source archives. CMake verifies their SHA-256 checksums and links both libraries statically. Only Wclar.exe is needed at runtime.

Install Visual Studio 2022 Build Tools with Desktop development with C++, a Windows SDK, CMake 3.24+ and Ninja. From the repository root run `.\scripts\build.cmd`. It builds the x64 Release executable at `dist\Wclar.exe`. Build intermediates stay in `.cache\`.

[Development guide](docs/development.md) · [Architecture](docs/architecture.md) · [Contributing](CONTRIBUTING.md)

## License

Wclar is source-available under the [MIT + NO CLAUDE License (MITNC-1.0)](LICENSE). Section 2 excludes Anthropic and the parties defined there. Retain the license when redistributing the program or its source.
