# Rock Band Songs Manager 360

A planned desktop application for organising a Rock Band Deluxe song library and comparing it with an Xbox 360 running Aurora.

**Status — design stage.** The [first milestone](ROADMAP.md) covers importing, browsing and comparing songs. There is no application download yet.

## How it will work

1. Install the application locally. On first launch, choose a separate folder for song packages on a local disk or network share. The catalogue and settings stay on your computer.
2. Drop in folders, Xbox packages or archives. Review the import summary, then copy unique packages into the library. The original files stay where they are.
3. Search and sort individual songs by artist, title, instrument difficulty and other metadata. Open a duplicate indicator to compare the packages containing that song.
4. Connect to Aurora over FTP and compare filenames and sizes. Download selected unknown packages for identification and import.
5. Mark songs or artists for sync and preview the complete packages needed to transfer them.

**Songs are the unit of selection. Packages are the unit of transfer and removal.** Marking one song in a 12-song pack will show the other 11 songs and the size of the full pack before any transfer. The first milestone leaves the Xbox unchanged.

## Platforms and tools

Linux and Windows are the primary desktop targets. macOS builds will be experimental until someone can exercise the application on a Mac.

The planned stack is C++17, Qt 6 Widgets, CMake, SQLite, libcurl and 7-Zip for archives. The existing [Rock Band DTA Inventory](https://github.com/gbestwick/rockband-dta-inventory) project provides the starting point for package and metadata scanning.

See the [design](DESIGN.md) for storage, comparison rules and the desktop workflow, and the [roadmap](ROADMAP.md) for release boundaries.

## Licence

Rock Band Songs Manager 360 is licensed under the [GNU General Public License, version 3 only](LICENSE) (`GPL-3.0-only`).
