# Wclar architecture

Wclar is a native C++20 application. Each top-level Win32 window owns a `Window` instance with two panes. Each pane keeps its own tabs, navigation history, sort order and selection. The window thread runs the message loop and owns the controls.

| Directory | Responsibility |
| --- | --- |
| [app](../src/app) | Process startup, window lifetime, per-user JSON settings and workspaces |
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
- **Indexed search** keeps a catalog per root, persists it under `%USERPROFILE%/.wclar/Index` and checks cached data against the volume. Full-volume NTFS enumeration and journal updates depend on access and volume support. Directory walking and change notifications cover other cases.

## Folder size cache

A single size worker batches requests for the same volume and visibility settings. It checks the NTFS change journal once per batch and looks up visible folders by volume serial number and file ID. The Windows WinSQLite component stores a directory's parent ID, direct file bytes, recursive total and update state. The UI reads only the in-memory totals. Its path cache and the database page cache each target 1 MiB, excluding working buffers and runtime overhead.

Changed directories need enumeration. Ancestors with changed descendants can reuse their direct bytes and untouched branches. A postorder traversal commits completed descendants even if navigation cancels a request. The worker saves the journal checkpoint and tree changes together. Missing journal coverage invalidates the affected scope. If the store or journal is unavailable, measurement falls back to directory traversal.

The database is capped at 32 MiB and 30,000 independent roots. Eviction removes whole old trees. The database can use a temporary rollback journal while writing. The legacy totals.bin has no parent links and is ignored. Clearing the folder size cache removes both formats.

## Local files

The data directory is `.wclar` under the Windows profile folder (`FOLDERID_Profile`). On creation, Wclar imports user data from `.panescout` or, for older installations, the `Data` directory beside the executable. The startup mutex serializes the import. Wclar stages settings before publishing the new profile. It can hard-link immutable index snapshots and move a clean folder size database without copying either cache. Executables and lock files stay behind. `settings.json` holds preferences, tags, pins and workspaces. `Index/*.mfi` contains search catalogs and `FolderSize/tree.db` stores folder totals. Batch rename can write a recovery record in `Recovery` before renaming items. These files can include private file names and paths. The release workflow publishes the license-bearing `Wclar.exe` and a signed `update.json` manifest.

## Software updates

WinHTTP runs on demand on a worker thread. Windows CNG verifies the ECDSA P-256 signature and SHA-256 digest. The client derives the download path from a numeric version and the fixed release repository. `Updates` holds options, the manifest, the staged executable and one previous copy. For installation, that copy checks the parent image and package, waits for the app to exit and replaces the original. An explicit restart restores the saved tabs and pane layout. A failed launch restores the previous executable.
