# Rock Band Songs Manager 360

A desktop application for organising a Rock Band Deluxe song library and comparing it with an Xbox 360 running Aurora.

**0.2.0 development preview.** Download an artifact from a successful [desktop build](https://github.com/gbestwick/rock-band-songs-manager-360/actions/workflows/build.yml) or build from source. The new console write operations still need hands-on verification with Aurora.

## Getting started

1. Install the application locally. On first launch, choose a separate folder for song packages on a local disk or network share. The catalogue and settings stay on your computer.
2. Drop in folders, Xbox packages or archives. Review the import summary, then copy unique packages into the library. The original files stay where they are.
3. Search and sort individual songs by artist, title, instrument difficulty and other metadata. Open a duplicate indicator to compare the packages containing that song.
4. Connect to Aurora over FTP and compare filenames and sizes. Download selected unknown packages for identification and import.
5. Mark songs or artists for sync and preview the complete packages needed to transfer them.

When importing local files, folders, archives or dropped items, choose **Import** to save locally or **Import and send to Xbox…** to save first and review an upload. Only whole packages from this batch are considered. Identical local copies count once, including packages already in your library. Loose metadata and failed imports are excluded. The app rescans the Xbox, skips likely matches and asks you to confirm the upload. Cancelling the upload keeps your local imports. Sync marks are unchanged.

**Permanently remove source files after verified library import** is off by default. Use **Show Details** to review the paths before importing. This option permanently deletes eligible local or network originals, including duplicates, after saving the catalogue and checking each original and library copy against the scan hashes. It runs before any Xbox upload, so cancelling an upload does not restore the originals. It never deletes Xbox sources, folders, symlinks or files inside the library. Archives are kept if any entry was skipped or could not be verified, including empty entries.

Use **Xbox → Console profiles** to enter the console address, FTP credentials and absolute content folders, one per line. Scans follow the configured roots into `Content/0000000000000000` and list files only under Rock Band title IDs `45410829`, `45410869`, and `45410914` in content folders `00000001` and `00000002`. To include Rock Band Blitz, explicitly add its `5841122D` title folder or one of its two content folders as a scan root. The username and password both default to `xboxftp`. Custom passwords last for the current session. **Scan Xbox** reads directory listings. A likely match uses filename and byte count only.

Select files in **Xbox files** or **Unmatched Xbox**, then choose **Import from Xbox**. The app downloads and inspects one file at a time in a temporary folder inside the library. It discards duplicate downloads immediately. Allow space on the library drive for all unique packages awaiting review plus the current download. Approving the import moves verified packages into place. Declining the review discards the staged files.

New Xbox scans, saved inventories and imports filter out `.xex`, `.dll`, `.exe`, `.dat`, `.cfg`, `.csv`, `.xml`, `.log`, `.txt`, `.db`, `.pl`, `.png`, `.bmp`, `.jpg`, `.jpeg`, `.ttf`, `.xur`, `.xpr`, `.xzp`, `.xpu` and `.xvu` regardless of case. They also skip the specific cache files `content.bin`, `KaiContent.bin` and `ContentCache.pkg`. Other names remain eligible because a period can be part of an artist or song name.

In **Xbox files** or **Unmatched Xbox**, right-click a file and choose **Mark as not a song** to ignore its exact path. Select several files to ignore them together. **Omit folder from scan** applies to the folder containing the right-clicked file and all its subfolders. Review the path and file count before confirming.

Exclusions belong to the current console profile. In **Xbox → Scan exclusions**, double-click a path or select it and press **F2** to edit it. A trailing slash excludes a folder and its subfolders. Without it, only the exact file path is excluded. **Restore selected** removes rules from the list. Choose **Save** to apply changes or **Cancel** to discard them.

Saved exclusions hide cached entries immediately and never delete files. Scan again to rediscover restored paths. An omitted parent folder still covers any individually restored files inside it.

Progress shows the current file and total, for example **12 of 50**. Excluded Xbox files do not count toward that total. Local scans count each archive as one input file. Saving counts only new packages, so the total can change after review.

Right-click column headings to choose fields. Instrument columns show raw DTA ranks. **Mark artist** includes every catalogued occurrence for that artist, including alternate versions. Review **Marked for sync** and unmark unwanted entries before previewing.

Use **Library → Refresh index** to discover packages added by another computer. Refresh adds or updates entries and preserves previously indexed files, so externally deleted files can still appear. Each computer has independent marks, aliases and snapshots. Use one importer at a time per shared folder.

## Song player

Select a library song in **All songs**, another song list, or **Xbox comparison**. Press **Space** with the table focused, double-click the row, or click **Play**. The right-click menu also offers playback. Selecting a different row stops the current song.

- The player uses the package’s preview start and end times. When timing is missing or invalid it plays up to 30 seconds.
- Use **Full song** for the entire track. Drag the position slider to seek. Volume is saved locally.
- **Auto-preview** starts a preview after the selection settles for 450 ms. It starts off each session and cannot be combined with full-song playback.

The player reads unencrypted MOGG v10 and supported encrypted MOGG v11–16 directly from the library package, even when the selected row is an Xbox match. It mixes channels into stereo using the package’s pan and volume settings. It never downloads from the Xbox for playback. Import Xbox-only packages first.

**Unsupported for Preview** indicates missing or unsupported audio. **Library → Refresh index** updates existing entries so MOGG v11–16 songs become selectable. Other encrypted versions may still be unsupported. **Preview sync** remains a separate transfer review.

## Xbox comparison

Run **Scan Xbox**, then open **Xbox comparison**. The dropdown filters the last scan by likely or verified matches, Xbox only, library only, mismatches, or duplicate songs on Xbox. Search applies within the filter. Only scanned, included paths count. A missing match can also mean the package was renamed.

Each matched Xbox path lists the songs from its likely library package. **Xbox copies** counts appearances with the same artist and song title, including possible alternate versions. Unidentified files get one row each. Ambiguous or conflicting files appear separately from local candidates. Loose metadata is excluded.

Right-click a likely match and choose **Verify against library (SHA-256)** to read both complete files and compare their hashes. This uses FTP bandwidth without saving another copy. The result lasts until the inventory reloads. A failed content match moves to **Mismatches**.

Select songs and right-click to review the whole package, upload library packages without changing sync marks, import Xbox files, or **Remove selected packages from Xbox**. Selecting several songs from the same Xbox path queues that package once. Normal removal checks the backup again and applies to every song in the package. Force deletion is a separate override.

### Queue Xbox packages for removal

In **Xbox comparison**, **Xbox files** or **Unmatched Xbox**, select Xbox rows and right-click **Add to removal queue**. Each Xbox path is queued once, even if you select several songs in a pack. A trash icon marks queued rows. Nothing is deleted until you process and confirm.

Click **Removal queue** in the status bar or open **Xbox → Removal queue**. The queue is saved locally across restarts for this profile, host, port and username. Hover over a matched package name to see its estimated track list.

- **Unqueue selected** takes entries off the list without changing the Xbox.
- **Process selected** or **Process all** rescans the Xbox and opens the normal removal review, including the optional verification skip.
- **Force delete selected** opens the separate typed confirmation for unverified files. It is never selected automatically.

Missing files, changed sizes or a changed previously identified library match stop the batch before review. Recheck those paths and unqueue stale entries. Completed removals leave the queue. Cancelled, failed and unprocessed entries stay queued.

## Console transfers

### Recover packages uploaded as ASCII

In **Xbox files** or **Unmatched Xbox**, select one or more files, right-click and choose **Try ASCII recovery**. This downloads each file in ASCII and binary mode to temporary storage under the library. Allow space for both downloads and the recovered copy, plus any previous files awaiting review.

The app checks for the specific damage where each CRLF became CRCRLF. It reverses that change and requires the conversion to reproduce the binary download exactly when reapplied. If the ASCII download matches that recovery, it scans the ASCII download. If the FTP client converted other bytes too, it scans the narrowly repaired binary copy instead. The result must be block-aligned and contain readable song metadata. This check cannot establish playability.

Review the file paths, recovery methods and songs. **Cancel** discards the staged files. **Replace on Xbox in binary mode** uploads the approved recoveries to temporary names, verifies them and checks that each original is unchanged. The original is renamed to a temporary backup until the final file passes read-back verification. Cancellation during a rename waits for the current swap to finish. If the connection fails, check **Xbox → Transfer history** for backup paths. After the scan refreshes, use **Import from Xbox** to keep a local copy.

### Import, upload and removal

**Import from Xbox** skips a unique filename or alias and size match if the local file is readable and still has the expected size. Use **Xbox → Force download** to inspect those files anyway. The usual byte comparison still applies before the library discards a duplicate.

**Sync → Upload marked** rescans the console and lets you choose storage. The queue skips likely matches on scanned drives. The app reads the Title ID and content type from each [STFS header](https://free60.org/System-Software/Formats/STFS/) to select the game folder and `00000001` or `00000002` under the drive's `Content/0000000000000000` folder. The destination must be covered by your scan settings. The review lists every destination, the total space required and all included songs. Check available console space before starting.

Uploads use a temporary filename. The app can create missing destination directories. It reads the uploaded data back, compares its SHA-256 digest and checks for a destination conflict before renaming. Avoid concurrent writes to the same folder. Aurora must support FTP rename commands. A lost connection can leave a temporary `.part` file.

**Xbox → Remove selected packages** works on explicitly selected Xbox files. Review the console, paths and every song before confirming. A possible last copy means no other matched package outside the selection shows that artist and title. This estimate depends on the scan scope and metadata. By default the app requires a readable local backup that matches the catalogue hash and reads the Xbox file back to verify that same hash before issuing a deletion. A mismatch stops the queue. Clearing sync marks never deletes anything.

Check **Skip verification for this removal** to skip local hashing and Xbox file downloads for the selected batch. This still requires a unique catalogue match and rechecks each Xbox path and size before deletion. A missing backup or a same-size replacement can go undetected. The choice resets for every removal and is recorded in transfer history.

**Xbox → Force delete selected files** is a one-time override for files with damaged or unrecognised contents, missing backups or mismatched hashes. Select the exact files in **Xbox files** or **Unmatched Xbox**, then right-click or use the Xbox menu. Review the console, paths and sizes. Type `DELETE` and click **Permanently delete from Xbox**. This permanently removes whole files without checking for a backup or comparing contents. The app rechecks the path and size immediately before each deletion. A replacement file of the same size cannot be detected this way.

Queues run in order. The dialog shows the file number, byte progress, speed and estimated time for the current transfer when available. Transient listing, download and staged upload failures get up to two retries. Rename and delete commands are never automatically retried. Cancellation leaves completed transfers in place. The app requests a fresh inventory after a write queue ends. **Xbox → Transfer history** shows up to 500 recent entries on this computer.

## Platforms and tools

Linux and Windows are the primary desktop targets. macOS builds will be experimental until someone can exercise the application on a Mac.

Build with CMake 3.22+, a C++17 compiler, Qt 6.5+ (Widgets, Concurrent, SQL and its SQLite plugin) libcurl with FTP enabled, libvorbisfile and OpenAL. On Ubuntu install `libvorbis-dev libopenal-dev` for audio. On Windows use the vcpkg ports `libvorbis` and `openal-soft`. Archive imports require 7-Zip on PATH or in its standard Windows installation folder. RAR support requires a RAR-capable build. Allow local temporary space for the expanded archive and staged packages. Cancellation during 7-Zip extraction takes effect when that process returns.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --install build --config Release --prefix "$HOME/.local"
```

On Linux, start `~/.local/bin/rbsm360`. On Windows use a local installation prefix and run `bin/rbsm360.exe`. Set `-DDEPLOY=ON` at configure time to bundle Qt through its deployment tools.

To run the optional Linux playback test, configure with `-DPLAYER_TEST=ON`, build, then run `python3 tests/player.py build/player-test`. It uses FFmpeg to generate a test tone and runs with OpenAL Soft’s silent output.

The MOGG v16 reader comes from [Onyx](https://github.com/mtolly/onyx) under GPLv3. The included source and exact revision are recorded in [third_party/onyx_mogg/README.md](third_party/onyx_mogg/README.md).

The package and archive readers and extended DTA parser derive from [Rock Band DTA Inventory](https://github.com/gbestwick/rockband-dta-inventory/tree/f7051d17b6e3a5ae95e61c845f4e1819f795d8ee).

See the [design](DESIGN.md) for storage, comparison rules and the desktop workflow, and the [roadmap](ROADMAP.md) for release boundaries.

## Licence

Rock Band Songs Manager 360 is licensed under the [GNU General Public License, version 3 only](LICENSE) (`GPL-3.0-only`).
