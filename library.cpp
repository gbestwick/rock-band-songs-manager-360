#include "inventory.h"
#include "manager.h"
#include <algorithm>
namespace fs = std::filesystem;
QString hashFile(Job &job, QString path, QIODevice *copy, QString compare) {
    QFile f(path), other(compare);
    require(f.open(QIODevice::ReadOnly), path + " — cannot read");
    if (!compare.isEmpty())
        require(other.open(QIODevice::ReadOnly) && other.size() == f.size(),
                "Cannot verify existing package: " + compare);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    auto left = f.size();
    while (left > 0) {
        job.check();
        auto data = f.read(qMin<qint64>(1048576, left));
        require(!data.isEmpty(), "Short read: " + path);
        if (copy)
            require(copy->write(data) == data.size(), copy->errorString());
        if (other.isOpen())
            require(other.read(data.size()) == data, "Package changed during comparison: " + compare);
        hash.addData(data);
        left -= data.size();
    }
    return hash.result().toHex();
}
namespace {
QString text(const std::string &s) { return QString::fromStdString(s); }
Object metadata(const Song &s) {
    Object o{{"Artist", text(s.artist)}, {"Song", text(s.name)}, {"Album", text(s.album)},
             {"Year", text(s.year)},     {"ID", text(s.id)},     {"Shortname", text(s.key)}};
    for (auto &[key, val] : s.extra)
        o[text(key)] = text(val);
    o["clearVorbis"] = s.clearVorbis;
    o["audioVersion"] = int(s.audioVersion);
    return o;
}
} // namespace
void scan(Job &job, QStringList inputs, QString root, List known, QString scratch, bool rebuild,
          const List &downloads, const Ftp &ftp, ImportSources *sources) {
    QHash<QString, Object> byHash;
    QHash<QString, int> pending;
    for (auto p : known)
        byHash.insert(str(p, "hash"), p);
    auto inspect = [&](QString path, QString remote = {}) {
        job.check();
        auto input = fs::u8path(path.toStdString());
        ImportSource original;
        int members = 0, identified = 0;
        auto member = [&](std::ifstream &in, uint64_t offset, uint64_t length, std::string memberName) {
            job.check();
            auto origin = remote.isEmpty() ? path : remote;
            ++members;
            bool archived = !memberName.empty();
            if (archived)
                origin += "::" + text(memberName);
            auto name =
                QString(archived ? text(memberName) : origin).replace('\\', '/').section('/', -1);
            try {
                in.clear();
                std::string magic(4, 0);
                if (length < 4 || !in.seekg(offset).read(magic.data(), 4))
                    return;
                std::string title;
                std::vector<Song> songs;
                bool loose = magic != "CON " && magic != "LIVE" && magic != "PIRS";
                if (loose) {
                    if (!name.endsWith(".dta", Qt::CaseInsensitive)) {
                        if (!remote.isEmpty())
                            throw std::runtime_error("Unrecognised package");
                        return;
                    }
                    require(length <= maxDta, "Oversize DTA");
                    std::string data(length, 0);
                    require(bool(in.seekg(offset).read(data.data(), length)), "Short DTA");
                    songs = parseDta(std::move(data));
                    title = "Metadata";
                } else
                    songs = readPackage(in, offset, length, title);
                if (songs.empty())
                    return;
                QString source = path;
                if (archived) {
                    QTemporaryFile tmp(scratch + "/member-XXXXXX");
                    require(tmp.open(), tmp.errorString());
                    in.clear();
                    in.seekg(offset);
                    QByteArray buf(1048576, 0);
                    for (auto left = length; left;) {
                        job.check();
                        auto n = std::min<uint64_t>(left, buf.size());
                        require(bool(in.read(buf.data(), n)) && tmp.write(buf.data(), n) == qint64(n),
                                "Cannot stage archive member");
                        left -= n;
                    }
                    require(tmp.flush(), tmp.errorString());
                    source = tmp.fileName();
                    tmp.setAutoRemove(false);
                }
                auto hash = hashFile(job, source);
                ++identified;
                original.packages.insert(hash);
                if (!archived)
                    original.hash = hash;
                auto old = byHash.value(hash);
                bool batch = pending.contains(hash);
                if (batch)
                    old = job.result[pending[hash]];
                QJsonArray aliases = old.value("aliases").toArray();
                if (!aliases.contains(name))
                    aliases.append(name);
                // A cached match can outlive its file. Reimport missing packages.
                if (batch || (!rebuild && old.contains("rel") &&
                              QFileInfo::exists(QDir(root).filePath(str(old, "rel"))))) {
                    auto existing = str(old, "source");
                    if (existing.isEmpty())
                        existing = QDir(root).filePath(str(old, "rel"));
                    require(hashFile(job, source, nullptr, existing) == hash, "Source changed");
                    old["aliases"] = aliases;
                    old["duplicates"] = old["duplicates"].toInt() + 1;
                    if (batch)
                        job.result[pending[hash]] = old;
                    else {
                        pending[hash] = job.result.size();
                        job.result << old;
                    }
                    return;
                }
                QJsonArray rows;
                for (auto &s : songs)
                    rows.append(metadata(s));
                if (rebuild && !old.empty()) {
                    origin = str(old, "origin");
                    name = str(old, "name");
                }
                Object p{{"hash", hash},     {"name", name},           {"title", text(title)},
                         {"origin", origin}, {"size", qint64(length)}, {"aliases", aliases},
                         {"songs", rows}};
                if (rebuild)
                    p["rel"] = QDir(root).relativeFilePath(path);
                else
                    p["source"] = source;
                pending[hash] = job.result.size();
                job.result << p;
            } catch (std::exception &e) {
                job.check();
                job.errors << origin + " — " + e.what();
            }
        };
        try {
            auto errors = job.errors.size();
            bool local = !rebuild && remote.isEmpty();
            if (!local || !scanArchive(input, member, [&] {
                    if (sources) original.hash = hashFile(job, path);
                })) {
                std::ifstream file(input, std::ios::binary);
                require(bool(file), "Cannot open file");
                member(file, 0, fs::file_size(input), {});
            }
            // Keep mixed archives intact, including any files the scanner skipped.
            if (sources && local && identified && identified == members && errors == job.errors.size())
                sources->insert(QFileInfo(path).absoluteFilePath(), original);
        } catch (std::exception &e) {
            job.check();
            job.errors << path + " — " + e.what();
        }
    };
    for (qsizetype i = 0; i < downloads.size(); ++i) {
        job.check();
        const auto &file = downloads.at(i);
        const auto remote = str(file, "path");
        const auto dest = QDir(scratch).filePath(QString::number(i));
        job.item(i + 1, downloads.size(), remote);
        try {
            ftp.download(job, file, dest);
        } catch (const std::exception &e) {
            job.history << "Download stopped — " + remote;
            job.check();
            job.errors
                << QString("Stopped at %1 of %2: %3").arg(i + 1).arg(downloads.size()).arg(e.what());
            break;
        }
        job.history << "Downloaded " + remote;
        const auto before = job.result.size();
        inspect(dest, remote);
        // Only a newly staged package needs its file to survive until review.
        if (job.result.size() == before || str(job.result.last(), "source") != dest)
            require(QFile::remove(dest), "Cannot clean up download: " + dest);
    }
    QStringList files;
    for (auto path : inputs) {
        if (QFileInfo(path).isDir()) {
            job.progress("Counting files in " + path);
            QDirIterator it(path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                job.check();
                files << it.next();
            }
        } else
            files << path;
    }
    for (qsizetype i = 0; i < files.size(); ++i) {
        job.item(i + 1, files.size(), files.at(i));
        inspect(files.at(i));
    }
}
namespace {
// Undo only the observed CRLF -> CRCRLF expansion. Carry partial sequences between reads.
QString recoverBytes(Job &job, const QString &binary, const QString &target, QString &expected) {
    QFile input(binary), output(target);
    require(input.open(QIODevice::ReadOnly) && output.open(QIODevice::WriteOnly | QIODevice::NewOnly),
            "Cannot open recovery files");
    QCryptographicHash original(QCryptographicHash::Sha256);
    QCryptographicHash recovered(QCryptographicHash::Sha256);
    QByteArray carry;
    while (!input.atEnd()) {
        job.check();
        auto block = input.read(1024 * 1024);
        require(!block.isEmpty(), "Cannot read binary package");
        original.addData(block);
        block.prepend(carry);
        carry.clear();
        if (!input.atEnd()) {
            const int keep = block.endsWith("\r\r") ? 2 : block.endsWith('\r') ? 1 : 0;
            carry = block.right(keep);
            block.chop(keep);
        }
        auto fixed = block;
        fixed.replace("\r\r\n", "\r\n");
        require(QByteArray(fixed).replace("\r\n", "\r\r\n") == block,
                "Does not match the known ASCII conversion");
        require(output.write(fixed) == fixed.size(), "Cannot stage recovery");
        recovered.addData(fixed);
    }
    require(output.flush() && output.size() < input.size() && output.size() % 4096 == 0,
            "No complete block-aligned package recovered");
    expected = recovered.result().toHex();
    return original.result().toHex();
}
} // namespace

