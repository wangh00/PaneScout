# Changelog

## v1.0.6

**[Download / 下载 Wclar.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v1.0.6/Wclar.exe)** · [Website / 官网](https://wclar.whyyzs.de/)

### English

- **Find text inside files.** In the current folder, press Ctrl+K and enter `content:"connection timeout"` to search plain text in subfolders too. Details view highlights the match beside the filename. The search skips known binary formats.
- **Narrow down results.** Try `IMG_????.jpg`, `type:image;video`, `size:1mb..10mb` or `dm:7d`. If a simple name search finds nothing, Wclar can show similar names. Use `~rprt` for fuzzy matching or `'report` to turn it off.
- **Control indexing.** Exclude folder names or full paths in Settings → Search. Background indexing runs at lower priority and can reuse indexed subfolders after a rename.
- **Keep small transfers moving.** Independent tasks can run together. Wclar checks disk, server and path conflicts before starting queued work. Manage running transfers from the task menu.
- **Browse large folders and network shares.** Wclar updates more changed rows in place and can show a cached, read-only listing sooner when an SMB server stops responding.
- **Load visible thumbnails first.** Wclar drops queued work outside the view, loads local SSD thumbnails in parallel and coordinates background reads on mechanical drives. Minimizing the window frees image caches.

For a new installation, download only `Wclar.exe`. The identical `PaneScout.exe` keeps older installations up to date.

### 中文说明

- **直接搜索文件内容**。将范围切换到当前目录，按 Ctrl+K 输入 `content:"连接超时"`，即可搜索当前目录和子目录的纯文本。详细信息视图在文件名旁高亮命中片段，搜索时跳过已知二进制格式。
- **按名称、类型、大小和日期筛选**。支持 `IMG_????.jpg`、`type:image;video`、`size:1mb..10mb` 和 `dm:7d`。简单名称搜索没有结果时可显示相似文件名，输入 `~rprt` 主动模糊匹配，输入 `'report` 关闭模糊匹配。
- **自定义索引范围**。在「设置 → 搜索」中按目录名或完整路径排除目录。后台索引降低运行优先级，文件夹改名后尽量复用已有的子目录索引。
- **独立的小任务可以先完成**。复制和移动时，Wclar 会检查磁盘、服务器与路径冲突，再安排任务并发执行。可从任务菜单分别管理正在运行的传输。
- **减少大目录和网络共享的等待**。批量修改文件时，更多变更可直接更新对应行。SMB 服务器无响应时，可提前显示已缓存的只读目录清单。
- **优先加载可见的缩略图**。滚动时移除屏幕外的排队任务，固态硬盘并行加载缩略图，机械硬盘协调后台读取。最小化窗口时释放图片缓存。

首次下载只需选择 `Wclar.exe`。同一版本的 `PaneScout.exe` 内容完全相同，供旧版自动更新使用。

## v1.0.5

**[Download / 下载 Wclar.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v1.0.5/Wclar.exe)** · [Website / 官网](https://wclar.whyyzs.de/)

### English

- **Compare two text files.** Select both files and open Text comparison in the sidebar. Review added, removed and modified lines side by side, show only changes or jump to the next difference.
- **Choose how to compare folders.** Quick compare checks size and modification time. Full compare reads file contents byte by byte. Save exclusion patterns and comparison settings for the next sync.
- **Browse related folders together.** Link navigation across panes, swap sides or list files from all subfolders in one view. Set a default folder for new tabs and a workspace to open at startup.
- **Find Chinese filenames by pinyin.** Type `xiangmu` or `xm` to find 项目. Search supports simplified and traditional characters. A smaller index and incremental updates reduce the work required for repeated searches.
- **Copy and move files more efficiently.** Wclar adjusts concurrency for SSDs, cross-drive transfers, folders with many small files and Windows network shares. Moving within the same share can avoid copying the data.
- **Keep your place when a NAS disconnects.** Recently viewed SMB folders can show a read-only listing from memory. Reconnect to refresh the listing and work with the files again.
- **Control long tasks.** Limit transfer speed and turn on completion notifications. Pause, resume or cancel pending work when moving files to the Recycle Bin or deleting them permanently.
- **Reuse batch edits.** Save rename presets with regular expressions, case conversion, character removal and extension changes. Edit timestamps and read-only or hidden attributes for multiple items at once.
- **Work directly from the file list.** Export the current list or selection, paste clipboard text or images as files, and create hard links, directory junctions or symbolic links. Wclar requests elevation only if it lacks permission to create a symbolic link.
- **Inspect files in the preview pane.** Find text, show line numbers, wrap lines or change encoding. Rotate images and switch between actual size and fit to window.
- **Spend less time waiting on large folders.** Wclar batches directory reads, reuses folder size results and cached thumbnails, and keeps refreshes from interrupting renames. Supported ZIP archives can extract in parallel on local SSDs.

For a new installation, download only `Wclar.exe`. The identical `PaneScout.exe` keeps older installations up to date.

### 中文说明

- **并排对比两个文本文件**。选中两个文件，点击侧栏「文本对比」，即可查看新增、删除和修改的行。可以切换到「只看差异」，或逐处跳转。
- **目录对比新增快速模式和排除规则**。「快速对比」核对大小和修改时间，「精确对比」逐字节核对内容。对比方式和排除规则可以保存为方案，下次同步时直接复用。
- **双栏联动浏览**。左右栏可以同步进入对应的子目录，也可以交换位置。平铺视图能集中查看所有子目录里的文件。设置中可指定新标签页的起始目录和启动工作区。
- **支持全拼和首字母搜索**。输入 `xiangmu` 或 `xm` 都能找到「项目」，支持简繁体中文文件名。搜索索引占用更小，增量刷新减少了重复扫描。
- **优化跨盘和 NAS 传输**。针对固态硬盘、跨盘复制和剪切、大量小文件以及 Windows 共享目录调整并发。在同一共享内移动文件时，优先通过重命名完成，省去重复传输。
- **NAS 断线后仍可查看目录清单**。最近浏览过的 SMB 目录可从内存中显示只读列表。重新连接后刷新列表，即可继续操作文件。
- **控制传输和删除进度**。文件传输可设置限速和完成通知。移入回收站和永久删除时，可以暂停、继续或取消尚未执行的操作。
- **批量改名可保存方案**。支持正则表达式、大小写转换、删除字符和更换扩展名。还可以批量修改时间戳、只读和隐藏属性。
- **文件列表新增常用操作**。可以导出当前列表或选中项，把剪贴板中的文字、图片粘贴为文件，创建硬链接、目录联接和符号链接。只有创建符号链接权限不足时才请求 UAC 授权。
- **预览时直接查找文本**。支持行号、自动换行和切换编码。图片可以旋转，也可以切换原始尺寸和适应窗口。
- **减少大目录浏览和解压等待**。分批读取目录，复用文件夹大小和缩略图缓存，刷新时保留正在编辑的文件名。本地固态硬盘上符合条件的 ZIP 压缩包可并行解压。

首次下载只需选择 `Wclar.exe`。同一版本的 `PaneScout.exe` 内容完全相同，供旧版自动更新使用。

## v1.0.4

**[Download / 下载 Wclar.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v1.0.4/Wclar.exe)** · [Website / 官网](https://wclar.whyyzs.de/)

### English

- **A steadier first launch.** Wclar draws the window and its controls before fading in. Drive details load in the background without moving the labels on each card.
- **Clearer file lists.** Color tags sit side by side at the right edge of the Name column. Scrolling or moving quickly across folders no longer leaves a trail of highlighted rows.
- **Copy in the right direction.** In split view, the active pane is marked and the copy button says “Copy to right” or “Copy to left” to show where files will go.
- **Refine a search in place.** Review active conditions above the results. Remove one condition or column filter at a time, then save the remaining search.
- **Choose how Wclar looks and moves.** The new Settings sidebar groups options by task. In Appearance, choose one of four accent colors and set motion to Standard, Reduced or Off. Tab changes, scrolling and image previews have smoother transitions.

For a new installation, download only `Wclar.exe`. The identical `PaneScout.exe` keeps older installations up to date.

### 中文说明

- **首次启动更平稳**。主窗口和控件绘制完成后再淡入。磁盘信息在后台读取，容量显示出来时，卡片上的文字不再上下跳动。
- **文件列表更清晰**。多个颜色标签并排显示在「名称」列最右侧。修复了滚动列表或快速划过多个文件夹后，旧行残留灰色底色的问题。
- **双栏复制方向更明确**。当前操作栏有高亮标记，复制按钮会随之显示「复制到右栏」或「复制到左栏」。
- **逐项调整搜索条件**。在结果上方查看当前条件，单独移除某项搜索条件或列筛选，再保存调整后的搜索。
- **自定义外观和动效**。新版设置按功能分组，可在「外观」中选择灰蓝、蓝色、青绿或紫色强调色，动画效果可选标准、轻柔或关闭。优化了标签页切换、列表滚动和图片预览的过渡效果。

首次下载只需选择 `Wclar.exe`。同一版本的 `PaneScout.exe` 内容完全相同，供旧版自动更新使用。

## v1.0.3

**[Download / 下载 Wclar.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v1.0.3/Wclar.exe)** · [Website / 官网](https://wclar.whyyzs.de/)

### English

- **Connect to a server.** Open Tools → Remote connections and choose FTP, FTPS, SFTP over SSH, WebDAV or S3. Drag files between a local folder and the server. Wclar stores saved connections in Windows Credential Manager.
- **Compare folders and sync in one direction.** Select files or use the filtered results. Choose a direction, then add missing items only or also replace files that differ. Files found only at the destination stay in place. Replacements cannot be undone.
- **Retry interrupted transfers.** Wclar checks existing files byte for byte before skipping them on retry. Batch uploads reuse directory listings. Pending jobs stop if you edit their connection.
- **Protect remote changes.** Wclar rechecks the destination before replacing files, reports individual WebDAV failures and uses the FTP or FTPS login directory consistently. S3 folder renames finish copying before source cleanup begins.
- **Search inside text files.** Press Ctrl+Shift+F to find a phrase in a folder and its subfolders. Press Ctrl+S to save a search or filter, then reopen it in a new tab with fresh results.
- **Verify downloads and customize commands.** Press Ctrl+Shift+H to compare SHA-256, SHA-1 or MD5 checksums. In Settings, change keyboard shortcuts and choose which commands appear in the context menu.
- **Choose how to update.** Daily checks are the default and leave installation up to you. You can turn off automatic updates or download updates automatically and install them on exit.

Download only `Wclar.exe` for a new installation. The identical `PaneScout.exe` keeps updates working for older installations.

### 中文说明

- **连接远程服务器**。打开「工具 → 远程连接」，选择 FTP、FTPS、SFTP（SSH）、WebDAV 或 S3。在双栏之间拖放文件即可上传或下载。连接资料保存在 Windows 凭据管理器中。
- **目录对比与单向同步**。选中要同步的项目，或使用当前筛选结果。确认方向后，可只补缺失项，也可同时覆盖内容不同的文件。目标端独有的文件会保留，覆盖无法撤销。
- **重试中断的传输**。重试时逐字节核对已有文件，跳过内容一致的项目。批量上传复用目录列表。更改连接设置后，排队中的旧任务会停止，避免把文件传到新地址。
- **保护远程文件**。同步覆盖前重新核对目标文件。FTP 和 FTPS 的文件操作与浏览使用相同的登录目录。WebDAV 会显示子项失败原因。S3 文件夹改名先完成全部复制，再清理源目录。
- **搜索正文与保存搜索**。按 Ctrl+Shift+F 在当前目录和子目录的纯文本文件中查找文字。按 Ctrl+S 保存搜索或筛选条件，下次在新标签页重新查找，查看最新结果。
- **校验文件与自定义命令**。按 Ctrl+Shift+H 计算并比对 SHA-256、SHA-1 或 MD5。可在「设置 → 快捷键与右键菜单」修改快捷键，选择右键菜单显示哪些命令。
- **选择更新方式**。默认每天自动检查更新，由你决定何时安装。也可关闭自动更新，或选择「自动下载，退出时安装」。

首次下载只需选择 `Wclar.exe`。同一版本的 `PaneScout.exe` 内容完全相同，供旧版自动更新使用。

## v1.0.2

**[Download / 下载 Wclar.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v1.0.2/Wclar.exe)** · [Website / 官网](https://wclar.whyyzs.de/)

### English

- **Filter all search results.** Column filters now include matches beyond the first 10,000. Load more reuses previous matches when possible, and saved workspaces remember how many results you opened.
- **Group files and search results.** Group by name, date modified, type or size in Details and icon views. In search results, choose Location to see files by parent folder. Click a heading to collapse or expand a group.
- **Find files by their properties.** Sort and filter by ten more properties, including date taken, artist, authors, rating, size on disk and sync status. Size filters and groups use measured folder sizes when available.
- **Edit and share files.** Right-click a file to edit its title, authors or rating where Windows supports writing these fields. Choose Share to open the Windows share panel. Closing the window while the panel opens now waits for the request to return.
- **Extract only what you need.** Browse folders inside ZIP, 7z, RAR, CAB and TAR archives and extract selected items. Format support depends on Windows and the archive.
- **Undo across windows.** Windows in the same process share up to 32 actions. Wclar asks you to confirm the path before undoing or redoing an action from another window. Undoing a folder copy skips folders that have changed, protecting files added later.
- **Keep tabs in place.** Fixed duplicate tabs when reopening the second pane, delayed network replies opening in the wrong tab and closed tabs failing to reconnect after a USB drive returns.

New users only need `Wclar.exe`. The identical `PaneScout.exe` keeps automatic updates working for older installations.

### 中文说明

- **筛选全部搜索结果**。列筛选现在也能找到第 10,000 项之后的文件。「加载更多」会尽量复用已有结果，恢复工作区时也会保留已加载的结果数量。
- **给文件和搜索结果分组**。详细信息和图标视图都能按名称、修改日期、类型或大小分组。搜索结果还可按「所在目录」分组，点击组标题即可折叠或展开。
- **按文件属性查找**。新增拍摄日期、艺术家、作者、分级、占用空间、同步状态等 10 项属性的排序和筛选。按大小筛选和分组时，会使用已计算的文件夹大小。
- **编辑属性与共享文件**。右键单个文件即可修改 Windows 支持写入的标题、作者和分级。选择「共享」可打开 Windows 共享面板。修复了面板打开期间立即关窗可能访问已销毁窗口的问题。
- **按需解压**。可浏览 ZIP、7z、RAR、CAB 和 TAR 等压缩包的内部目录，只解压选中的文件或文件夹。支持的格式取决于 Windows 系统组件和压缩包本身。
- **跨窗口撤销和重做**。同一进程的窗口共享最近 32 步操作，跨窗口操作前会提示确认路径。撤销文件夹复制时会跳过内容已变化的目录，保留后来添加的文件。
- **修复标签页异常**。解决重新打开双栏时标签页重复、网络请求延迟返回导致其他标签页跳转，以及 U 盘重连后已关闭的标签页无法恢复的问题。

首次下载只需选择 `Wclar.exe`。同一版本的 `PaneScout.exe` 内容完全相同，供旧版自动更新使用。

## v1.0.1

**[Download / 下载 Wclar.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v1.0.1/Wclar.exe)** · [Website / 官网](https://wclar.whyyzs.de/)

### English

- **Customize Quick access.** Click the heading to choose folders, right-click a folder to pin it or drop it on the heading. The sidebar now starts with Quick access.
- **Keep pins working.** Wclar follows renamed and moved folders when it can identify them. Pins can reconnect to a USB drive even when its letter changes.
- **Organize tabs.** Duplicate a tab, move it to a new window or drag it between panes and windows in the same process. Close other tabs or tabs to the right without closing pinned tabs.
- **Find the right results in large searches.** Indexed and recursive searches now sort across all matches before selecting the first 10,000. Choose **Load more** for another 10,000.
- **Combine search filters.** Try `path:"Project A" tag:blue ext:pdf` or `dm:2026-01-01..2026-01-31`. Indexed search also accepts `dm:yesterday`, `dm:week` and `dm:month`.
- **Navigate the sidebar by keyboard.** Press F6 to reach the sidebar. Use the arrow keys to move through pins, drives, tags, tools and workspaces. Home and End jump to Quick access and Settings.
- **Keep undo history.** An overwrite or merge no longer clears earlier steps. If only part of an undo or redo succeeds, you can retry the unfinished items separately.
- **Update from the new website.** Wclar now checks wclar.whyyzs.de for the signed update manifest and falls back to GitHub.

New users only need `Wclar.exe`. The identical `PaneScout.exe` keeps automatic updates working for older installations.

### 中文说明

- **自定义快速访问**。侧栏顶部直接显示「快速访问」。点击标题可选择显示哪些目录，右键文件夹或把它拖到标题上即可固定。
- **固定目录跟随路径变化**。文件夹改名、移动或 U 盘盘符变化后，Wclar 会在能识别原目录和磁盘时更新路径。
- **批量整理标签页**。支持复制标签页、移到新窗口，以及在双栏或同一进程的窗口间拖动。关闭其他或右侧标签页时会保留固定页。
- **修复大量搜索结果排序不完整的问题**。极速搜索和子目录搜索会按当前排序从全部匹配项中选出前 10,000 项，点击「加载更多」可再显示 10,000 项。
- **组合搜索条件**。输入 `path:"Project A" tag:蓝色 ext:pdf` 查找指定路径中的蓝色标签 PDF。可用 `dm:2026-01-01..2026-01-31` 指定修改日期范围，也支持昨天、本周和本月。
- **用键盘操作侧栏**。按 F6 切换到侧栏，用方向键依次访问固定目录、磁盘、标签、工具和工作区。Home 跳到快速访问，End 跳到设置。
- **保留撤销历史**。覆盖或合并文件后仍可撤销更早的操作。批量撤销或重做只有部分成功时，可以单独重试未完成的项目。
- **切换更新地址**。Wclar 优先从新官网 wclar.whyyzs.de 获取签名更新清单，失败后会从 GitHub 获取。

首次下载只需选择 `Wclar.exe`。同一版本的 `PaneScout.exe` 内容完全相同，供旧版自动更新使用。

## v1.0.0

**[Download / 下载 Wclar.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v1.0.0/Wclar.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

### English

- **PaneScout is now Wclar.** The original icon stays. The sidebar shows the new name above your pinned folders and the version beside Settings.
- **Keep your setup.** On first launch Wclar imports settings, tags, pins, workspaces, saved windows, update preferences and rename recovery records from `%USERPROFILE%\.panescout` into `.wclar`. Compatible search indexes and folder sizes can be reused.
- **Restore more of your workspace.** Saved tabs remember search terms, scope, column filters, sorting, scroll position and up to 256 selected items per tab.
- **Manage transfers.** Reorder or cancel waiting tasks. Before retrying a copy or move, Wclar checks whether the source was replaced. Right-click a folder to paste into it, or press Ctrl+Shift+V to paste shortcuts in the current folder.
- **See more file details.** Add columns for media, owner, space on disk and cloud sync status. Wclar requests extra properties as needed. Press Alt+Shift+P for the details pane.
- **Use familiar shortcuts.** Ctrl+Shift+9 switches to compact details and Ctrl+Shift+6 restores normal spacing. Ctrl+Space toggles one item without clearing other selections. Shift+F10 also works in the sidebar.

**Upgrading** — In PaneScout v0.9.0 or later, open Settings → Software update. Updates keep your current executable name so shortcuts work. The two EXE downloads are identical. New users only need `Wclar.exe`. For v0.8.1 or earlier, launch it beside your old `Data` folder.

### 中文说明

- **PaneScout 正式更名为 Wclar**。保留原图标，在左上角显示产品名，左下角设置旁可查看版本。
- **沿用原来的配置**。首次启动会从 `%USERPROFILE%\.panescout` 向 `.wclar` 导入设置、标签、固定目录、工作区、保存的窗口、更新偏好和批量改名恢复记录，并尽量复用搜索索引和文件夹大小缓存。
- **恢复工作现场**。工作区可保留搜索词、搜索范围、列筛选、排序和滚动位置，每个标签页最多恢复 256 个选中项。
- **管理传输队列**。支持调整等待顺序、取消排队任务。重试复制或移动前会检查源文件是否被同名文件替换。右键文件夹可直接粘贴到该目录，Ctrl+Shift+V 在当前目录创建快捷方式。
- **按需查看文件详情**。可添加媒体信息、所有者、占用空间和云盘同步状态等列。按 Alt+Shift+P 打开详细信息窗格。
- **补齐常用快捷键**。Ctrl+Shift+9 切换紧凑详细信息，Ctrl+Shift+6 恢复正常行距。Ctrl+空格切换焦点项的选中状态并保留其他选择，侧栏也可用 Shift+F10 打开右键菜单。

**升级方式** — PaneScout v0.9.0 起可在「设置 → 软件更新」中升级，原文件名不变，已有快捷方式仍可使用。两个 EXE 内容完全相同，首次下载只需选择 `Wclar.exe`。v0.8.1 或更早版本请将新版程序放在原来的 `Data` 文件夹旁运行。

## v0.9.5

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v0.9.5/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

### English

- **Reuse folder sizes across panes and windows.** On local NTFS drives with a readable change journal, PaneScout checks saved sizes when you return or restart. It reuses unchanged branches and updates parent totals when a subfolder changes.
- **Keep completed work.** Scanning a parent saves its subfolder totals, even if you stop partway through. Unverified sizes stay blank. The new database is limited to 32 MiB and builds the folder tree on demand after upgrading.
- **Reconnect USB drives.** Tabs can return to the same drive even if its letter changes, provided PaneScout can identify the volume. This PC also opens Phones & cameras and Network.
- **Return from Network.** Fixed unresponsive file lists after leaving Network. Save servers and shares to Quick access, press Esc to cancel an address lookup or Alt+Up to go from a share to its server.
- **Pick up where you left off.** Pin tabs to prevent accidental closure and optionally restore windows and tabs at startup. Alt+Down opens history and typed paths. Ctrl+Shift+E locates the current folder in the sidebar.
- **Choose a view with Ctrl+Shift+1–9.** Switch among four icon sizes, list, details, tiles, content and compact details. Folder templates show dimensions for pictures and duration for music.
- **Retry one failed transfer.** Check the destination in Tasks and choose Retry selected. PaneScout blocks conflicting operations on busy paths and tries to recover color tags after moves or renames in other apps.

**Upgrading** — From v0.9.0 or later, open Settings → Software update. On earlier versions, close PaneScout and replace the EXE in its original folder. Keep any existing `Data` folder for the first launch.

### 中文说明

- **双栏和多窗口复用文件夹大小**。在可读取变更日志的本地 NTFS 盘上，重新进入目录或重启程序后会先核对缓存。子目录有变化时，复用未变分支，只更新受影响的部分并向上汇总。
- **中断扫描也保留已算好的子目录**。统计父目录时会保存子目录大小，反过来也能复用。未核实的大小保持空白。新版数据库上限为 32 MiB，升级后首次访问会按需重建目录树。
- **重新接入 U 盘后恢复原位置**。能唯一识别原磁盘时，即使盘符改变，标签页也能回到原目录。「此电脑」新增「手机和相机」与「网络」入口。
- **修复从网络返回后文件列表点击无响应的问题**。可将服务器或共享目录添加到快速访问。按 Esc 取消地址解析，在共享根目录按 Alt+↑ 返回服务器。
- **固定标签页，按需恢复窗口**。可在设置中开启启动时恢复上次的窗口和标签页。按 Alt+↓ 查看浏览历史和输入过的路径，按 Ctrl+Shift+E 在侧栏定位当前目录。
- **按 Ctrl+Shift+1–9 切换视图**。支持四档图标、列表、详细信息、平铺、内容和紧凑详细信息。使用文件夹模板可以直接看到图片尺寸或音乐时长。
- **单独重试失败的传输**。在「任务」里核对目标后点击「重试所选」。程序会阻止占用同一路径的冲突操作，也会尝试找回在其他应用中移动或改名后的颜色标签。

**升级方式** — v0.9.0 及以上版本可打开「设置 → 软件更新」。更早版本请关闭程序，在原目录替换 EXE，首次启动时保留已有的 `Data` 文件夹。

## v0.9.4

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v0.9.4/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

### English

- **Open another window with Ctrl+N.** Running the same EXE again also opens a window in the existing process. Each window keeps its own tabs, history and search terms. Use `PaneScout.exe --new-process` for a separate process.
- **Avoid repeat scans.** Windows in the same process share an index and file change notifications for the same search scope. Folder sizes reuse recent measurements. Start disk usage analysis twice on the same folder and both windows follow one scan. Stopping one view leaves the other running.
- **Keep changes across windows.** Tags, pinned folders and settings sync across windows. Concurrent tag edits merge, and only one process writes shared caches and checks for updates. Close other windows before installing an update.
- **Narrow down a long list.** Combine column filters and group by name, modification date, type or size. Show creation dates, attributes, dimensions and duration. Press Alt+Shift+P for details or F11 for full screen.
- **Work with Windows folders and drives.** Browse the Recycle Bin and ZIP files inside PaneScout, extract selected entries, pin drives and manage network connections. Create files from Windows templates or open a terminal in the current folder.
- **Select and rename faster.** Enable item checkboxes, invert a selection with Ctrl+I, or press Tab and Shift+Tab while renaming to edit adjacent items. In a regular folder, Ctrl+D sends the selection to the Recycle Bin without an extra PaneScout prompt. Shift+Delete still asks before permanent deletion.

**Upgrading** — From v0.9.0 or later, open Settings → Software update. On earlier versions, close PaneScout and replace the EXE in its original folder. Keep any existing `Data` folder for the first launch.

### 中文说明

- **默认单进程、多窗口**。再次运行同一个 EXE 或按 Ctrl+N 即可新建窗口。各窗口独立保留标签页、浏览历史和搜索词。需要独立进程时运行 `PaneScout.exe --new-process`。
- **减少重复扫描**。同一进程内，相同范围的极速搜索共用索引和文件变化监听，文件夹大小复用近期统计结果。两个窗口同时分析同一目录时共用一次扫描，在其中一个窗口停止，另一个仍可继续。
- **同步多窗口改动**。标签、固定目录和设置随窗口同步，同时给文件添加的不同颜色会合并保存。多个进程同时运行时，由一个进程写入共享缓存并检查更新。安装更新前请先关闭其他窗口。
- **组合筛选和分组**。点击列头下拉箭头叠加筛选条件，按名称、修改日期、类型或大小分组。可显示创建日期、属性、尺寸和时长。按 Alt+Shift+P 查看详细信息，F11 切换全屏。
- **在程序内浏览回收站和 ZIP**。可从 ZIP 中只解压选中项，固定磁盘、映射或断开网络驱动器，还可以从 Windows 模板新建文件，或在当前目录打开终端。
- **加快多选和连续改名**。支持项目复选框和 Ctrl+I 反向选择。原地改名时按 Tab 或 Shift+Tab 确认并编辑相邻项。在普通文件夹按 Ctrl+D 移入回收站时，PaneScout 不再额外询问。Shift+Delete 永久删除仍需确认。

**升级方式** — v0.9.0 及以上版本可打开「设置 → 软件更新」。更早版本请关闭程序，在原目录替换 EXE，首次启动时保留已有的 `Data` 文件夹。

## v0.9.3

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v0.9.3/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

### English

- **Keep browsing when a shell extension stalls.** PaneScout loads Windows context menu extensions in a separate process. An eight-second timeout applies while loading the menu, so it won’t interrupt an open menu or a file operation. Press Shift+F10 to open the Windows menu directly.
- **Use your preferred archive tool.** Right-click files or folders to find detected installations of WinRAR, 7-Zip and Bandizip alongside Compress to ZIP. Open the tool’s options or create an archive directly. Quick compression picks a numbered name when the target already exists.
- **Search large indexes faster.** PaneScout skips folders that cannot contain a match and avoids sorting results that are already in order. Existing indexes work without a rebuild.
- **Reduce work while browsing.** Icon and thumbnail caches now evict the least recently used entry without scanning the entire cache. Glass effects skip unnecessary drawing. Rapid view changes are saved together, including the last change before you close the window.
- **Smaller portable download.** This release keeps the single EXE and prioritizes speed in search, folder scanning and rendering code.

**Upgrading** — In v0.9.0 or v0.9.2, open Settings → Software update. On earlier versions, close PaneScout and replace the EXE in its original folder. Keep any existing `Data` folder for the first launch.

### 中文说明

- **修复 Windows 右键扩展卡住主窗口的问题**。扩展由独立进程按需加载，等待超过 8 秒会停止本次加载。已经打开的菜单和正在执行的文件操作不受这个时限影响。按 Shift+F10 可直接打开 Windows 菜单。
- **右键直接使用常用压缩软件**。选中文件或文件夹后，「压缩为 ZIP」旁会列出检测到的 WinRAR、7-Zip 和 Bandizip。支持多选、打开压缩选项和快速打包。快速压缩遇到同名文件会自动加编号。
- **加快大索引搜索**。跳过确定不匹配的目录，已排好序的结果无需重复排序。升级后可继续使用已有索引，无需重建。
- **减少浏览时的重复计算**。图标和缩略图缓存满时，直接淘汰最久未使用的项目。玻璃效果减少了不必要的绘制。连续切换视图、排序或调整显示列时合并保存，关闭窗口前也会保存最后一次修改。
- **缩小便携版体积**。继续采用单个 EXE，搜索、目录扫描和界面绘制等高频操作优先保证速度。

**升级方式** — v0.9.0 和 v0.9.2 可打开「设置 → 软件更新」。更早版本请关闭程序，在原目录替换 EXE，首次启动时保留已有的 `Data` 文件夹。

## v0.9.2

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v0.9.2/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

### English

- **Return to search results.** After opening a folder in indexed search, Back restores the query, scope, sort order, selection and scroll position. A quick return can reuse the in-memory index.
- **Choose a view for each folder.** Hold Ctrl and scroll to switch between Details and three icon sizes. See Windows file icons and on-demand thumbnails. Downloads groups items by date modified in Details. Turn grouping off in View.
- **Navigate with the mouse.** Use the side buttons for Back and Forward. Middle-click a folder to open a tab or a tab to close it. Drag tabs to reorder or detach them, reorder pinned folders, and use the arrows in the address bar to browse subfolders.
- **Work with selections.** F2 renames a single item in place and opens batch rename for multiple items. Open multiple items or view their combined properties. Cut items fade until the clipboard changes.
- **Drag, drop and undo.** Drop files onto folders, tabs or pinned locations. Hold Ctrl to copy, Shift to move or Alt to create shortcuts. Ctrl+Z and Ctrl+Y undo and redo supported operations, including restoring eligible items from the Recycle Bin.
- **Control transfers.** Pause, resume or cancel copies and moves. Large regular file copies to new destinations show speed and estimated time remaining. Folder operations use progress reported by Windows.
- **Preview more formats.** Press Space to flip through PDFs, preview images or play audio and video with the codecs available on your system.
- **Update more reliably.** PaneScout rechecks the downloaded package before installation and attempts to restore the previous version if the new window fails to start after an update.

**Upgrading from v0.9.0** — Open Settings → Software update. For earlier versions, close PaneScout and replace the EXE in its original folder. Keep any existing `Data` folder for the first launch.

### 中文说明

- **修复极速搜索后退丢失结果的问题**。从结果进入文件夹后，后退可恢复搜索词、范围、排序、选中项和滚动位置。短时间内返回还能复用内存中的索引。
- **每个目录可单独设置视图**。按住 Ctrl 滚动鼠标，在详细信息与三档图标之间切换。文件使用 Windows 图标，缩略图按需加载。「下载」默认在详细信息视图中按今天、昨天、上周等时间段分组，可在「视图」中关闭。
- **用鼠标快速导航**。侧键后退和前进，中键点击文件夹新开标签页，点击标签页则关闭。可拖动标签页排序或拖出独立窗口，调整固定目录顺序，点击地址栏箭头展开子目录。
- **原地改名与多选操作**。单选按 F2 直接编辑名称，多选按 F2 批量改名。支持一次打开多个项目或查看合并属性。剪切中的项目会淡化，改为复制后恢复显示。
- **拖放与撤销**。可将文件拖到文件夹、标签页或固定目录。按住 Ctrl 复制、Shift 移动、Alt 创建快捷方式。Ctrl+Z 撤销、Ctrl+Y 重做，支持从回收站还原符合条件的项目。
- **控制文件传输**。复制和移动可暂停、继续或取消。复制普通大文件到无同名文件的目标时，显示速度和预计剩余时间。文件夹操作显示 Windows 提供的进度。
- **扩展快速预览**。按空格可翻阅 PDF、查看图片或播放音视频，具体格式取决于系统解码器。
- **改进更新失败处理**。安装前再次核对更新包，更新并重启后若新窗口未能正常启动，程序会尝试恢复上一版本。

**从 v0.9.0 升级** — 打开「设置 → 软件更新」即可。更早版本请关闭程序，在原目录替换 EXE，首次启动时保留已有的 `Data` 文件夹。

## v0.9.0

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v0.9.0/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

### English

- **Find what takes up space.** One scan shows folder sizes, the 200 largest files, file types and cleanup suggestions. Filter large files by size or open a category to inspect individual files. Nothing is deleted automatically.
- **Reuse recent results.** Switch views without another scan. Return to a recently analyzed folder to reuse its results, or press F5 to refresh.
- **See what was skipped.** Review full paths and reasons, copy paths, retry selected unreadable folders or rescan everything. Links and reparse points are listed separately to avoid double counting.
- **Update in place.** The sidebar shows your installed version. PaneScout checks daily by default and shows a red dot when an update is available. Under Settings → Software update, read the notes, skip a version, download and restart, or opt into installation on exit. PaneScout verifies the signed manifest and the EXE's SHA-256 before installation.
- **Keep your data across upgrades.** Settings, tags, workspaces, indexes, recovery records and update files now live under `%USERPROFILE%\.panescout`. Copies of PaneScout run by the same Windows user share this folder.

**Upgrading from v0.8.1 or earlier** — Close PaneScout and replace only `PaneScout.exe` in its original folder. Leave `Data` beside it for the first launch. PaneScout imports your data when it creates the new profile and keeps the originals. Future updates are available in Settings. The app reads `update.json` automatically.

### 中文说明

- **重做空间分析**。一次扫描就能查看目录占用、最大的 200 个文件、文件类型和清理建议。可按大小筛选，双击分类查看具体文件。清理建议只列出待检查的文件，不会自动删除。
- **减少重复扫描**。切换分析视图无需重扫，返回刚分析过的目录时可复用近期结果。需要最新数据时按 F5 刷新。
- **查看跳过的项目**。明细列出完整路径和跳过原因，可复制路径、重试选中且无法读取的目录，或重新扫描全部。链接与重解析点单独列出，避免重复统计。
- **新增软件更新**。左下角「设置」旁显示当前版本。默认每天检查一次，发现新版时显示红点。打开「设置 → 软件更新」可查看更新说明、跳过此版、下载并重启，也可开启「自动下载，退出时安装」。安装前会验证更新清单签名和 EXE 的 SHA-256。
- **统一保存用户数据**。设置、标签、工作区、索引、恢复记录和更新缓存都放在 `%USERPROFILE%\.panescout` 下。同一 Windows 用户运行不同位置的 PaneScout 时共用这些数据。

**从 v0.8.1 或更早版本升级** — 关闭程序，在原目录只替换 `PaneScout.exe`，首次启动时保留旁边的 `Data` 文件夹。程序首次创建用户目录时会导入旧数据并保留原文件。后续可在设置中更新，无需手动下载 `update.json`。

## v0.8.1

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v0.8.1/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

### English

- **Rounded window corners** scale with your display. The dimmed backdrop follows the same outline when you open a dialog. Maximize the window to use the full work area, then restore it to bring the rounded corners back.
- **A shorter sidebar at startup** keeps tags, tools and workspaces in view. PaneScout still opens on the drive overview. Open a drive or a folder such as Desktop or Downloads from there to expand **This PC** and highlight your destination.
- **Organize files from the tag view.** Select items from different folders and right-click to copy, move or rename them together. **F2** also opens the rename dialog. The temporary basket and its **Ctrl+B** and **Ctrl+Shift+B** shortcuts have been removed.
- **Delete in a tag view** removes the current color. In **All tags**, it clears all colors from the selection. Both actions keep the original files.

**Upgrade** — Close PaneScout and replace only `PaneScout.exe`. Keep the adjacent `Data` folder to retain tags, settings, workspaces and indexes.

### 中文说明

- **窗口圆角**随系统缩放比例调整，打开弹窗时遮罩贴合主窗口轮廓。最大化时四角贴边，还原后恢复圆角。
- **启动时折叠左栏「此电脑」**，给标签、整理工具和工作区留出更多空间。主页仍显示磁盘总览。点击磁盘或桌面、下载等常用文件夹，左栏会自动展开并高亮对应位置。
- **跨目录批量操作移到标签页**。选中来自不同目录的项目，右键即可统一复制、移动或改名，也可以按 **F2** 改名。移除暂存篮和对应的 **Ctrl+B**、**Ctrl+Shift+B** 快捷键。
- **在标签页按 Delete** 只移除当前颜色。在「所有标签」中按 Delete 会清除选中项的全部颜色，两种操作都会保留原文件。

**升级方法** — 关闭 PaneScout，只替换原目录中的 `PaneScout.exe`，保留旁边的 `Data` 文件夹即可沿用标签、设置、工作区和索引。

## v0.8.0

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v0.8.0/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

### English

- **Color tags** bring files and folders from different locations into one view. Right-click a selection to apply one or more of seven colors. Click a color or **All tags** in the sidebar to open items or reveal their original folders. Removing a tag leaves the file intact.
- **Tags follow moves and renames** made in PaneScout, including items inside a renamed folder. Tags are stored locally by path. If another app moves or renames an item, tag it again at its new location.
- **Wallpaper and transparency** are under **Settings → Appearance**. Choose one image for the entire window and adjust the sidebar, top bar and content area independently. Keep the original image in place. PaneScout saves only its path.
- **Interface** changes include a fixed Settings button at the bottom left, a collapsible tag list with more space between rows and fonts matched to the interface language. Dragging a transparency slider no longer leaves trails.
- **Windows 10 x64** now targets version 1607 and later, with a focus on LTSC 2019 and 2021. Older systems can use per-monitor DPI scaling, standard animation timers and Windows compressed folders when system tar is missing. Testing on 1607 and both LTSC versions is still pending.

**Upgrade** — Close PaneScout, replace `PaneScout.exe` and keep the adjacent `Data` folder to retain settings, workspaces and indexes.

### 中文说明

- **七色标签**让分散在不同目录的文件和文件夹集中显示。右键可为多个项目同时添加一种或多种颜色。点击侧栏颜色或「所有标签」，即可打开项目或定位到原目录。移除标签会保留原文件。
- **标签跟随移动和改名**。在 PaneScout 中移动或重命名文件夹时，里面的文件标签也会更新。标签按路径保存在本机，使用其他程序移动或改名后，需要在新位置重新打标。
- **壁纸与透明度**可在「设置 → 外观与壁纸」中调整。一张图片铺满整个窗口，侧栏、顶栏和内容区的透明度可单独调节。程序只保存图片路径，请保留原图。
- **界面优化**。设置按钮固定在左下角，标签列表可以折叠，行距与侧栏其他项目一致。界面字体随语言切换，修复了拖动透明度滑块时留下残影的问题。
- **Windows 10 x64** 最低兼容目标调整为 1607，重点适配 LTSC 2019 和 2021。为旧系统调整了多屏缩放和动画计时方式。缺少系统 tar 时，可使用 Windows 自带的压缩文件夹功能创建 ZIP。1607 和这两个 LTSC 版本仍需实机验证。

**升级方法** — 关闭 PaneScout，替换原目录里的 `PaneScout.exe`，保留旁边的 `Data` 文件夹即可沿用设置、工作区和索引。

## v0.7.2

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/Wclar/releases/download/v0.7.2/PaneScout.exe)**

### English

- **Dialogs** now open over a dimmed PaneScout window. Click the shaded area to dismiss Settings, Advanced Search, Create, Rename, Batch Rename or Save Workspace without clicking through to the file list. Settings take effect immediately. Dismissing a search leaves it unsubmitted.
- **Settings and Advanced Search** fade in and out with the backdrop. The dialogs stay centered over the window that opened them and respect the Windows animation setting.
- **Large folders on local NTFS drives** can reuse size data for up to 98,304 directories per tree, up from 8,192. PaneScout checks the change journal and updates affected directories after file edits and common subfolder additions or deletions. Moving a folder or losing journal history can still require a full scan.
- **Folder size caching** keeps the same 2 MiB budget for paths and directory records. When space runs low, PaneScout drops older details first so recently calculated totals can stay visible. If files change during a scan, the Size column stays blank until the result is verified.

**Windows x64 update** — Close PaneScout, replace `PaneScout.exe` in the existing directory and keep `Data` to retain settings and search indexes. PaneScout rebuilds the folder size cache on demand after upgrading.

### 中文说明

- **弹窗遮罩**覆盖当前 PaneScout 窗口。打开设置、条件搜索、新建、重命名、批量重命名或保存工作区后，点击阴影即可关闭弹窗，不会误触下方的文件或按钮。已修改的设置仍然生效，未提交的搜索不会执行。
- **设置和条件搜索**在当前窗口居中显示，打开和关闭时与遮罩一起淡入淡出，并遵循 Windows 的动画设置。
- **本地 NTFS 大目录**的单棵目录树缓存上限从 8,192 个目录提高到 98,304 个。PaneScout 会核对变更日志，修改文件、增删子文件夹时通常只需更新受影响的目录。移动文件夹或日志记录不完整时，仍可能需要重新扫描。
- **文件夹大小缓存**的路径和目录记录仍共用 2 MiB 预算。空间不足时优先释放旧明细，尽量保留已算出的大小。扫描期间有文件变化时，大小栏会留空，核验后再显示。

**Windows x64 升级方法** — 关闭 PaneScout，替换原目录中的 `PaneScout.exe`，保留 `Data` 文件夹即可沿用设置和搜索索引。升级后，程序会按需重建文件夹大小缓存。

## v0.7.1

### English

- **Multiple windows** now merge changes to pinned folders, workspaces and preferences. Returning to a window refreshes its pins and workspaces.
- **Folder sizes** can survive a restart on local NTFS drives. PaneScout checks the Windows change journal before reusing a total. Changed or unverifiable folders follow your usual calculation mode. The first calculation after upgrading rebuilds the size cache.
- **Quick Preview** runs one task per window and keeps only the latest pending selection. Supported image decoders can stop work when you switch files.
- **Network folders** drop totals after 60 seconds. Visible folders refresh automatically if you enable network calculation in Smart or Automatic mode. Manual calculation remains the default for network locations.
- **Workspaces** saved in Downloads now remember how you sorted regular folders. Leaving Downloads restores that order even after restarting.

**Windows x64 update** — Close PaneScout, extract `PaneScout-v0.7.1-win-x64.zip` into the existing directory and keep `Data` to retain settings and search indexes.

### 中文说明

- **多窗口设置**按本次改动合并保存，避免覆盖其他窗口的固定目录、工作区和偏好设置。切回窗口时会同步固定目录和工作区。
- **文件夹大小**支持在本地 NTFS 磁盘上跨重启复用。PaneScout 会先核对 Windows 变更日志，目录有变化或无法核实时按原设置重新统计。升级后首次统计会重建大小缓存。
- **快速预览**每个窗口最多同时处理一个任务，只保留最后一次待处理的选择。切换文件时，支持取消的图片解码器会提前停止。
- **网络目录**的大小在 60 秒后过期，默认仍需手动计算。在智能或自动模式下启用网络目录统计后，可见目录会自动更新。
- **工作区排序**会同时记住“下载”和普通目录的排序方式。保存并重新打开工作区后，离开“下载”即可恢复原来的排序。

**Windows x64 升级方法** — 关闭 PaneScout，将 `PaneScout-v0.7.1-win-x64.zip` 解压到原目录，保留 `Data` 文件夹即可沿用设置和搜索索引。

## v0.7.0

### English

- **Folder sizes** now appear in the file list. Smart mode measures visible folders on SSDs after scrolling stops. Hover over a folder on a hard disk or right-click to calculate its size. Network and removable drives default to manual calculation.
- **The Size column stays blank** while a total is pending, incomplete or awaiting verification. An empty folder shows `0 B` once confirmed. You can clear the size cache in **Settings → Folder sizes**.
- **Downloads** shows files and folders together, most recently modified first. Leaving Downloads restores the previous sort order for regular folders.
- **Settings** opens from the sidebar gear, the More menu or `Ctrl+,`. Switch between English, Simplified Chinese and Traditional Chinese without restarting, or follow the Windows display language. You can also adjust hidden items, file extensions and list density.

**Updating on Windows x64** — Close PaneScout, extract `PaneScout-v0.7.0-win-x64.zip` into the existing folder and keep the `Data` folder to retain your settings and indexes.

### 中文说明

- **文件夹大小**直接显示在文件列表中。智能模式下，固态盘在滚动停止后自动统计可见文件夹，机械盘在鼠标悬停时统计。网络目录和可移动磁盘默认手动统计，也可以右键计算文件夹大小。
- **大小栏只显示完整结果**。未统计、统计中、结果不完整或缓存待核实时，单元格留空。确认文件夹为空后显示 `0 B`。可在“设置 → 文件夹大小”中清空缓存。
- **下载目录**默认按修改日期从新到旧混排文件和文件夹。离开“下载”后，恢复原先的普通目录排序。
- **设置面板**可通过左栏齿轮、“更多”菜单或 `Ctrl+,` 打开。界面默认跟随 Windows 显示语言，也可以即时切换简体中文、繁體中文和英文，无需重启。面板还支持调整隐藏项目、文件扩展名和紧凑列表。

**Windows x64 升级方法** — 关闭 PaneScout，将 `PaneScout-v0.7.0-win-x64.zip` 解压到原目录，保留 `Data` 文件夹即可沿用设置和索引。

## v0.6.0

First public release of PaneScout for Windows x64. The interface is in Simplified Chinese.

- Browse folders in two independent panes, restore saved workspaces and preview images or text.
- Filter the current list, combine conditions for a recursive search or use a local filename index with pinyin initials.
- Collect files in a basket, compare directories, inspect disk usage and review batch renames.
- Create ZIP archives and use supported Windows archive components for extraction.
- Ship the application icon, PaneScout window titles, versioned Windows executable and MITNC-1.0 license together.

### 中文说明

PaneScout 首个公开版本，适用于 Windows x64。支持双栏与工作区、即时预览、拼音首字母搜索、组合条件筛选、暂存篮、目录对比、空间分析、批量改名和压缩解压。更新时保留程序旁的 `Data` 目录。
