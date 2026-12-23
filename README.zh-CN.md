<p align="center"><img src="resources/icons/PaneScout.png" width="104" alt="PaneScout"></p>
<h1 align="center">PaneScout</h1>
<p align="center">轻量便携的 Windows 文件管理器，支持双栏浏览、极速搜索和批量整理。</p>
<p align="center">
  <a href="https://github.com/wangh00/PaneScout/releases/latest/download/PaneScout.exe"><strong>下载 Windows x64 便携版</strong></a> ·
  <a href="README.md">English</a> ·
  <a href="docs/shortcuts.md">快捷键</a> ·
  <a href="CHANGELOG.md">更新日志</a>
</p>

![左栏打开项目目录，右栏打开交付目录](docs/images/dual-pane.png)

左栏打开项目，右栏打开交付目录。找到文件后，按 **空格** 预览，按 **Ctrl+Shift+C** 复制到对侧。点「保存工作区」，下次就能恢复两侧的标签页、路径、筛选条件、排序和分栏比例。

## 开始使用

1. 下载 [PaneScout.exe](https://github.com/wangh00/PaneScout/releases/latest/download/PaneScout.exe)，保存到任意方便打开的位置。
2. 双击 **PaneScout.exe** 即可运行，无需安装或解压。程序已内嵌[许可证](LICENSE)。
3. 从「此电脑」打开磁盘，也可以在命令行指定起始目录。

```powershell
.\PaneScout.exe "D:\项目资料"
```

**Windows x64** 最低兼容目标为 Windows 10 1607，重点适配 Windows 10 企业版 LTSC 2019（1809）和 LTSC 2021（21H2）。这三个版本仍需实机验证。推荐 Windows 10 22H2 或 Windows 11。PaneScout 与系统资源管理器并存，无需安装、登录或常驻服务。

### 语言与视图

从 v0.7.0 起，PaneScout 默认跟随 Windows 显示语言，支持简体中文、繁體中文和 English，其他语言使用英文。点击左下角的设置按钮或按 **Ctrl+,** 打开设置，选中语言后立即生效。这里也可以切换隐藏项目、文件扩展名和紧凑列表。设置保存在`%USERPROFILE%\.panescout\settings.json`。Windows 系统对话框和第三方菜单使用各自的语言设置。

在 **设置 → 外观与壁纸** 中分别调节侧栏和顶栏的透明度。选择图片后，壁纸会居中裁切铺满整个窗口，内容区也可以单独调节透明度。程序只记录图片路径，请保留原图。

### 颜色标签

选中一个或多个文件、文件夹，右键打开 **标签**，选择七种颜色中的一种。重复操作可添加其他颜色，或取消已选颜色。点击左栏的颜色或 **所有标签**，即可集中查看、打开或定位这些项目。移除标签会保留原文件。

PaneScout 将标签按路径保存在`%USERPROFILE%\.panescout\settings.json`。在 PaneScout 里移动或重命名文件夹时，里面文件的标签会一起更新。在其他程序里移动或重命名后，需要重新打标。

![在蓝色标签下查看多个目录的文件和文件夹](docs/images/tags.png)

### 文件夹大小与下载排序

在 **设置 → 文件夹大小** 中选择智能、自动、悬停、手动或关闭。智能模式在列表停稳后统计固态盘上的可见文件夹。机械盘和无法识别的本地固定盘默认悬停统计，网络目录与可移动磁盘默认手动统计。右键文件夹可计算或重新计算大小。

文件夹大小是其中所有文件的逻辑大小之和，遵循“显示隐藏项目”的设置。未统计、统计中、缓存待核实或有项目被跳过时，大小栏保持空白。确认文件夹为空后显示 `0 B`。缓存位于 `%USERPROFILE%\.panescout\FolderSize`，可以在设置中清空。空间分析和有完整文件大小的当前目录搜索索引也可提供统计结果。

重启后，PaneScout 在本地 NTFS 磁盘上先核对 Windows 变更日志，确认目录未变时复用大小。日志不可用或记录不完整时，按所选模式重新统计。网络目录大小在 60 秒后过期，在智能或自动模式中启用网络目录统计后，会按需更新可见目录。

Windows 的“下载”目录默认按修改日期从新到旧混排文件和文件夹。点击列标题可以改变排序，离开“下载”会恢复普通目录的排序。

## 找到文件

| 使用场景 | 快捷键 | 搜索范围 |
| --- | --- | --- |
| 文件就在眼前这份列表里 | **Ctrl+F** | 筛选当前列表 |
| 记得大致大小或修改时间 | **Ctrl+Shift+F** | 在当前目录及子目录中组合筛选名称、扩展名、大小、修改时间 |
| 只记得部分文件名 | **Ctrl+K** | 为当前目录及子目录建立索引，边输入边搜索 |
| 忘了存在哪个盘 | **Ctrl+Shift+K** | 搜索全部本地固定磁盘 |

![极速搜索列出各目录中的 PDF 文件](docs/images/search.png)

极速搜索匹配**文件和文件夹的名称**，支持常用汉字的拼音首字母。首次使用时会在本地建立索引，后续可以复用。卷类型和权限允许时，程序可以读取 NTFS 主文件表并利用 USN 更改日志更新索引，其他情况下通过目录遍历校准。按 **F5** 可重建当前范围的索引。每次最多显示 10,000 项。

| 输入 | 查找目标 |
| --- | --- |
| `合同 !草稿 ext:pdf,docx` | 名称含「合同」且不含「草稿」的 PDF 或 Word 文档 |
| `size:>100mb ext:zip,7z` | 大于 100 MB 的 ZIP 和 7z 压缩包 |
| `dm:today folder:` | 今天修改的文件夹 |
| `xmht` | 可以匹配「项目合同」等名称 |
| `D: "launch plan"` | 在已选范围的 D 盘中查找包含完整短语的项目 |

<details>
<summary>用条件搜索面板组合筛选</summary>

按 **Ctrl+Shift+F** 或点击筛选框右侧的放大镜。修改时间可选近 1 天、7 天、30 天或自定天数，留空的条件不限制范围。回车搜索，Esc 取消，「重置」清空所有条件。

![条件搜索面板](docs/images/filters.png)
</details>

## 整理与核对

- **跨目录整理文件**。点击侧栏里的颜色，多选后右键即可复制到、移动到或批量改名。在单色标签页按 **Delete** 只移除当前颜色，在「所有标签」中则清除选中项的全部颜色，原文件都会保留。
- **核对备份**。在双栏中打开两个目录，点「目录对比」。程序按相对路径配对，对大小相同的文件逐字节比较，可单独查看差异和单侧独有的项目。
- **预览和改名**。按空格预览常见图片和文本，多选后按 **F2** 批量改名，执行前可核对新旧名称和冲突。
- **查看磁盘占用**。「空间分析」一次扫描即可查看目录占用、最大的 200 个文件、文件类型和清理建议。点击跳过的项目可查看路径、原因，或重试无法读取的目录。统计只包含已读取文件的逻辑大小，硬链接按路径分别计入。
- **压缩与解压**。右键可创建 ZIP。系统缺少 `tar.exe` 时，由 Windows「发送到 → 压缩(zipped)文件夹」处理，进度和文件命名由系统管理。ZIP、7z、RAR、TAR、TAR.GZ 和 TGZ 能否解压取决于系统组件和压缩包本身。按 **Shift+F10** 可使用已安装的 Windows 右键扩展。

| 单栏浏览 | 图片预览 |
| --- | --- |
| [![单栏浏览](docs/images/home.png)](docs/images/home.png) | [![图片预览](docs/images/preview.png)](docs/images/preview.png) |

## 本地数据与更新

左下角「设置」旁显示正在运行的版本号。v0.9.0 起支持程序内更新，使用 v0.8.1 及更早版本的用户需要先手动替换一次 EXE。

打开 **设置 → 软件更新**，可以检查版本、查看更新说明、下载并重启。默认每天自动检查一次，有新版时设置按钮显示红点。可跳过当前版本、稍后提醒，或开启「自动下载，退出时安装」。退出安装不会自动重启。更新无需常驻服务。

程序先从官网获取签名清单，失败时访问 GitHub。下载默认直连 GitHub，选择第三方加速后才会使用 gh-proxy.com。程序用内置公钥验证清单，再核对 EXE 的大小和 SHA-256。更新缓存和上一版备份位于 `%USERPROFILE%\.panescout\Updates`。目录不可写或以管理员身份运行时，请手动更新。

PaneScout 将设置、标签、工作区、搜索索引、文件夹大小缓存和批量改名恢复记录保存在 `%USERPROFILE%\.panescout`。同一个 Windows 用户运行不同位置的程序时共用这些数据。分享 EXE 时无需附带用户数据。

从旧版升级时，先关闭程序，在原目录替换并启动 `PaneScout.exe`。首次创建 `.panescout` 时，程序会从 EXE 旁的 `Data` 导入旧数据，保留原文件。已有的 `.panescout` 不会被覆盖。

## 从源码构建

安装 Visual Studio 2022 C++ 桌面开发工具、Windows SDK、CMake 3.24 或更新版本和 Ninja。在项目根目录执行 `.\scripts\build.cmd`。生成的 x64 Release 程序位于 `dist\PaneScout.exe`，构建缓存和临时文件位于 `.cache\`。

[开发指南](docs/development.md) · [工程结构](docs/architecture.md) · [参与贡献](CONTRIBUTING.md)

## 许可证

PaneScout 按 [MIT + NO CLAUDE License（MITNC-1.0）](LICENSE) 公开源码。第 2 条排除 Anthropic 及其中定义的相关方。再分发程序或源码时请保留完整许可证。
