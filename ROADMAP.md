# Roadmap

## Milestone 1 — Build the library and compare it with Aurora

The first release should let someone organise a mixed collection, find duplicate songs and understand what is on their Xbox without changing the console.

Checked items have an initial implementation. Aurora transfers have been tested on a live console. The Windows build passed an initial hands-on run. Full Windows and packaged desktop regression testing remains open.

- [x] Set up the C++17 and Qt 6 Widgets desktop application with CMake and GitHub Actions. Produce downloadable Linux and Windows builds and an experimental macOS build.
- [x] Support local installation and a [separate library folder](DESIGN.md#installation-and-library-storage) chosen on first launch. Keep packages intact across updates and uninstallation.
- [x] Reuse the existing inventory scanner and extend metadata extraction for the [song table](DESIGN.md#metadata-available-for-sorting-and-filtering). Keep the standalone inventory tool usable.
- [x] Import loose packages, folders and archives into a local or network library. Include a preview, progress, cancellation and an error log.
- [x] Index packages and songs in local SQLite. Keep one copy of byte-identical packages, track aliases and preserve distinct versions.
- [x] Add the searchable song and package views, adjustable columns, details pane, duplicate indicators and conflict filters.
- [x] Support saved Aurora profiles, multiple scan roots, quick comparisons, cached inventories and selective downloads for identification and import.
- [x] Save song and artist selections and preview whole packages, extra songs and total transfer size.
- [x] Highlight alternative versions directly in the sync preview.
- [x] Include package upload and removal operations in the FTP component. Keep them inaccessible to the first release's scan, import and preview workflows.

### What a complete first milestone looks like

Import a folder containing a pack, an identical renamed copy inside a RAR and a distinct single that repeats a track from the pack. The library keeps two packages. The repeated track is visible in both, and the archived filename is recognised during an Xbox scan.

With the share disconnected, the last catalogue remains searchable. With the console disconnected, the last successful scan is clearly dated. An interrupted scan cannot turn an entire library into missing content. Selecting one track from a pack shows the full impact before any upload is available.

## Milestone 2 — Transfer complete packages

- [x] Skip likely local matches during downloads, with a manual override.
- [x] Upload reviewed packages to a selected console and storage location.
- [x] Provide a transfer queue with progress, cancellation, retries, verification and history.
- [x] Allow explicit removal of a complete package after showing its path and affected songs. Verify the backup and refresh the inventory after changes.
- [x] Validate upload, cancellation, rename, backup checks and removal against a live Aurora console.

## Later releases

- Named collections and playlists for repeatable sync selections.
- Library integrity checks, CSV import and export, and multiple independent libraries.
- Album artwork extraction and display.
- Song metadata editing.
## Milestone 3 — Assemble and rebuild song packages

Use the same workflow to build a new pack from several source packages or produce a replacement pack with selected songs left out.

- [x] Prototype track selection. Select packages in **Packages**, then open **Library → Plan a song package**. Review possible overlaps and uncheck the copy to omit. All tracks start included because matching artist and title can also identify different arrangements or performances.
- [ ] Save and reopen track selections using source package hashes and track identifiers. Flag missing or changed sources and conflicting song IDs or internal names before preparing an output.
- [ ] Map each selected song to its metadata, charts, audio and other referenced files. Check for missing files and shared assets, and verify supported export formats with synthetic fixtures.
- [ ] Build a new package through a supported authoring workflow and verify the resulting track list by reimporting it into an isolated library. Preserve every source package.
- [ ] Validate a two-pack merge with one overlap, a merge retaining two distinct versions of the same song, and a single-pack edit that omits a track. Test the resulting packages on Aurora before offering the normal reviewed upload flow.

## Exploratory

Direct detection and access to Xbox 360 FATX drives remains an open research item. A drive already mounted as an ordinary folder can use the normal folder scanner.
