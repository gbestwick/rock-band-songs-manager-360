# Library and console design

## Browse a large library

Use a traditional desktop window with a toolbar, a sidebar of filters, a sortable table and a details pane. The status bar shows song and package counts, storage used and the selected console's connection state. Show progress, cancellation and errors for long operations while keeping the table usable.

- **Songs** shows one row per song occurrence, including every track in a pack. Sort by artist or title, search as you type and filter by metadata. Selecting a row reveals its package, source and other tracks.
- **Packages** shows each stored file once, with its track count, size, Title ID, relative path and known filenames.
- **Duplicates and conflicts** opens the related entries side by side. Labels and icons communicate the reason even without colour.
- **Console** shows the selected Xbox inventory, comparison results, scan time and any incomplete folders. Unidentified files stay visible as packages with unknown contents.

Support keyboard navigation, multiple selection, context menus and adjustable columns. Remember column visibility, order, widths and window layout. Follow the system light or dark theme.

### Metadata available for sorting and filtering

| Group | Fields to read when present |
| --- | --- |
| Song | Artist, title, album, track number, year, genre, subgenre, duration |
| Performance | Instrument availability and difficulty ranks, vocal parts, master recording status |
| Identity | Song ID, shortname, song source, Xbox Title ID |
| File | Package name, size, location, archive member or console origin |

Preserve IDs as text. Sort numbers and durations numerically. Keep unknown values distinct from zero, false and explicitly absent instruments. Missing optional metadata must not hide a song. Artwork can be added later.

## Installation and library storage

Install the application on a local drive. On first launch, let the user create or select a library folder outside the installation directory. Save that location in the user's local settings. Updating or uninstalling the application must leave the package folder intact.

The managed folder can be on a local disk or a network share accessible through the operating system. Keep the package path relative to the selected root, for example `Packages/<Title ID>/<original filename>`. Allow the user to reconnect the same library at a different path.

Each computer keeps its own SQLite catalogue in local application data. This avoids [SQLite locking and sync problems on network filesystems](https://www.sqlite.org/useovernet.html) and keeps browsing responsive when the share is offline. A failed or partial scan must never clear the last successful inventory. Pause writes when the destination is unavailable.

Rescanning the package tree can rebuild song and package metadata. Alternate names learned during import, sync marks and console snapshots live in the local catalogue. They cannot all be reconstructed from the packages. Initially, use one computer at a time to import into a shared library. Other computers can refresh their own indexes.

## Import and identify packages

Accept drag and drop, file selection, recursive folder scans and selected downloads from Aurora. Recognise extensionless CON, LIVE and PIRS packages by their headers. Use 7-Zip to inspect supported archives, including RAR, and import the packages inside. Loose DTA files can supply metadata for inspection but cannot be transferred as complete packages.

Show the number of packages found, new songs, identical files, suspected duplicate songs, unreadable inputs and required space before committing an import. Preserve original folders and archives. Stage each copy at the destination, verify completion and publish it without overwriting an existing file. An interrupted import must leave completed packages usable and incomplete files out of the catalogue.

| Evidence | Action |
| --- | --- |
| Same size, SHA-256 and confirmed byte equality | Keep one managed package. Record alternate filenames for future FTP comparisons. |
| Same filename, different bytes | Keep both under distinct paths, preserve both original names and flag the collision. |
| Same song in different packages | Retain every package and show the number of related entries. |
| Same nonempty song ID with conflicting artist or title | Flag an ID conflict for review. |
| Matching artist and title with different IDs | Flag a possible duplicate, including potential alternate versions. |

Use file size to narrow candidates and cache package hashes. Check duplicates within the current batch as well as against the existing library. Never discard a package based on song metadata. A pack containing one repeated song may also contain many unique songs.

## Compare with Aurora

Save a profile for each console with its host, port, username and selected content roots, including internal and USB storage. Keep credentials out of the shared library and logs. Cache the last successful listing per profile and mark it as historical when offline.

The quick scan lists files and sizes without downloading package contents. Compare each remote filename against original names and aliases, retaining the full remote path for each occurrence.

| Listing evidence | Display |
| --- | --- |
| One local package matches the name and byte count | Likely present |
| Name matches but size differs | Size mismatch |
| More than one distinct package fits | Ambiguous |
| Remote file has no local match | Unidentified Xbox file |
| Local package has no match after a complete scan | No listing match |
| A required folder could not be read | Incomplete scan |

A renamed file can evade matching. A matching name and size can also conceal different content. Show inferred song status as an estimate. Let the user download selected files for inspection, compare their contents and import new packages through the same deduplication workflow. Refresh the affected matches after import.

## Mark songs and artists for sync

Start with a persistent **Marked for sync** filter. Marking an artist selects all currently catalogued songs by that artist. Let the user review individual selections. When several packages contain a selected song, show the alternatives and let the user choose a source.

The preview counts each selected package once, totals the transfer size and lists additional songs included in each pack. For example, marking two songs in one 12-song pack schedules one package and identifies the other ten tracks. Clearing a mark never deletes content.

The preview is read-only. Uploads and removals use separate [reviewed transfer queues](README.md#console-transfers). Console removal must start from an explicit package selection, show the exact console path and every affected track, and require confirmation. Never infer a deletion from a missing mark, a duplicate indicator or an FTP listing match.
