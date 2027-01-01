#include "manager.h"
#include "player.h"
#include <QtConcurrent>
#include <QtSql>
#include <QtWidgets>
#include <curl/curl.h>

namespace {
QStringList fields = {"Artist",
                      "Song",
                      "Album",
                      "Year",
                      "genre",
                      "sub_genre",
                      "album_track_number",
                      "song_length",
                      "song.vocal_parts",
                      "rank.guitar",
                      "rank.bass",
                      "rank.drum",
                      "rank.vocals",
                      "rank.keys",
                      "rank.band",
                      "rank.real_guitar",
                      "rank.real_bass",
                      "rank.real_keys",
                      "master",
                      "game_origin",
                      "ID",
                      "Shortname"};
QStringList labels = {"Artist", "Song",          "Album",       "Year",       "Genre",    "Subgenre",
                      "Track",  "Duration (ms)", "Vocal parts", "Guitar",     "Bass",     "Drums",
                      "Vocals", "Keys",          "Band",        "Pro guitar", "Pro bass", "Pro keys",
                      "Master", "Source",        "Song ID",     "Shortname"};
QString key(Object song) {
    auto artist = str(song, "Artist").simplified();
    return artist.isEmpty() ? QString()
                            : (artist + "\n" + str(song, "Song").simplified()).toCaseFolded();
}
QString previewStatus(const Object &song) {
    if (song["audioVersion"].toInt() >= 11 && song["audioVersion"].toInt() <= 16)
        return QString("MOGG v%1 detected").arg(song["audioVersion"].toInt());
    if (!song.contains("clearVorbis"))
        return "Audio checked on playback";
    return song["clearVorbis"].toBool() ? "Unencrypted Vorbis detected" : "Unsupported for Preview";
}
QString songName(Object s) { return str(s, "Artist") + " — " + str(s, "Song"); }
QString signature(QString name, qint64 size) {
    return name.toCaseFolded() + "\n" + QString::number(size);
}
QString consoleName(const Object &p) {
    auto name = str(p, "name");
    static const QRegularExpression portable(R"(^[a-zA-Z0-9_(). -]{1,42}$)");
    if (!portable.match(name).hasMatch() || name.endsWith('.') || name.trimmed() != name)
        return str(p, "hash").left(40);
    return name;
}
QStringList names(const Object &p) {
    auto aliases = p["aliases"].toVariant().toStringList();
    auto target = consoleName(p);
    if (!aliases.contains(target))
        aliases << target;
    return aliases;
}
bool excludedXboxFile(const Object &file) {
    // A period can also be part of an artist or song name.
    static const QSet<QString> excluded{"xex", "dll", "exe", "dat", "cfg", "csv", "xml",  "log",
                                        "txt", "db",  "pl",  "png", "bmp", "jpg", "jpeg", "ttf",
                                        "xur", "xpr", "xzp", "xpu", "xvu", "part"};
    static const QSet<QString> cacheFiles{"content.bin", "kaicontent.bin", "contentcache.pkg"};
    const QFileInfo path(str(file, "path").trimmed());
    return excluded.contains(path.suffix().toLower()) || cacheFiles.contains(path.fileName().toLower());
}
QString mark(Object p, int i) { return str(p, "hash") + "/" + QString::number(i); }
void sql(QSqlQuery &q) { require(q.exec(), q.lastError().text()); }
class Manager : public QMainWindow {
    QSettings settings;
    QString root = settings.value("root").toString();
    QString profile = settings.value("profile", "Xbox 360").toString();
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE");
    List packages, remote;
    QMap<QString, Object> removals;
    QPushButton *queueButton = new QPushButton;
    QHash<QString, QSet<QString>> matches;
    QStringList errors;
    QSet<QString> marks;
    QHash<QString, QString> passwords;
    QTreeWidget *table = new QTreeWidget;
    QListWidget *views = new QListWidget;
    static constexpr int comparisonView = 9;
    enum Group { Everything, Both, XboxOnly, LibraryOnly, Mismatch, Duplicates };
    QComboBox *comparisonFilter = new QComboBox;
    QLineEdit *search = new QLineEdit;
    QPlainTextEdit *details = new QPlainTextEdit;
    QLabel *status = new QLabel;
    QTimer filterTimer;
    Player *player = new Player(settings);
    void selectTrack(QTreeWidgetItem *row) {
        if (!row || !row->data(0, Qt::UserRole + 4).isValid()) {
            player->select({}, -1, {}, "Select a library song");
            return;
        }
        auto song = row->data(0, Qt::UserRole + 4).toJsonObject();
        auto rel = row->data(0, Qt::UserRole + 5).toString();
        bool supported = !rel.isEmpty() && (song["clearVorbis"].toBool(true) || (song["audioVersion"].toInt() >= 11 && song["audioVersion"].toInt() <= 16));
        player->select(supported ? QDir(root).filePath(rel) : QString(),
                       row->data(0, Qt::UserRole + 6).toInt(), song,
                       supported ? songName(song) : previewStatus(song));
    }
    void bindTrack(QTreeWidgetItem *row, const Object &p, const Object &song, int index) {
        auto metadata = song;
        if (str(p, "title") == "Metadata") metadata["clearVorbis"] = false;
        row->setData(0, Qt::UserRole + 4, metadata);
        row->setData(0, Qt::UserRole + 5, p["rel"].toString());
        row->setData(0, Qt::UserRole + 6, index);
    }
    QString prefix() const { return "console/" + profile + "/"; }
    QStringList omissions() const { return settings.value(prefix() + "omissions").toStringList(); }
    QString localKey() const { return "library:" + root; }
    void info(QString title, QString body) {
        QDialog box(this);
        box.setWindowTitle(title);
        auto layout = new QVBoxLayout(&box);
        auto area = new QPlainTextEdit(body);
        area->setReadOnly(true);
        layout->addWidget(area);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok);
        connect(buttons, &QDialogButtonBox::accepted, &box, &QDialog::accept);
        layout->addWidget(buttons);
        buttons->button(QDialogButtonBox::Ok)->setFocus();
        box.resize(720, 430);
        box.exec();
    }
    bool run(QString title, Job &job, std::function<void()> work) {
        QProgressDialog box(title, "Cancel", 0, 0, this);
        box.setWindowTitle(title);
        box.setWindowModality(Qt::ApplicationModal);
        box.setMinimumWidth(440);
        QEventLoop loop;
        QFutureWatcher<void> watcher;
        connect(&watcher, &QFutureWatcher<void>::finished, &loop, &QEventLoop::quit);
        auto cancel = connect(&box, &QProgressDialog::canceled, &loop, [&] {
            job.cancel = true;
            setEnabled(false);
        });
        QMutex mutex;
        QString current;
        job.progress = [&](QString path) {
            QMutexLocker lock(&mutex);
            current = path;
        };
        QTimer timer;
        connect(&timer, &QTimer::timeout, &box, [&] {
            QMutexLocker lock(&mutex);
            auto label = box.fontMetrics().elidedText(current, Qt::ElideMiddle, 410);
            auto total = job.length.load(), done = job.transferred.load(), speed = job.rate.load();
            if (total > 0 && done <= total) {
                label +=
                    QString("\n%1%   %2 / %3").arg(done * 100 / total).arg(bytes(done), bytes(total));
                if (speed > 0)
                    label +=
                        QString("   %1/s   ~%2 s left").arg(bytes(speed)).arg((total - done) / speed);
            }
            box.setLabelText(label);
        });
        timer.start(150);
        box.show();
        bool ok = true;
        watcher.setFuture(QtConcurrent::run([&] {
            try {
                work();
            } catch (std::exception &e) {
                ok = false;
                job.errors << e.what();
            }
        }));
        loop.exec();
        watcher.waitForFinished();
        disconnect(cancel);
        box.hide();
        setEnabled(true);
        if (!job.history.isEmpty()) {
            auto history = settings.value("transferHistory").toStringList();
            for (const auto &entry : job.history)
                history.prepend(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm") + "  " +
                                profile + "  " + entry);
            settings.setValue("transferHistory", history.mid(0, 500));
        }
        if (!job.errors.empty()) {
            errors += job.errors;
            info(title + " — report", job.errors.join('\n'));
        }
        return ok && !job.cancel;
    }
    List load(QString group) {
        QSqlQuery q(db);
        q.prepare("SELECT data FROM inventory WHERE scope=?");
        q.addBindValue(group);
        sql(q);
        List data;
        while (q.next())
            data << QJsonDocument::fromJson(q.value(0).toByteArray()).object();
        return data;
    }
    void store(QString group, List rows, bool replace = false) {
        require(db.transaction(), db.lastError().text());
        try {
            QSqlQuery q(db);
            if (replace) {
                q.prepare("DELETE FROM inventory WHERE scope=?");
                q.addBindValue(group);
                sql(q);
            }
            q.prepare("INSERT OR REPLACE INTO inventory VALUES(?,?,?)");
            for (auto p : rows) {
                q.bindValue(0, group);
                q.bindValue(1, p.contains("hash") ? str(p, "hash") : str(p, "path"));
                q.bindValue(2, QJsonDocument(p).toJson(QJsonDocument::Compact));
                sql(q);
            }
            require(db.commit(), db.lastError().text());
        } catch (...) {
            db.rollback();
            throw;
        }
    }
    void refresh() {
        packages = load(localKey());
        remote = load(prefix());
        removals.clear();
        for (const auto &file : load(queueKey()))
            removals.insert(str(file, "path"), file);
        const auto rules = omissions();
        remote.removeIf([&](const Object &r) {
            return excludedXboxFile(r) || omitted(rules, str(r, "path"));
        });
        auto saved = settings.value(localKey() + "/marks").toStringList();
        marks = QSet<QString>(saved.begin(), saved.end());
        render();
    }
    void choose() {
        auto path = QFileDialog::getExistingDirectory(this, "Select a separate song library folder");
        if (path.isEmpty())
            return;
        auto app = QCoreApplication::applicationDirPath();
        require(path != app && !path.startsWith(app + "/"), "Choose a folder outside the installation.");
        root = path;
        settings.setValue("root", root);
        refresh();
        if (packages.empty() && QDir(root + "/Packages").exists())
            index();
    }
    void index() {
        if (root.isEmpty()) {
            choose();
            return;
        }
        auto folder = root + "/Packages";
        require(QFileInfo(folder).isReadable(), "The Packages folder is unavailable.");
        Job job;
        if (run("Indexing library", job, [&] { scan(job, {folder}, root, packages, {}, true); })) {
            store(localKey(), job.result);
            refresh();
        }
    }
    Ftp console(bool edit) {
        Ftp ftp;
        auto pre = prefix();
        ftp.host = settings.value(pre + "host").toString();
        ftp.port = settings.value(pre + "port", 21).toInt();
        ftp.user = settings.value(pre + "user", "xboxftp").toString();
        ftp.password = passwords.value(profile);
        ftp.roots = settings.value(pre + "roots", "/Hdd1/Content/0000000000000000/").toString();
        if (!edit && !ftp.host.isEmpty() && !ftp.password.isEmpty())
            return ftp;
        QDialog dlg(this);
        dlg.setWindowTitle("Aurora FTP");
        QFormLayout layout(&dlg);
        QComboBox profiles;
        profiles.setEditable(true);
        profiles.addItems(settings.value("profiles", QStringList{profile}).toStringList());
        profiles.setCurrentText(profile);
        QLineEdit host(ftp.host), user(ftp.user), pass(passwords.value(profile, "xboxftp"));
        pass.setEchoMode(QLineEdit::Password);
        QSpinBox port;
        port.setRange(1, 65535);
        port.setValue(ftp.port);
        QPlainTextEdit folders(ftp.roots);
        folders.setMinimumWidth(350);
        layout.addRow("Profile", &profiles);
        layout.addRow("Host or IP", &host);
        layout.addRow("Port", &port);
        layout.addRow("Username", &user);
        layout.addRow("Password (session only)", &pass);
        layout.addRow("Folders, one per line", &folders);
        connect(&profiles, &QComboBox::currentTextChanged, &dlg, [&](QString name) {
            auto k = "console/" + name + "/";
            pass.setText(passwords.value(name, "xboxftp"));
            if (!settings.contains(k + "host"))
                return;
            host.setText(settings.value(k + "host").toString());
            user.setText(settings.value(k + "user").toString());
            port.setValue(settings.value(k + "port").toInt());
            folders.setPlainText(settings.value(k + "roots").toString());
        });
        QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
        layout.addRow(&buttons);
        connect(&buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(&buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (!dlg.exec())
            return {};
        auto name = profiles.currentText().trimmed();
        require(!name.isEmpty() && !name.contains('/') && !name.contains('\\') &&
                    !host.text().trimmed().isEmpty() && !folders.toPlainText().trimmed().isEmpty(),
                "Enter a profile, host and content folder.");
        profile = name;
        pre = prefix();
        auto list = settings.value("profiles").toStringList();
        if (!list.contains(name))
            list << name;
        ftp = {host.text().trimmed(), user.text(), pass.text(), folders.toPlainText().trimmed(),
               port.value()};
        if (settings.value(pre + "host") != ftp.host || settings.value(pre + "roots") != ftp.roots ||
            settings.value(pre + "port").toInt() != ftp.port ||
            settings.value(pre + "user") != ftp.user) {
            store(pre, {}, true);
            settings.remove(pre + "date");
        }
        settings.setValue("profiles", list);
        settings.setValue("profile", profile);
        settings.setValue(pre + "host", ftp.host);
        settings.setValue(pre + "user", ftp.user);
        passwords[profile] = ftp.password;
        settings.setValue(pre + "port", ftp.port);
        settings.setValue(pre + "roots", ftp.roots);
        refresh();
        return ftp;
    }
    bool fetch(const Ftp &ftp) {
        Job job;
        const auto rules = omissions();
        if (run("Scanning Aurora", job, [&] { ftp.list(job, true, rules); })) {
            job.result.removeIf(excludedXboxFile);
            store(prefix(), job.result, true);
            settings.setValue(prefix() + "date",
                              QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm"));
            if (views->currentRow() != comparisonView)
                views->setCurrentRow(5);
            refresh();
            return true;
        }
        return false;
    }
    void import(QStringList paths, List downloads = {}, bool force = false) {
        downloads.removeIf(excludedXboxFile);
        qsizetype skipped = 0;
        if (paths.empty() && downloads.empty()) {
            return;
        }
        if (root.isEmpty())
            choose();
        if (root.isEmpty())
            return;
        require(QFileInfo(root).isDir(), "Reconnect the library before importing.");
        Ftp ftp;
        if (!downloads.empty()) {
            auto old = profile;
            auto snapshot = settings.value(prefix() + "date");
            ftp = console(false);
            if (ftp.host.isEmpty() || old != profile || snapshot != settings.value(prefix() + "date"))
                return;
        }
        const bool xbox = !downloads.empty();
        QTemporaryDir scratch(QDir(xbox ? root : QDir::tempPath()).filePath(".rbsm360-XXXXXX"));
        require(scratch.isValid(), "Cannot create import directory: " + scratch.errorString());
        Job job;
        ImportSources sources;
        if (!run(xbox ? "Importing from Xbox" : "Inspecting files", job, [&] {
                if (xbox && !force) {
                    QHash<QString, QString> locations;
                    for (const auto &p : packages)
                        locations.insert(str(p, "hash"), str(p, "rel"));
                    List needed;
                    for (int i = 0; i < downloads.size(); ++i) {
                        job.check();
                        const auto &r = downloads.at(i);
                        job.item(i + 1, downloads.size(), "Checking local matches");
                        auto id = matchId(r);
                        if (!id.isEmpty() && (!r.contains("checkedHash") || str(r, "checkedHash") == id)) {
                            QFileInfo local(QDir(root).filePath(locations.value(id)));
                            if (local.isFile() && local.isReadable() &&
                                local.size() == r["size"].toInteger()) {
                                ++skipped;
                                continue;
                            }
                        }
                        needed << r;
                    }
                    downloads = needed;
                }
                scan(job, paths, root, packages, scratch.path(), false, downloads, ftp, xbox ? nullptr : &sources);
            }))
            return;
        qint64 total = 0;
        int fresh = 0, duplicates = 0, songs = 0, repeated = 0;
        QSet<QString> seen;
        for (auto p : packages)
            for (auto s : p["songs"].toArray())
                seen.insert(key(s.toObject()));
        for (auto p : job.result) {
            duplicates += p["duplicates"].toInt();
            if (!p.contains("source"))
                continue;
            ++fresh;
            total += p["size"].toInteger();
            for (auto s : p["songs"].toArray()) {
                ++songs;
                auto k = key(s.toObject());
                if (!k.isEmpty() && seen.contains(k))
                    ++repeated;
                seen.insert(k);
            }
        }
        if (job.result.empty()) {
            QMessageBox::information(this, "Import",
                                     skipped && downloads.empty()
                                         ? "All selected files likely exist locally. Use Xbox → Force "
                                           "download to inspect them anyway."
                                         : "No song packages found.");
            return;
        }
        auto summary = QString("%1 new files · %2 song entries · %3\n%4 identical copies skipped · %5 "
                               "possible repeats\n%6 errors\n\nSave to %7?")
                           .arg(fresh)
                           .arg(songs)
                           .arg(bytes(total))
                           .arg(duplicates)
                           .arg(repeated)
                           .arg(job.errors.size())
                           .arg(root);
        if (skipped)
            summary.prepend(QString("Skipped %1 likely local matches.\n").arg(skipped));
        QMessageBox review(QMessageBox::Question, "Review import", summary, QMessageBox::Cancel, this);
        review.setTextFormat(Qt::PlainText);
        auto save = review.addButton("Import", QMessageBox::AcceptRole);
        review.setDefaultButton(save);
        QPushButton *send = nullptr;
        if (!xbox && std::any_of(job.result.cbegin(), job.result.cend(),
                                [](const Object &p) { return str(p, "title") != "Metadata"; })) {
            send = review.addButton("Import and send to Xbox…", QMessageBox::ActionRole);
            review.setInformativeText("Sending opens an upload review after saving. Identical packages "
                                      "already in the library are included once.");
        }
        if (!sources.isEmpty()) {
            review.setCheckBox(new QCheckBox("Permanently remove source files after verified library import"));
            review.setDetailedText(sources.keys().join('\n'));
            review.setInformativeText(review.informativeText() +
                (send ? "\n\n" : "") +
                QString("%1 source file(s) eligible, including identical copies. See details for paths. "
                        "Cleanup happens before any Xbox upload. Mixed archives are kept.").arg(sources.size()));
        }
        review.exec();
        const bool upload = send && review.clickedButton() == send;
        if (!upload && review.clickedButton() != save)
            return;
        Job copy;
        const bool saved = run("Saving packages", copy, [&] {
            publish(copy, root, job.result, xbox ? scratch.path() : QString());
        });
        store(localKey(), copy.result);
        if (views->currentRow() != comparisonView)
            views->setCurrentRow(0);
        refresh();
        if (saved && review.checkBox() && review.checkBox()->isChecked()) {
            Job cleanup;
            bool finished = run("Removing import sources", cleanup, [&] {
                removeSources(cleanup, root, sources, copy.result);
            });
            info("Source cleanup", QString("Removed %1 of %2 source files.\n")
                     .arg(cleanup.history.size()).arg(sources.size()) + cleanup.history.join('\n'));
            if (!finished)
                return;
        }
        if (upload && saved) {
            QSet<QString> hashes;
            for (const auto &p : copy.result)
                if (str(p, "title") != "Metadata")
                    hashes.insert(str(p, "hash"));
            // An empty selection would fall back to unrelated sync marks.
            if (!hashes.isEmpty())
                transferQueue(Transfer::Upload, hashes);
            else
                info("Import", "No packages were saved for Xbox upload.");
        }
    }

    void filter() {
        auto query = search->text().trimmed();
        int shown = 0;
        for (int i = 0; i < table->topLevelItemCount(); ++i) {
            auto row = table->topLevelItem(i);
            bool visible = query.isEmpty();
            for (int c = 0; !visible && c < table->columnCount(); ++c)
                visible = row->text(c).contains(query, Qt::CaseInsensitive);
            if (views->currentRow() == comparisonView) {
                int group = comparisonFilter->currentIndex();
                if (group == Duplicates)
                    visible &= row->text(6).toInt() > 1;
                else if (group != Everything)
                    visible &= row->data(0, Qt::UserRole + 1).toInt() == group;
            }
            row->setHidden(!visible);
            shown += visible;
        }
        status->setText(QString("%1 rows   •   %2 library files   •   %3   •   %4   •   %5")
                            .arg(shown)
                            .arg(packages.size())
                            .arg(profile, settings.value(prefix() + "date", "No scan").toString(),
                                 root.isEmpty() ? "Choose a library" : root));
    }
    void render() {
        Q_ASSERT(fields.size() == labels.size());
        saveColumns();
        int view = views->currentRow();
        bool comparison = view == comparisonView;
        comparisonFilter->setVisible(comparison);
        bool xbox = view == 5 || view == 6;
        bool packs = view == 1;
        QString mode = comparison ? "comparison" : xbox ? "remote" : packs ? "packages" : "songs";
        table->setUpdatesEnabled(false);
        table->setSortingEnabled(false);
        table->clear();
        details->clear();
        QStringList header =
            comparison ? QStringList{"Artist", "Song", "Library", "Xbox", "Match", "Package songs",
                                     "Xbox copies", "Package", "Xbox path", "Library path", "Bytes"}
            : xbox    ? QStringList{"Xbox file", "Bytes", "Library match", "Full path", "Est. songs"}
            : packs ? QStringList{"Package", "Songs", "Bytes", "Title ID", "Xbox", "Location"}
                    : QStringList{"Sync", "Artist", "Song", "Xbox", "Review", "Package"} +
                          labels.mid(2) + QStringList{"Title ID", "Bytes", "Songs in package"};
        table->setColumnCount(header.size());
        table->setHeaderLabels(header);
        QHash<QString, QStringList> related, ids;
        matches.clear();
        QHash<QString, QSet<QString>> filenames;
        QHash<QString, Object> byHash;
        QSet<QString> remoteNames, remotePairs;
        for (auto p : packages) {
            const auto total = p["songs"].toArray().size();
            if (xbox || comparison)
                byHash.insert(str(p, "hash"), p);
            if (str(p, "title") != "Metadata")
                for (auto a : names(p)) {
                    matches[signature(a, p["size"].toInteger())].insert(str(p, "hash"));
                    filenames[a.toCaseFolded()].insert(str(p, "hash"));
                }
            if (comparison)
                continue;
            for (auto s : p["songs"].toArray()) {
                auto o = s.toObject();
                auto desc =
                    songName(o) + "  ·  " + str(p, "rel") +
                    (total == 1 ? QString("  ·  1 track") : QString("  ·  %1 tracks").arg(total));
                if (!key(o).isEmpty())
                    related[key(o)] << desc;
                if (!str(o, "ID").isEmpty())
                    ids[str(o, "ID")] << desc;
            }
        }
        QSet<QString> paired, different;
        QHash<QString, QList<QTreeWidgetItem *>> xboxSongs;
        auto addComparison = [&](const Object &p, int index, Group group, const QString &state) {
            const bool local = !p.isEmpty(), onXbox = index >= 0;
            const auto r = onXbox ? remote.at(index) : Object{};
            const auto path = str(r, "path");
            const auto songs = p["songs"].toArray();
            QStringList tracks;
            for (auto song : songs)
                tracks << songName(song.toObject());
            QString description = state + "\n";
            if (onXbox)
                description += "Xbox: " + path + "\n";
            if (local)
                description += "Library: " + str(p, "rel") + "\nSongs in package: " +
                               QString::number(songs.size()) + "\n" + tracks.join('\n');
            else
                description += "Contents unknown. Import to identify songs.";
            // Unidentified Xbox files still need a selectable package row.
            for (qsizetype j = 0; j < qMax(qsizetype(1), songs.size()); ++j) {
                const auto song = songs.isEmpty() ? Object{} : songs.at(j).toObject();
                auto row = new QTreeWidgetItem(table, {
                    str(song, "Artist"), local ? str(song, "Song") : "Unidentified package",
                    local ? "Yes" : group == XboxOnly ? "No match" : "Unknown",
                    onXbox ? "Yes" : group == LibraryOnly ? "No match" : "Unknown", state, "", "",
                    onXbox ? path.section('/', -1) : str(p, "name"), path, str(p, "rel")});
                if (local)
                    row->setData(5, Qt::DisplayRole, songs.size());
                row->setData(10, Qt::DisplayRole, (onXbox ? r : p)["size"].toInteger());
                row->setData(0, Qt::UserRole, index);
                row->setData(0, Qt::UserRole + 1, int(group));
                row->setData(0, Qt::UserRole + 2,
                             local ? previewStatus(song) + "\n" + description : description);
                row->setData(0, Qt::UserRole + 3, str(p, "hash"));
                if (local && !song.isEmpty()) bindTrack(row, p, song, j);
                if (group == Both && !key(song).isEmpty() && !str(song, "Song").isEmpty())
                    xboxSongs[key(song)] << row;
                if (group == Mismatch)
                    row->setForeground(4, QColor("#b47d15"));
            }
        };
        for (int i = 0; i < remote.size(); ++i) {
            auto r = remote[i];
            auto path = str(r, "path"), name = path.section('/', -1);
            auto size = r["size"].toInteger();
            auto sig = signature(name, size);
            remoteNames.insert(name.toCaseFolded());
            remotePairs.insert(sig);
            if (!xbox && !comparison)
                continue;
            int count = matches.value(sig).size();
            if (view == 6 && count == 1)
                continue;
            auto state = count > 1                                 ? "Ambiguous"
                         : count                                   ? "Likely present"
                         : filenames.contains(name.toCaseFolded()) ? "Size mismatch"
                                                                   : "Unidentified";
            if (comparison) {
                if (count == 1) {
                    auto id = matchId(r);
                    auto checked = str(r, "checkedHash");
                    if (!checked.isEmpty() && checked != id) {
                        different.insert(id);
                        addComparison({}, i, Mismatch, "Contents differ");
                    } else {
                        paired.insert(id);
                        addComparison(byHash.value(id), i, Both,
                                      checked == id ? "Verified (SHA-256)" : "Likely (name + size)");
                    }
                } else if (count || filenames.contains(name.toCaseFolded()))
                    addComparison({}, i, Mismatch, state);
                else
                    addComparison({}, i, XboxOnly, "No library match");
                continue;
            }
            auto row = new QTreeWidgetItem(table, {name, QString(), state, path});
            row->setData(1, Qt::DisplayRole, size);
            row->setData(0, Qt::UserRole, i);
            QString estimate = "No unique backup identified. Verified removal is unavailable.";
            if (count == 1) {
                auto candidate = byHash.value(matchId(r));
                auto tracks = candidate.value("songs").toArray();
                row->setData(4, Qt::DisplayRole, tracks.size());
                estimate = QString("Estimated songs in package: %1 (filename and size match)\nBackup "
                                   "pending verification: %2")
                               .arg(tracks.size())
                               .arg(str(candidate, "rel"));
                for (auto song : tracks)
                    estimate += "\n" + songName(song.toObject());
            }
            row->setData(0, Qt::UserRole + 2, path + "\n" + estimate);
        }
        if (!xbox)
            for (int i = 0; i < packages.size(); ++i) {
                auto p = packages[i];
                auto songs = p["songs"].toArray();
                auto size = p["size"].toInteger();
                QString state = settings.contains(prefix() + "date") ? "No match" : "Not scanned";
                bool collision = false;
                for (auto a : names(p)) {
                    auto sig = signature(a, size);
                    collision |= filenames.value(a.toCaseFolded()).size() > 1;
                    if (remotePairs.contains(sig)) {
                        state = matches.value(sig).size() == 1 ? "Likely present" : "Ambiguous";
                        if (state == "Likely present")
                            break;
                    } else if (remoteNames.contains(a.toCaseFolded()) && state != "Ambiguous")
                        state = "Size mismatch";
                }
                if (str(p, "title") == "Metadata")
                    state = "Metadata only";
                if (comparison) {
                    if (paired.contains(str(p, "hash")) || str(p, "title") == "Metadata")
                        continue;
                    if (different.contains(str(p, "hash")))
                        state = "Contents differ";
                    if (state == "No match")
                        addComparison(p, -1, LibraryOnly, "No Xbox match");
                    else
                        addComparison(p, -1, state == "Not scanned" ? Everything : Mismatch, state);
                    continue;
                }
                if (view == 7 && state != "No match")
                    continue;
                if (view == 8 && state != "Size mismatch" && state != "Ambiguous")
                    continue;
                auto description = QString("Songs in package: %1\n").arg(songs.size()) + str(p, "rel") +
                                   "\nKnown names: " + names(p).join(", ") +
                                   "\nImported from: " + str(p, "origin");
                if (packs) {
                    auto row = new QTreeWidgetItem(
                        table, {str(p, "name"), "", "", str(p, "title"), state, str(p, "rel")});
                    row->setData(0, Qt::UserRole, i);
                    row->setData(1, Qt::DisplayRole, songs.size());
                    row->setData(2, Qt::DisplayRole, size);
                    for (auto s : songs)
                        description += "\n" + songName(s.toObject());
                    row->setData(0, Qt::UserRole + 2, description);
                    continue;
                }
                for (int j = 0; j < songs.size(); ++j) {
                    auto s = songs[j].toObject();
                    auto same = related.value(key(s)), id = ids.value(str(s, "ID"));
                    bool conflict =
                        id.size() > 1 && std::any_of(id.begin(), id.end(), [&](const QString &entry) {
                            return !same.contains(entry);
                        });
                    bool marked = marks.contains(mark(p, j));
                    if ((view == 2 && same.size() < 2) || (view == 3 && !conflict) ||
                        (view == 4 && !marked))
                        continue;
                    QStringList flags;
                    if (conflict)
                        flags << "ID conflict";
                    if (same.size() > 1)
                        flags << QString("%1 copies?").arg(same.size());
                    if (collision)
                        flags << "Filename";
                    auto row =
                        new QTreeWidgetItem(table, {marked ? "✓" : "", str(s, "Artist"), str(s, "Song"),
                                                    state, flags.join(" · "), str(p, "name")});
                    if (!flags.empty())
                        row->setForeground(4, QColor(conflict ? "#df5454" : "#b47d15"));
                    for (int f = 2; f < fields.size(); ++f) {
                        auto v = str(s, fields[f]);
                        bool ok;
                        auto n = v.toLongLong(&ok);
                        row->setData(f + 4, Qt::DisplayRole,
                                     ok && f >= 3 && f <= 18 ? QVariant(n) : QVariant(v));
                    }
                    row->setText(header.size() - 3, str(p, "title"));
                    row->setData(header.size() - 2, Qt::DisplayRole, size);
                    row->setData(header.size() - 1, Qt::DisplayRole, songs.size());
                    row->setData(0, Qt::UserRole, i);
                    row->setData(0, Qt::UserRole + 1, j);
                    bindTrack(row, p, s, j);
                    if (conflict)
                        same += id;
                    same.removeDuplicates();
                    row->setData(0, Qt::UserRole + 2,
                                 songName(s) + "\n" + previewStatus(s) + "\n" + description +
                                     (same.size() > 1 ? "\nRelated entries\n" + same.join('\n') : ""));
                }
            }
        for (const auto &rows : std::as_const(xboxSongs))
            for (auto row : rows)
                row->setData(6, Qt::DisplayRole, rows.size());
        table->header()->setStretchLastSection(false);
        for (int c = 0; c < header.size(); ++c)
            table->setColumnWidth(c, c == 0 && !packs && !xbox ? 56 : c == 1 || c == 2 ? 210 : 145);
        if (comparison) {
            const int widths[] = {170, 230, 80, 85, 165, 125, 110, 200, 340, 320, 110};
            Q_ASSERT(std::size(widths) == header.size());
            for (int c = 0; c < header.size(); ++c)
                table->setColumnWidth(c, widths[c]);
        }
        table->setSortingEnabled(true);
        table->sortByColumn(comparison || xbox || packs ? 0 : 1, Qt::AscendingOrder);
        auto columns = settings.value("columns/" + mode).toByteArray();
        if (columns.isEmpty()) {
            for (int c = 0; c < header.size(); ++c)
                table->setColumnHidden(c, false);
        } else
            table->header()->restoreState(columns);
        // Append logically to preserve older saved column layouts, then place the count beside the song.
        if (!comparison && !packs && (columns.isEmpty() || !settings.value("hasCount/" + mode).toBool())) {
            auto h = table->header();
            int column = header.size() - 1;
            h->showSection(column);
            h->moveSection(h->visualIndex(column), h->visualIndex(xbox ? 0 : 2) + 1);
        }
        table->setProperty("mode", mode);
        showQueued();
        filter();
        table->setUpdatesEnabled(true);
    }
    void select(bool artist, bool set) {
        if (table->property("mode") != "songs")
            return;
        QSet<QString> artists;
        for (auto row : table->selectedItems()) {
            if (row->isHidden())
                continue;
            auto p = packages.at(row->data(0, Qt::UserRole).toInt());
            auto id = mark(p, row->data(0, Qt::UserRole + 1).toInt());
            if (artist) {
                if (!row->text(1).isEmpty())
                    artists.insert(row->text(1).toCaseFolded());
            } else if (!set)
                marks.remove(id);
            else if (str(p, "title") != "Metadata")
                marks.insert(id);
        }
        if (artist)
            for (auto p : packages) {
                if (str(p, "title") == "Metadata")
                    continue;
                auto songs = p["songs"].toArray();
                for (int j = 0; j < songs.size(); ++j)
                    if (artists.contains(str(songs[j].toObject(), "Artist").toCaseFolded()))
                        marks.insert(mark(p, j));
            }
        settings.setValue(localKey() + "/marks", QStringList(marks.values()));
        render();
    }
    List selectedRemote() const {
        require(table->property("mode") == "remote" || table->property("mode") == "comparison",
                "Select Xbox files in Xbox comparison or Xbox files.");
        List files;
        QSet<int> seen;
        for (auto row : table->selectedItems()) {
            int index = row->data(0, Qt::UserRole).toInt();
            if (row->isHidden() || seen.contains(index))
                continue;
            require(index >= 0, "Select only rows with an Xbox path.");
            seen.insert(index);
            files << remote.at(index);
        }
        require(!files.empty(), "Select at least one Xbox file.");
        return files;
    }
    QString queueKey() const {
        auto pre = prefix();
        return "removals/" + pre + QString::fromUtf8(QJsonDocument(QJsonArray{
            settings.value(pre + "host").toString(), settings.value(pre + "port", 21).toInt(),
            settings.value(pre + "user").toString()}).toJson(QJsonDocument::Compact));
    }
    void showQueued() {
        queueButton->setText(QString("Removal queue (%1)").arg(removals.size()));
        auto mode = table->property("mode");
        if (mode != "comparison" && mode != "remote")
            return;
        const auto icon = style()->standardIcon(QStyle::SP_TrashIcon);
        for (int i = 0; i < table->topLevelItemCount(); ++i) {
            auto row = table->topLevelItem(i);
            int index = row->data(0, Qt::UserRole).toInt();
            bool queued = index >= 0 && removals.contains(str(remote.at(index), "path"));
            row->setIcon(0, queued ? icon : QIcon());
            row->setToolTip(0, queued ? "Queued for Xbox removal" : "");
        }
    }
    void saveRemovals(QMap<QString, Object> updated) {
        store(queueKey(), updated.values(), true);
        removals = std::move(updated);
        showQueued();
    }
    void changeRemovals(const List &files, bool add) {
        auto updated = removals;
        for (const auto &file : files) {
            auto path = str(file, "path");
            if (!add)
                updated.remove(path);
            else if (!updated.contains(path))
                updated.insert(path, Object{{"path", path}, {"size", file["size"]},
                                            {"backup", matchId(file)}});
        }
        saveRemovals(updated);
    }
    void removalQueue() {
        QDialog dialog(this);
        dialog.setWindowTitle("Removal queue — " + profile);
        QVBoxLayout layout(&dialog);
        QLabel help("Each entry is a whole Xbox package. Processing rescans the Xbox and opens a review "
                    "before deletion. Taking entries off this list leaves the Xbox unchanged.");
        help.setWordWrap(true);
        layout.addWidget(&help);
        QTreeWidget list;
        list.setRootIsDecorated(false);
        list.setAlternatingRowColors(true);
        list.setSelectionMode(QAbstractItemView::ExtendedSelection);
        list.setHeaderLabels({"Package", "Estimated songs", "Size", "Last scan", "Xbox path"});
        list.header()->setSectionResizeMode(QHeaderView::ResizeToContents);
        QHash<QString, qint64> sizes;
        for (const auto &file : remote)
            sizes.insert(str(file, "path"), file["size"].toInteger());
        QHash<QString, QJsonArray> tracks;
        for (const auto &p : packages)
            tracks.insert(str(p, "hash"), p["songs"].toArray());
        for (const auto &file : std::as_const(removals)) {
            auto path = str(file, "path"), id = matchId(file);
            auto size = file["size"].toInteger();
            auto songs = tracks.value(id);
            QString state = !sizes.contains(path) ? "Not listed"
                            : sizes.value(path) != size ? "Size changed"
                            : id.isEmpty() ? "No unique match"
                            : !str(file, "backup").isEmpty() && str(file, "backup") != id
                                ? "Match changed" : "Likely match";
            auto row = new QTreeWidgetItem(&list, {path.section('/', -1), "", bytes(size), state, path});
            QStringList names;
            for (auto song : songs)
                names << songName(song.toObject());
            if (!names.empty()) {
                row->setData(1, Qt::DisplayRole, names.size());
                row->setToolTip(0, names.join('\n'));
            }
        }
        list.setSortingEnabled(true);
        list.sortByColumn(0, Qt::AscendingOrder);
        layout.addWidget(&list);
        QDialogButtonBox buttons(QDialogButtonBox::Close);
        auto drop = buttons.addButton("Unqueue selected", QDialogButtonBox::ActionRole);
        auto some = buttons.addButton("Process selected…", QDialogButtonBox::ActionRole);
        auto all = buttons.addButton("Process all…", QDialogButtonBox::ActionRole);
        auto force = buttons.addButton("Force delete selected…", QDialogButtonBox::DestructiveRole);
        auto update = [&] {
            bool selected = !list.selectedItems().empty();
            for (auto b : {drop, some, force})
                b->setEnabled(selected);
            all->setEnabled(list.topLevelItemCount() > 0);
        };
        connect(&list, &QTreeWidget::itemSelectionChanged, &dialog, update);
        connect(drop, &QPushButton::clicked, &dialog, [&] {
            safe([&] {
                auto updated = removals;
                auto rows = list.selectedItems();
                for (auto row : rows)
                    updated.remove(row->text(4));
                saveRemovals(updated);
                qDeleteAll(rows);
                update();
            });
        });
        List batch;
        auto mode = Transfer::Remove;
        for (auto b : {some, all, force})
            connect(b, &QPushButton::clicked, &dialog, [&, b] {
                for (int i = 0; i < list.topLevelItemCount(); ++i) {
                    auto row = list.topLevelItem(i);
                    if (b == all || row->isSelected())
                        batch << removals.value(row->text(4));
                }
                if (b == force)
                    mode = Transfer::ForceDelete;
                dialog.accept();
            });
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        buttons.button(QDialogButtonBox::Close)->setDefault(true);
        layout.addWidget(&buttons);
        update();
        dialog.resize(1000, 480);
        if (dialog.exec() == QDialog::Accepted && !batch.isEmpty())
            transferQueue(mode, {}, batch);
    }
    void saveOmissions(const QStringList &rules) {
        settings.setValue(prefix() + "omissions", rules);
        refresh();
    }
    void manageOmissions() {
        QDialog dialog(this);
        dialog.setWindowTitle("Scan exclusions — " + profile);
        QVBoxLayout layout(&dialog);
        layout.addWidget(new QLabel("Double-click a path or press F2 to edit. End a folder path with / to "
                                    "exclude its contents.\nSave changes, then rescan the Xbox to rediscover restored files."));
        QListWidget list;
        list.setSelectionMode(QAbstractItemView::ExtendedSelection);
        list.setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        for (const auto &path : omissions()) {
            auto item = new QListWidgetItem(path, &list);
            item->setFlags(item->flags() | Qt::ItemIsEditable);
        }
        layout.addWidget(&list);
        QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
        auto edit = buttons.addButton("Edit selected", QDialogButtonBox::ActionRole);
        auto restore = buttons.addButton("Restore selected", QDialogButtonBox::ActionRole);
        edit->setEnabled(false);
        restore->setEnabled(false);
        connect(&list, &QListWidget::itemSelectionChanged, &dialog, [&] {
            auto count = list.selectedItems().size();
            edit->setEnabled(count == 1);
            restore->setEnabled(count > 0);
        });
        connect(edit, &QPushButton::clicked, &dialog, [&] { list.editItem(list.selectedItems().first()); });
        connect(restore, &QPushButton::clicked, &dialog, [&] { qDeleteAll(list.selectedItems()); });
        QStringList rules;
        connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&] {
            rules.clear();
            for (int i = 0; i < list.count(); ++i) {
                auto path = list.item(i)->text();
                if (!validFtpPath(path) || path == "/" || rules.contains(path, Qt::CaseInsensitive)) {
                    list.setCurrentRow(i);
                    QMessageBox::warning(&dialog, "Scan exclusions",
                                         "Enter a unique Xbox path, such as /Hdd1/Games/ or /Hdd1/file.");
                    list.editItem(list.item(i));
                    return;
                }
                rules << path;
            }
            dialog.accept();
        });
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout.addWidget(&buttons);
        dialog.resize(740, 380);
        if (dialog.exec())
            saveOmissions(rules);
    }
    void verifyMatches(List files) {
        auto savedProfile = profile;
        auto ftp = console(false);
        if (ftp.host.isEmpty())
            return;
        require(savedProfile == profile && settings.contains(prefix() + "date"),
                "Console settings changed. Scan again and reselect the files.");
        QHash<QString, QString> locations, checked;
        QSet<QString> selected;
        for (const auto &file : files)
            selected.insert(str(file, "path"));
        for (const auto &p : packages)
            locations.insert(str(p, "hash"), QDir(root).filePath(str(p, "rel")));
        Job job;
        run("Verifying Xbox packages", job, [&] {
            for (int i = 0; i < files.size(); ++i) {
                const auto &file = files.at(i);
                auto id = matchId(file), path = str(file, "path");
                job.item(i + 1, files.size(), path);
                require(!id.isEmpty() && hashFile(job, locations.value(id)) == id,
                        "Library package changed. Refresh the index before verifying " + path);
                checked.insert(path, ftp.digest(job, path));
            }
        });
        for (auto &file : remote) {
            auto path = str(file, "path");
            if (selected.contains(path))
                file["checkedHash"] = checked.value(path);
        }
        render();
    }
    void xboxMenu(QPoint pos, QAction *manage, QAction *forceDelete, QAction *remove, QAction *download) {
        auto row = table->itemAt(pos);
        if (!row)
            return;
        if (!row->isSelected()) {
            table->clearSelection();
            table->setCurrentItem(row);
            row->setSelected(true);
        }
        QMenu menu;
        if (table->property("mode") == "comparison") {
            table->setCurrentItem(row, 0, QItemSelectionModel::NoUpdate);
            if (row->data(0, Qt::UserRole + 4).isValid()) player->addActionTo(menu);
            QSet<QString> hashes;
            bool allXbox = true, allLocal = true, allPaired = true;
            for (auto item : table->selectedItems()) {
                if (item->isHidden())
                    continue;
                bool onXbox = item->data(0, Qt::UserRole).toInt() >= 0;
                allXbox &= onXbox;
                allLocal &= !onXbox;
                allPaired &= item->data(0, Qt::UserRole + 1).toInt() == Both;
                hashes.insert(item->data(0, Qt::UserRole + 3).toString());
            }
            auto description = row->data(0, Qt::UserRole + 2).toString();
            if (!row->data(0, Qt::UserRole + 3).toString().isEmpty())
                menu.addAction("Show all songs in package…", this,
                               [this, description] { info("Package contents", description); });
            if (!allXbox) {
                if (allLocal)
                    menu.addAction("Upload selected packages to Xbox…", this, [this, hashes] {
                        safe([&] { transferQueue(Transfer::Upload, hashes); });
                    });
                else
                    menu.addAction("Select only Xbox or only library rows")->setEnabled(false);
                menu.exec(table->viewport()->mapToGlobal(pos));
                return;
            }
            menu.addAction(download);
            if (allPaired) {
                menu.addAction("Verify against library (SHA-256)…", this, [this] {
                    safe([&] { verifyMatches(selectedRemote()); });
                });
                menu.addAction(remove);
            }
        }
        const auto files = selectedRemote();
        const auto path = str(remote.at(row->data(0, Qt::UserRole).toInt()), "path");
        const auto folder = path.left(path.lastIndexOf('/') + 1);
        if (table->property("mode") == "remote")
            menu.addAction(remove);
        menu.addSeparator();
        bool queued = std::all_of(files.cbegin(), files.cend(), [&](const Object &file) {
            return removals.contains(str(file, "path"));
        });
        auto toggle = menu.addAction(queued ? "Unqueue selected packages" : "Add to removal queue");
        auto review = menu.addAction(QString("Removal queue (%1)…").arg(removals.size()));
        menu.addSeparator();
        auto repair = menu.addAction("Try ASCII recovery…");
        menu.addSeparator();
        auto ignore = menu.addAction(files.size() == 1 ? "Mark as not a song"
                                                       : QString("Ignore %1 files").arg(files.size()));
        auto omit = menu.addAction("Omit folder from scan…");
        omit->setEnabled(folder != "/");
        menu.addSeparator();
        menu.addAction(manage);
        menu.addSeparator();
        menu.addAction(forceDelete);
        auto choice = menu.exec(table->viewport()->mapToGlobal(pos));
        if (choice == toggle)
            return changeRemovals(files, !queued);
        if (choice == review)
            return removalQueue();
        if (choice == repair) {
            recover(files);
            return;
        }
        auto rules = omissions();
        if (choice == ignore) {
            for (const auto &file : files)
                rules << str(file, "path");
        } else if (choice == omit) {
            auto count = std::count_if(remote.cbegin(), remote.cend(), [&](const Object &file) {
                return str(file, "path").startsWith(folder, Qt::CaseInsensitive);
            });
            auto prompt = QString("Omit this folder and all subfolders from scans for %1?\n\n%2\n\n"
                                  "%3 listed files will be hidden. No files will be deleted.")
                              .arg(profile, folder).arg(count);
            if (QMessageBox::question(this, "Omit folder from scan", prompt,
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                return;
            rules << folder;
        } else {
            return;
        }
        saveOmissions(rules);
    }
    QString matchId(const Object &r) const {
        auto ids = matches.value(signature(str(r, "path").section('/', -1), r["size"].toInteger()));
        return ids.size() == 1 ? *ids.cbegin() : QString();
    }
    QString uploadPath(const Object &p, const QString &base) const {
        QFile file(QDir(root).filePath(str(p, "rel")));
        require(file.open(QIODevice::ReadOnly) && file.seek(0x344),
                "Cannot read package header: " + file.fileName());
        auto header = file.read(32);
        QString type = header.left(4).toHex();
        QString title = header.mid(28, 4).toHex().toUpper();
        require(header.size() == 32 && title == str(p, "title") &&
                    (type == "00000001" || type == "00000002"),
                "Unsupported or changed package header: " + file.fileName());
        return base + "/" + title + "/" + type + "/" + consoleName(p);
    }
    enum class Transfer { Upload, Remove, ForceDelete, Repair };
    void recover(const List &files) {
        const auto oldProfile = profile;
        const auto ftp = console(false);
        if (ftp.host.isEmpty())
            return;
        require(oldProfile == profile && settings.contains(prefix() + "date"),
                "Console settings changed. Rescan and select the files again.");
        require(!root.isEmpty() && QFileInfo(root).isDir(), "Reconnect the library to stage the recovery.");
        QTemporaryDir scratch(QDir(root).filePath(".recovery-XXXXXX"));
        require(scratch.isValid(), "Cannot create a recovery folder: " + scratch.errorString());
        Job job;
        if (!run("Try ASCII recovery", job, [&] { recoverPackages(job, ftp, files, scratch.path()); }))
            return;
        if (!job.result.empty())
            executeQueue(Transfer::Repair, ftp, job.result, {}, {});
    }
    bool reviewQueue(Transfer mode, const Ftp &ftp, const List &queue, const QSet<QString> &remaining,
                     QStringList skipped, bool &skipVerification) {
        const bool repair = mode == Transfer::Repair;
        const bool removal = mode == Transfer::Remove || mode == Transfer::ForceDelete;
        const bool force = mode == Transfer::ForceDelete;
        QStringList details;
        qint64 total = 0;
        for (const auto &p : queue) {
            total += p["size"].toInteger();
            details << str(p, "path") + "   " + bytes(p["size"].toInteger());
            if (repair)
                details << (p["asciiMatch"].toBool() ? "ASCII download matched the recovered bytes"
                                                     : "Used reversible CRCRLF repair from binary copy");
            if (mode == Transfer::Remove)
                details << "Library match: " + str(p, "rel");
            auto songs = p["songs"].toArray();
            if (force && songs.isEmpty())
                details << "Unknown contents — no unique local match";
            else
                details << (force ? QString("Possible songs (unverified): %1") : QString("Songs in package: %1")).arg(songs.size());
            for (int i = 0; i < songs.size(); ++i) {
                auto s = songs[i].toObject();
                if (repair || p["selectedPackage"].toBool()) {
                    details << "    " + songName(s);
                    continue;
                }
                auto note =
                    removal ? (remaining.contains(key(s)) ? "Possible other copy" : "Possible LAST copy")
                            : (marks.contains(mark(p, i)) ? "Marked" : "Also included");
                details << QString("    %1 — %2").arg(note, songName(s));
            }
            details << "";
        }
        if (!skipped.empty())
            details << "Skipped" << skipped;
        if (queue.empty()) {
            info("Nothing queued", details.join('\n'));
            return false;
        }
        QDialog dlg(this);
        dlg.setWindowTitle(removal ? "Review Xbox package removal" : "Review Xbox upload queue");
        QVBoxLayout layout(&dlg);
        QLabel label;
        label.setTextFormat(Qt::PlainText);
        label.setText(
            QString("%1 (%2)   •   %3 whole packages   •   %4\n%5")
                .arg(profile, ftp.host)
                .arg(queue.size())
                .arg(
                    bytes(total),
                    removal
                        ? "Song lists and last-copy warnings are estimates based on the latest scan."
                        : "Each upload will be read back and verified before it is installed."));
        layout.addWidget(&label);
        QPlainTextEdit items(details.join('\n'));
        items.setReadOnly(true);
        layout.addWidget(&items);
        QDialogButtonBox buttons(QDialogButtonBox::Cancel);
        auto go = buttons.addButton(removal ? "Delete entire packages from Xbox" : "Start uploads",
                                    QDialogButtonBox::ActionRole);
        QCheckBox skip("Skip verification for this removal");
        QLabel warning;
        if (mode == Transfer::Remove) {
            layout.addWidget(&skip);
            layout.addWidget(&warning);
            auto update = [&](bool unchecked) {
                warning.setText(unchecked
                    ? "Only Xbox paths and sizes will be checked. You could delete your only copy."
                    : "Each local backup and Xbox package must match the catalogue hash before deletion.");
                go->setText(unchecked ? "Delete from Xbox without verification"
                                      : "Delete entire packages from Xbox");
            };
            connect(&skip, &QCheckBox::toggled, &dlg, update);
            update(false);
        }
        QLineEdit confirmation;
        if (repair) {
            dlg.setWindowTitle("Review recovered Xbox packages");
            label.setText(QString("%1 (%2)   •   %3 recovered files   •   %4\n"
                                  "Replace these Xbox files with the recovered packages in binary mode?\n"
                                  "Only files with readable song metadata and a reversible conversion are listed.")
                              .arg(profile, ftp.host).arg(queue.size()).arg(bytes(total)));
            go->setText("Replace on Xbox in binary mode");
        }
        if (force) {
            dlg.setWindowTitle("Force delete Xbox files");
            label.setText(QString("%1 (%2:%3)   •   %4 files   •   %5\n"
                                  "Permanent deletion. Backup and content checks are bypassed.\n"
                                  "These files may be your only copies. Type DELETE to continue.")
                              .arg(profile, ftp.host).arg(ftp.port).arg(queue.size()).arg(bytes(total)));
            confirmation.setAccessibleName("Type DELETE to confirm permanent Xbox file deletion");
            layout.addWidget(&confirmation);
            go->setText("Permanently delete from Xbox");
            go->setEnabled(false);
            connect(&confirmation, &QLineEdit::textChanged, &dlg,
                    [go](const QString &text) { go->setEnabled(text == "DELETE"); });
        }
        go->setAutoDefault(false);
        buttons.button(QDialogButtonBox::Cancel)->setDefault(true);
        connect(go, &QPushButton::clicked, &dlg, &QDialog::accept);
        connect(&buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        layout.addWidget(&buttons);
        dlg.resize(860, 560);
        if (dlg.exec() != QDialog::Accepted || (force && confirmation.text() != "DELETE"))
            return false;
        skipVerification = mode == Transfer::Remove && skip.isChecked();
        return true;
    }
    void transferQueue(Transfer mode, QSet<QString> uploads = {}, List batch = {}) {
        const bool removal = mode != Transfer::Upload;
        const bool force = mode == Transfer::ForceDelete;
        require(force || !root.isEmpty(), "Choose a library first.");
        QHash<QString, Object> selected;
        if (removal) {
            if (batch.isEmpty())
                batch = selectedRemote();
            for (const auto &r : batch)
                selected[str(r, "path")] = r;
        } else
            require(!uploads.empty() || !marks.empty(), "Mark songs or artists before uploading.");
        auto savedProfile = profile;
        auto ftp = console(false);
        if (ftp.host.isEmpty())
            return;
        require(!removal || (savedProfile == profile && settings.contains(prefix() + "date")),
                "Console settings changed. Scan again and reselect the files.");
        if (!fetch(ftp))
            return;
        QHash<QString, Object> local;
        for (auto p : packages)
            if (str(p, "title") != "Metadata")
                local.insert(str(p, "hash"), p);
        QStringList bases, skipped;
        QSet<QString> present, remaining, occupied;
        List queue;
        const QRegularExpression content(R"(^(/[^/]+/Content/0000000000000000)(?:/|$))",
                                         QRegularExpression::CaseInsensitiveOption);
        for (auto r : remote) {
            auto path = str(r, "path"), id = matchId(r);
            occupied.insert(path.toCaseFolded());
            auto base = content.match(path).captured(1);
            if (!base.isEmpty() && !bases.contains(base, Qt::CaseInsensitive))
                bases << base;
            if (removal && selected.contains(path)) {
                auto expected = selected.take(path);
                auto backup = str(expected, "backup");
                require(backup.isEmpty() || backup == id,
                        "Library match changed. Unqueue and review this package again: " + path);
                require(expected["size"].toInteger() == r["size"].toInteger(),
                        "The Xbox file size changed. Review the refreshed inventory: " + path);
                require(force || (!id.isEmpty() && local.contains(id)),
                        "No unique backup for " + path + ". Import it first or use Xbox → Force delete selected files.");
                auto p = local.value(id);
                p["path"] = path;
                p["size"] = r.value("size");
                queue << p;
            } else if (!id.isEmpty()) {
                present.insert(id);
                if (removal)
                    for (auto song : local.value(id)["songs"].toArray()) {
                        auto k = key(song.toObject());
                        if (!k.isEmpty())
                            remaining.insert(k);
                    }
            }
        }
        require(selected.empty(), "Missing from the refreshed Xbox listing: " + selected.keys().join(", "));
        if (!removal) {
            for (auto dir : ftp.roots.split('\n')) {
                auto base = content.match(dir.trimmed()).captured(1);
                if (!base.isEmpty() && !bases.contains(base, Qt::CaseInsensitive))
                    bases << base;
            }
            require(!bases.empty(), "Scan a drive's Content/0000000000000000 folder first.");
            bool ok = false;
            auto base = QInputDialog::getItem(this, "Upload destination", "Console storage", bases, 0,
                                              false, &ok);
            if (!ok)
                return;
            for (auto p : packages) {
                bool wanted = uploads.contains(str(p, "hash"));
                if (uploads.isEmpty())
                    for (int i = 0; i < p["songs"].toArray().size(); ++i)
                        wanted |= marks.contains(mark(p, i));
                if (!wanted || str(p, "title") == "Metadata")
                    continue;
                if (present.contains(str(p, "hash"))) {
                    skipped << "Likely on console: " + str(p, "name");
                    continue;
                }
                p["base"] = base;
                p["selectedPackage"] = !uploads.empty();
                queue << p;
            }
            require(!queue.isEmpty() || !skipped.isEmpty(), "No marked packages in this library.");
        }
        const auto rules = omissions();
        Job checks;
        if (!removal && !run("Checking local packages", checks, [&] {
                for (int i = 0; i < queue.size(); ++i) {
                    auto &p = queue[i];
                    checks.item(i + 1, queue.size(), str(p, "name"));
                    auto path = QDir(root).filePath(str(p, "rel"));
                    require(hashFile(checks, path) == str(p, "hash"), "Local package changed: " + path);
                    auto target = uploadPath(p, str(p, "base"));
                    require(!omitted(rules, target), "Destination omitted from scans: " + target +
                                "\nReview Xbox → Scan exclusions before uploading.");
                    bool covered = false;
                    for (auto dir : ftp.roots.split('\n', Qt::SkipEmptyParts)) {
                        dir = dir.trimmed();
                        if (!dir.endsWith('/'))
                            dir += "/";
                        if (target.startsWith(dir, Qt::CaseInsensitive))
                            covered = true;
                    }
                    require(covered,
                            "Add the destination to the profile's scan folders first: " + target);
                    require(!occupied.contains(target.toCaseFolded()),
                            "Destination conflict: " + target);
                    occupied.insert(target.toCaseFolded());
                    p["path"] = target;
                }
            }))
            return;
        executeQueue(mode, ftp, queue, remaining, skipped);
    }
    void executeQueue(Transfer mode, const Ftp &ftp, const List &queue, const QSet<QString> &remaining,
                      const QStringList &skipped) {
        const bool force = mode == Transfer::ForceDelete;
        const bool removal = mode == Transfer::Remove || force;
        const bool repair = mode == Transfer::Repair;
        bool skipVerification = false;
        if (!reviewQueue(mode, ftp, queue, remaining, skipped, skipVerification))
            return;
        Job job;
        int completed = 0;
        run(force ? "Force delete" : skipVerification ? "Remove without verification"
            : removal ? "Verify and remove" : "Upload and verify", job, [&] {
            // Check the entire batch before deleting the first package.
            if (mode == Transfer::Remove && !skipVerification && queue.size() > 1) {
                for (int i = 0; i < queue.size(); ++i) {
                    const auto &p = queue.at(i);
                    auto path = QDir(root).filePath(str(p, "rel"));
                    job.item(i + 1, queue.size(), "Checking backups — " + path);
                    require(hashFile(job, path) == str(p, "hash"), "Backup unavailable or changed: " + path);
                }
            }
            for (const auto &p : queue) {
                job.check();
                auto path = str(p, "path"), hash = str(p, "hash"),
                     source = repair ? str(p, "source") : QDir(root).filePath(str(p, "rel"));
                try {
                    if (force || skipVerification) {
                        job.item(completed + 1, queue.size(), "Check path and delete — " + path);
                        ftp.removeUnverified(job, path, p["size"].toInteger());
                        job.history << (force ? "Force deleted without backup verification: "
                                              : "Removed without verification: ") + path;
                        ++completed;
                        continue;
                    }
                    job.item(completed + 1, queue.size(), "Checking local copy — " + path);
                    require(hashFile(job, source) == hash, "Backup unavailable or changed: " + source);
                    job.item(completed + 1, queue.size(),
                             (removal ? "Verify before removal — " : "Upload and read back — ") + path);
                    if (removal)
                        ftp.removePackage(job, path, hash);
                    else if (repair) {
                        const auto original = str(p, "original");
                        require(!original.isEmpty() && original != hash, "Invalid recovery reference");
                        ftp.sendPackage(job, source, path, hash, original);
                    } else
                        ftp.sendPackage(job, source, path, hash);
                    job.history << (removal ? "Removed " : repair ? "Repaired in binary mode " : "Uploaded ") + path;
                    ++completed;
                } catch (const std::exception &e) {
                    job.history << "Stopped — check " + path + " — " + e.what();
                    throw;
                }
            }
        });
        if (removal && completed && !removals.isEmpty())
            changeRemovals(queue.mid(0, completed), false);
        auto result = QString("%1 of %2 packages completed.").arg(completed).arg(queue.size());
        if (!fetch(ftp)) {
            settings.setValue(prefix() + "date", "Refresh required");
            refresh();
            result += " Scan again before relying on this inventory.";
        }
        info("Transfer results", result + "\n" + job.history.join('\n'));
    }
    void planPackage() {
        require(table->property("mode") == "packages", "Select source packages in the Packages view.");
        QMap<QString, QList<QPair<Object, QString>>> tracks;
        int sourceCount = 0;
        for (auto row : table->selectedItems()) {
            if (row->isHidden())
                continue;
            const auto &package = packages.at(row->data(0, Qt::UserRole).toInt());
            if (str(package, "title") == "Metadata")
                continue;
            ++sourceCount;
            for (const auto &entry : package["songs"].toArray()) {
                auto song = entry.toObject();
                auto group = key(song);
                if (group.isEmpty() || str(song, "Song").trimmed().isEmpty())
                    group = songName(song);
                tracks[group].append({song, str(package, "rel")});
            }
        }
        require(!tracks.isEmpty(), "Select at least one package with songs.");
        QDialog dialog(this);
        dialog.setWindowTitle("Plan a song package");
        QVBoxLayout layout(&dialog);
        QLabel help("Uncheck tracks to leave them out. Compare possible overlaps using the source "
                    "package, shortname and song ID. This preview does not create a package file.");
        help.setWordWrap(true);
        layout.addWidget(&help);
        QTreeWidget list;
        list.setHeaderLabels({"Song", "Source package", "Shortname", "Song ID"});
        list.setColumnWidth(0, 300);
        list.setColumnWidth(1, 320);
        int overlaps = 0;
        for (const auto &group : std::as_const(tracks)) {
            QTreeWidgetItem *parent = nullptr;
            if (group.size() > 1) {
                ++overlaps;
                parent = new QTreeWidgetItem(&list, {songName(group.first().first) + " (possible overlap)"});
            }
            for (const auto &[song, path] : group) {
                QStringList cells{songName(song), path, str(song, "Shortname"), str(song, "ID")};
                auto item = parent ? new QTreeWidgetItem(parent, cells) : new QTreeWidgetItem(&list, cells);
                item->setCheckState(0, Qt::Checked);
            }
        }
        list.expandAll();
        layout.addWidget(&list);
        QLabel summary;
        auto update = [&] {
            int included = 0;
            for (QTreeWidgetItemIterator it(&list, QTreeWidgetItemIterator::Checked); *it; ++it)
                ++included;
            summary.setText(QString("%1 tracks included · %2 source packages · %3 possible overlap groups")
                                .arg(included).arg(sourceCount).arg(overlaps));
        };
        connect(&list, &QTreeWidget::itemChanged, &dialog, update);
        update();
        layout.addWidget(&summary);
        QDialogButtonBox buttons(QDialogButtonBox::Close);
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout.addWidget(&buttons);
        dialog.resize(980, 580);
        dialog.exec();
    }
    void preview() {
        QStringList lines;
        QHash<QString, QStringList> versions;
        for (const auto &p : packages) {
            if (str(p, "title") == "Metadata")
                continue;
            for (auto song : p["songs"].toArray()) {
                auto k = key(song.toObject());
                if (!k.isEmpty())
                    versions[k] << str(p, "rel");
            }
        }
        int count = 0, extras = 0;
        qint64 total = 0;
        for (auto p : packages) {
            auto songs = p["songs"].toArray();
            QStringList selected, other;
            for (int i = 0; i < songs.size(); ++i) {
                auto song = songs[i].toObject();
                if (!marks.contains(mark(p, i))) {
                    other << songName(song);
                    continue;
                }
                selected << songName(song);
                auto alternatives = versions.value(key(song));
                alternatives.removeAll(str(p, "rel"));
                if (!alternatives.empty())
                    selected << "    Other possible versions: " + alternatives.join(", ");
            }
            if (selected.empty())
                continue;
            ++count;
            total += p["size"].toInteger();
            extras += other.size();
            lines << "\n" + str(p, "rel") +
                         QString("   Marked %1 of %2   ").arg(selected.size()).arg(songs.size()) +
                         bytes(p["size"].toInteger())
                  << selected;
            if (!other.empty())
                lines << "Also included:" << other;
        }
        info("Sync preview",
             QString("%1 packages  ·  %2  ·  %3 extra tracks\nPreview only. No console changes.")
                     .arg(count)
                     .arg(bytes(total))
                     .arg(extras) +
                 "\n" + lines.join('\n'));
    }
    void safe(std::function<void()> fn) {
        try {
            fn();
        } catch (std::exception &e) {
            QMessageBox::warning(this, "Operation failed", e.what());
        }
    }
    void saveColumns() {
        auto mode = table->property("mode").toString();
        if (!mode.isEmpty()) {
            settings.setValue("columns/" + mode, table->header()->saveState());
            settings.setValue("hasCount/" + mode, true);
        }
    }
    void closeEvent(QCloseEvent *e) override {
        saveColumns();
        settings.setValue("geometry", saveGeometry());
        QMainWindow::closeEvent(e);
    }
    void dragEnterEvent(QDragEnterEvent *e) override {
        if (e->mimeData()->hasUrls())
            e->acceptProposedAction();
    }
    void dropEvent(QDropEvent *e) override {
        QStringList files;
        for (auto url : e->mimeData()->urls())
            if (url.isLocalFile())
                files << url.toLocalFile();
        safe([&] { import(files); });
    }

  public:
    Manager() {
        auto data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        require(QDir().mkpath(data), "Cannot create local catalogue folder");
        db.setDatabaseName(data + "/library.sqlite");
        require(db.open(), db.lastError().text());
        QSqlQuery q(db);
        require(q.exec("CREATE TABLE IF NOT EXISTS inventory(scope TEXT, id TEXT, data BLOB, PRIMARY "
                       "KEY(scope,id))"),
                q.lastError().text());
        setWindowTitle("Rock Band Songs Manager 360");
        resize(1250, 760);
        restoreGeometry(settings.value("geometry").toByteArray());
        setAcceptDrops(true);
        auto bar = addToolBar("Library");
        bar->setMovable(false);
        auto file = menuBar()->addMenu("&Library"), sync = menuBar()->addMenu("&Sync"),
             consoleMenu = menuBar()->addMenu("&Xbox");
        auto action = [&](QMenu *menu, QString label, std::function<void()> fn, bool toolbar = true) {
            auto a = menu->addAction(label);
            connect(a, &QAction::triggered, this, [this, fn] { safe(fn); });
            if (toolbar)
                bar->addAction(a);
            return a;
        };
        action(file, "Choose library…", [&] { choose(); }, false);
        action(file, "Import files…", [&] {
            import(QFileDialog::getOpenFileNames(this, "Choose packages or archives"));
        })->setShortcut(QKeySequence::Open);
        action(file, "Import folder…", [&] {
            auto path = QFileDialog::getExistingDirectory(this, "Choose source folder");
            if (!path.isEmpty())
                import({path});
        });
        action(file, "Plan a song package…", [&] { planPackage(); }, false);
        action(file, "Refresh index", [&] { index(); }, false);
        action(file, "Error log", [&] { info("Session errors", errors.join('\n')); }, false);
        bar->addSeparator();
        action(consoleMenu, "Console profiles…", [&] { console(true); }, false);
        auto manage = action(consoleMenu, "Scan exclusions…", [&] { manageOmissions(); }, false);
        action(consoleMenu, "Scan Xbox", [&] {
            auto ftp = console(false);
            if (!ftp.host.isEmpty())
                fetch(ftp);
        });
        auto download = action(consoleMenu, "Import from Xbox", [&] { import({}, selectedRemote()); });
        action(consoleMenu, "Force download…", [&] { import({}, selectedRemote(), true); }, false);
        auto remove = action(consoleMenu, "Remove selected packages from Xbox…",
                             [&] { transferQueue(Transfer::Remove); }, false);
        action(consoleMenu, "Add to removal queue", [&] { changeRemovals(selectedRemote(), true); }, false);
        action(consoleMenu, "Removal queue…", [&] { removalQueue(); }, false);
        auto forceDelete = action(consoleMenu, "Force delete selected files…",
                                  [&] { transferQueue(Transfer::ForceDelete); }, false);
        action(
            consoleMenu, "Transfer history",
            [&] {
                info("Transfer history", settings.value("transferHistory").toStringList().join('\n'));
            },
            false);
        bar->addSeparator();
        auto markAction = action(sync, "Mark songs", [&] { select(false, true); });
        auto artist = action(sync, "Mark artist", [&] { select(true, true); });
        auto clear = action(sync, "Unmark", [&] { select(false, false); });
        action(sync, "Preview sync", [&] { preview(); });
        action(sync, "Upload marked…", [&] { transferQueue(Transfer::Upload); });
        search->setPlaceholderText("Search all columns");
        search->setClearButtonEnabled(true);
        search->setAccessibleName("Search library");
        bar->addSeparator();
        bar->addWidget(search);
        connect(new QShortcut(QKeySequence::Find, this), &QShortcut::activated, search, [this] {
            search->setFocus();
            search->selectAll();
        });
        filterTimer.setSingleShot(true);
        connect(search, &QLineEdit::textChanged, this, [&] { filterTimer.start(160); });
        connect(&filterTimer, &QTimer::timeout, this, [&] { filter(); });
        auto split = new QSplitter;
        setCentralWidget(split);
        split->addWidget(views);
        views->addItems({"All songs", "Packages", "Duplicates", "ID conflicts", "Marked for sync",
                         "Xbox files", "Unmatched Xbox", "No Xbox match", "Mismatches",
                         "Xbox comparison"});
        views->setSpacing(4);
        views->setCurrentRow(0);
        views->setMaximumWidth(225);
        auto right = new QSplitter(Qt::Vertical);
        split->addWidget(right);
        auto listing = new QWidget;
        auto layout = new QVBoxLayout(listing);
        layout->setContentsMargins(0, 0, 0, 0);
        comparisonFilter->addItems({"Everything", "On both (likely or verified)", "Xbox only (no library match)",
                                    "Library only (no Xbox match)", "Mismatches", "Duplicate songs on Xbox"});
        comparisonFilter->setAccessibleName("Filter Xbox comparison");
        connect(comparisonFilter, &QComboBox::currentIndexChanged, this, [this] { filter(); });
        layout->addWidget(comparisonFilter);
        layout->addWidget(table);
        layout->addWidget(player);
        auto space = new QShortcut(QKeySequence(Qt::Key_Space), table);
        space->setContext(Qt::WidgetShortcut);
        connect(space, &QShortcut::activated, player, &Player::toggle);
        connect(table, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *row) {
            if (row->data(0, Qt::UserRole + 4).isValid()) player->toggle();
        });
        right->addWidget(listing);
        right->addWidget(details);
        details->setReadOnly(true);
        split->setSizes({175, 1075});
        right->setSizes({520, 135});
        table->setRootIsDecorated(false);
        table->setUniformRowHeights(true);
        table->setAlternatingRowColors(true);
        table->setSelectionMode(QAbstractItemView::ExtendedSelection);
        table->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(table, &QTreeWidget::customContextMenuRequested, this,
                [this, manage, forceDelete, remove, download, markAction, artist, clear](QPoint pos) {
            if (table->property("mode") == "remote" || table->property("mode") == "comparison")
                safe([&] { xboxMenu(pos, manage, forceDelete, remove, download); });
            else if (table->property("mode") == "songs") {
                auto row = table->itemAt(pos);
                if (!row)
                    return;
                if (!row->isSelected()) {
                    table->clearSelection();
                    table->setCurrentItem(row);
                }
                table->setCurrentItem(row, 0, QItemSelectionModel::NoUpdate);
                QMenu menu;
                player->addActionTo(menu);
                menu.addSeparator();
                menu.addActions({markAction, artist, clear});
                menu.exec(table->viewport()->mapToGlobal(pos));
            }
        });
        table->header()->setSectionsMovable(true);
        table->header()->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(table->header(), &QWidget::customContextMenuRequested, this, [&](QPoint pos) {
            QMenu menu;
            for (int c = 0; c < table->columnCount(); ++c) {
                auto a = menu.addAction(table->headerItem()->text(c));
                a->setCheckable(true);
                a->setChecked(!table->isColumnHidden(c));
                connect(a, &QAction::toggled, this,
                        [this, c](bool on) { table->setColumnHidden(c, !on); });
            }
            menu.exec(table->header()->mapToGlobal(pos));
        });
        connect(table, &QTreeWidget::currentItemChanged, this, [&](QTreeWidgetItem *row) {
            selectTrack(row);
            details->setPlainText(row ? row->data(0, Qt::UserRole + 2).toString() : QString());
        });
        connect(views, &QListWidget::currentRowChanged, this, [&] { render(); });
        statusBar()->addWidget(status, 1);
        statusBar()->addPermanentWidget(queueButton);
        connect(queueButton, &QPushButton::clicked, this, [this] { safe([&] { removalQueue(); }); });
        refresh();
        if (root.isEmpty())
            QTimer::singleShot(0, this, [&] { safe([&] { choose(); }); });
    }
};
} // namespace
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setOrganizationName("RBSM360");
    app.setApplicationName("Rock Band Songs Manager 360");
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        return 1;
    int result = 1;
    try {
        Manager window;
        window.show();
        result = app.exec();
    } catch (std::exception &e) {
        QMessageBox::critical(nullptr, "Startup failed", e.what());
    }
    curl_global_cleanup();
    return result;
}
