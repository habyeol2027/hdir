# HDir

**English** | [한국어](README.ko.md)

HDir is a fast, small file manager for Windows with two or four panels, made to be used from the keyboard as well as
with the mouse. It is a single `hdir.exe` of about 5 MB: nothing to install, and no administrator rights needed.
It runs on 64-bit Windows 10 and 11.

![HDir with two panels: documents on the left, thumbnails of pictures on the right](docs/images/two-panels.en.png)

## Features

**Files and folders**
- Two panels, or four, each with tabs, a sidebar, and columns that can be turned on, off and resized
- "This PC" and "Favorites" in the sidebar open as lists of the drives and of your favorite folders. Opening a favorite leaves the folder tree as it is, unless you choose otherwise in Settings
- Copy, move, rename and delete in the background, with undo (`Ctrl+Z`)
- Rename many files at once, with counters, dates and regular expressions, and see the result first
- Quick filter, favorites, recent folders, thumbnails, and the Git status of files (needs Git)

Undo cannot bring back what was deleted permanently or overwritten, nor changes inside a ZIP file or on a server.

![Four panels: documents, pictures, a project with its Git status, and backups](docs/images/four-panels.en.png)

**Finding**
- *Find on this PC* (`Ctrl+Shift+F`): files and folders of all drives by name, as you type
- *Search for files* (`Ctrl+F`): below a folder, by name, by the text inside, by size and by date
- Wildcards such as `*.txt`, and the first consonants of Korean names

![Find on this PC: the files whose names hold "quarterly report"](docs/images/find-on-this-pc.en.png)

**Viewing and comparing**
- Viewer (`F3`) and preview in a panel (`Ctrl+Q`): text, code in color, hexadecimal, images, PDF, and the text of
  Hangul documents (HWP, HWPX)
- With four panels, the preview is beside or below the files, and there can be two of them
- Compare two folders and bring them in line, or compare the text of two files and edit both
- Disk usage, and checksums: SHA-256, SHA-512, SHA-1, MD5 and CRC-32

![Four panels in the dark theme, two of them previews: a picture and code in color](docs/images/preview.en.png)

**Archives**
- Open archives like folders: ZIP, also with a password, and 7z, RAR and TAR
- Make ZIP files, add to them, and delete from them

7z, RAR and TAR are read with a part of Windows itself, so older versions of Windows know fewer of them.

**Servers**
- SFTP, FTPS and FTP in a panel. SFTP uses the OpenSSH client of Windows
- Passwords are saved only if you want it, in the Credential Manager of Windows

**Appearance**
- Light, dark and six more themes, three designs, and a toolbar you arrange yourself
- English, Korean, German, Spanish, French, Mongolian, Russian, Japanese, and Simplified and Traditional Chinese

## Keyboard shortcuts

`F1` shows all of them, also in the windows of the tools.

| Key | Command |
|---|---|
| `Tab` | Switch panel |
| `F3` / `F4` | View / Edit |
| `F6` / `Shift+F6` | Copy / Move to the other panel |
| `F7` | New folder |
| `F8` / `Shift+F8` | Delete / Delete permanently |
| `F2` / `Ctrl+M` | Rename / Rename multiple files |
| `Insert`, `Space` | Mark |
| `Ctrl` + `+` / `Ctrl` + `-` | Select / deselect by pattern |
| `Ctrl+I` | Invert the selection |
| `Ctrl+Z` | Undo |
| `Ctrl+T` / `Ctrl+W` | New tab / Close the tab |
| `Ctrl+L` | Type a path |
| `Ctrl+S` | Quick filter |
| `Ctrl+D` / `Alt+↓` | Favorites / Recent folders |
| `Ctrl+E` | Find files and folders |
| `Ctrl+F` / `Ctrl+Shift+F` | Search for files / Find on this PC |
| `Ctrl+Q` / `Ctrl+Shift+Q` | Preview / Four panels |
| `Shift+F2` / `Ctrl+F2` | Compare folders / Compare text |
| `Alt+F5` / `Alt+F9` | Compress to ZIP / Extract archives |
| `Ctrl+K` | Connect to a server |
| ``Ctrl+` `` | Open a terminal here |
| `F5` | Refresh |
| `F10` | Menu |

## Find on this PC

The first time, HDir reads the names of all files and keeps them in a list on this computer. After that it finds files at
once, and checks in the background for what has changed.

- Changes are followed while the window is open. USB and network drives are read again when the window opens or with `F5`.
- Network drives are left out until you turn them on in the menu of the drive button.
- Folders you have no permission for do not appear.
- With about 900,000 files, the list takes about 45 MB on the disk. The program uses about 100 MB of memory while the
  window is open, and more for a moment while it checks for changes.
- *Settings > Delete the file list of this PC* removes the list.

## Where HDir keeps its data

| What | Where |
|---|---|
| Settings | `%APPDATA%\HDir\hdir.ini` |
| File list of *Find on this PC* | `%LOCALAPPDATA%\HDir\index` |
| Saved server passwords | Credential Manager of Windows |

**Portable use:** put a file named `hdir.ini`, which may be empty, next to `hdir.exe`. The settings then stay there, and the
file list goes into the folder `hdir-index` beside it.

## Command line

```
hdir.exe [left folder] [right folder] [--config file]
```

## Building

You need Windows, [CMake](https://cmake.org) 3.20 or later, [Ninja](https://ninja-build.org), and a C++20 compiler. HDir is
developed with MinGW-w64 GCC 13.

| Command | Result |
|---|---|
| `build.bat` | `build\hdir.exe` |
| `ctest --test-dir build` | Runs the tests |
| `release.bat` | Builds, tests, and packs `build\HDir-<version>-x64.zip` |

| Folder | Content |
|---|---|
| `src/core` | The engine, without any window code |
| `src/core/lang` | The translations |
| `src/ui` | The windows |
| `tests` | The automatic tests |
| `third_party/zlib` | zlib, the only library that is included |

## License

[MIT](LICENSE.txt). The notices for the software contained in `hdir.exe` are in
[THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).