void recoverPackages(Job &job, const Ftp &ftp, const List &files, const QString &scratch) {
    for (qsizetype i = 0; i < files.size(); ++i) {
        job.check();
        const auto &file = files.at(i);
        const auto path = str(file, "path");
        const auto target = QDir(scratch).filePath(QString::number(i));
        try {
            QTemporaryDir work(scratch + "/transfer-XXXXXX");
            require(work.isValid(), "Cannot create recovery directory");
            const auto binary = work.filePath("binary"), fixed = work.filePath("fixed");
            job.item(i + 1, files.size(), "ASCII download — " + path);
            ftp.download(job, file, target, true);
            job.item(i + 1, files.size(), "Binary comparison — " + path);
            ftp.download(job, file, binary);
            QString expected;
            const auto original = recoverBytes(job, binary, fixed, expected);
            const bool asciiMatch = hashFile(job, target) == expected;
            if (!asciiMatch)
                require(QFile::remove(target) && QFile::rename(fixed, target),
                        "Cannot stage the recovered binary copy");
            const auto before = job.result.size();
            const auto errors = job.errors.size();
            scan(job, {target}, {}, {}, scratch);
            if (job.result.size() == before) {
                auto reason = job.errors.size() > errors ? job.errors.takeLast() : QString("No songs found");
                throw std::runtime_error(reason.toStdString());
            }
            auto &p = job.result.last();
            if (str(p, "hash") != expected) {
                job.result.removeLast();
                throw std::runtime_error("Staged recovery changed during inspection");
            }
            p["path"] = path;
            p["original"] = original;
            p["asciiMatch"] = asciiMatch;
            job.history << "Recovered for review: " + path;
        } catch (const std::exception &e) {
            job.check();
            QFile::remove(target);
            job.errors << path + " — " + e.what();
        }
    }
}

