# PaneScout architecture

PaneScout is a native C++20 application. Each top-level Win32 window owns a `Window` instance with two panes. Each pane keeps its own tabs, navigation history, sort order and selection. The window thread runs the message loop and owns the controls.

| Directory | Responsibility |
| --- | --- |
| [app](../src/app) | Process startup, window lifetime, portable JSON settings and workspaces |
| [ui](../src/ui) | Window layout, glass rendering, commands, Shell menus, search dialog and tool views |
| [filesystem](../src/filesystem) | Directory enumeration, recursive search, sorting and change notifications |
| [search](../src/search) | Indexed name matching, query parsing, volume enumeration and change tracking |
| [operations](../src/operations) | File transfers, renames, archive extraction, directory comparison and space analysis |
| [preview](../src/preview) | Text reading and image decoding with Windows Imaging Component |
| [resources](../resources) | Manifest, dialogs, version information and application icons |

## From path to file list

A pane starts a scan for its current tab. Workers queue batches and notify the window with `DirectoryReady`. The pane stores the entries and builds a filtered order for the virtual list. The list requests text for visible rows. Starting a new scan cancels the previous one.

## Three search paths

- **Filter** matches the names already held by the pane.
- **Conditional search** enumerates the directory tree on demand. It can filter by name, extension, size and modification date.
- **Indexed search** keeps a catalog per root, persists it under `Data/Index` and checks cached data against the volume. Full-volume NTFS enumeration and journal updates depend on access and volume support. Directory walking and change notifications cover other cases.

## Local files

The executable location determines the data directory. `Data/settings.json` holds view settings, pins and workspaces. `Data/Index/*.mfi` contains the search catalog. Batch rename can write a recovery record in `Data/Recovery` before renaming items. These files can include private file names and paths. The release workflow uploads only `PaneScout.exe`, which embeds the license.
