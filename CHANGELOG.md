# Changelog

## v0.8.1

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/PaneScout/releases/download/v0.8.1/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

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

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/PaneScout/releases/download/v0.8.0/PaneScout.exe)** · [Website / 官网](https://panescout.whyyzs.de/)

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

**[Download / 下载 PaneScout.exe · Windows x64](https://github.com/wangh00/PaneScout/releases/download/v0.7.2/PaneScout.exe)**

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