void publish(Job &job, QString root, List pending, QString staging) {
    QDir base(root);
    const auto total = std::count_if(pending.cbegin(), pending.cend(),
                                     [](const Object &p) { return p.contains("source"); });
    qsizetype number = 0;
    for (auto p : pending) {
        job.check();
        auto source = p.take("source").toString();
        p.remove("duplicates");
        if (source.isEmpty()) {
            job.result << p;
            continue;
        }
        auto name = str(p, "name"), hash = str(p, "hash");
        job.item(++number, total, name);
        try {
            require(base.exists(), "Library offline");
            QString folder = "Packages/" + str(p, "title");
            require(!QFileInfo(base.filePath("Packages")).isSymLink() &&
                        !QFileInfo(base.filePath(folder)).isSymLink() && base.mkpath(folder),
                    "Cannot create package directory");
            if (name.isEmpty() || name == "." || name == ".." || name.size() > 180 ||
                name.contains(QRegularExpression(R"([<>:"/\\|?*\x00-\x1F])")))
                name = hash;
            QString rel = folder + "/" + name;
            if (QFile::exists(base.filePath(rel)))
                rel = folder + "/" + hash + "-" + name;
            QTemporaryFile tmp(base.filePath(folder + "/.import-XXXXXX"));
            if (staging.isEmpty()) {
                require(tmp.open(), "Cannot stage " + name);
                require(hashFile(job, source, &tmp) == hash && tmp.flush() &&
                            tmp.size() == p["size"].toInteger(),
                        "Copy failed or source changed");
                tmp.close();
                source = tmp.fileName();
            } else {
                require(QFileInfo(source).absolutePath() == QDir(staging).absolutePath(),
                        "Unexpected staging location");
            }
            require(hashFile(job, source) == hash, "Verification failed");
            require(!QFileInfo::exists(base.filePath(rel)), "Destination exists: " + rel);
            if (staging.isEmpty()) {
                if (!tmp.rename(base.filePath(rel)))
                    throw std::runtime_error(tmp.errorString().toStdString());
                tmp.setAutoRemove(false);
            } else {
                QFile staged(source);
                if (!staged.rename(base.filePath(rel)))
                    throw std::runtime_error(staged.errorString().toStdString());
            }
            p["rel"] = rel;
            job.result << p;
        } catch (std::exception &e) {
            job.errors << name + " — " + e.what();
        }
    }
}

void removeSources(Job &job, QString root, const ImportSources &sources, const List &saved) {
    const auto library = QFileInfo(root).canonicalFilePath();
    require(!library.isEmpty(), "Library offline — source files kept");
    QHash<QString, QString> copies;
    for (const auto &p : saved)
        copies.insert(str(p, "hash"), QDir(root).filePath(str(p, "rel")));
    int number = 0;
    for (auto it = sources.cbegin(); it != sources.cend(); ++it) {
        job.check();
        const auto &path = it.key();
        job.item(++number, sources.size(), "Checking before removal — " + path);
        try {
            QFileInfo source(path);
            auto canonical = source.canonicalFilePath();
            auto relative = QDir(library).relativeFilePath(canonical);
            require(source.isFile() && !source.isSymLink() && !canonical.isEmpty() &&
                        (relative.startsWith("../") || QDir::isAbsolutePath(relative)),
                    "Source is in the library, missing or linked");
            for (const auto &hash : it->packages) {
                auto copy = copies.value(hash);
                require(!copy.isEmpty() && !QFileInfo(copy).isSymLink() &&
                            !fs::equivalent(fs::u8path(path.toStdString()), fs::u8path(copy.toStdString())) &&
                            hashFile(job, copy) == hash, "No separate verified library copy");
            }
            require(hashFile(job, path) == it->hash, "Source changed since inspection");
            job.check();
            QFile file(path);
            if (!file.remove())
                throw std::runtime_error(file.errorString().toStdString());
            job.history << "Removed import source: " + path;
        } catch (const std::exception &e) {
            job.check();
            job.errors << "Kept " + path + " — " + e.what();
        }
    }
}
