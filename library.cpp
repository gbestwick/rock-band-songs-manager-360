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
    return o;
}
} // namespace
void scan(Job &job, QStringList inputs, QString root, List known, QString scratch, bool rebuild,
          const List &downloads, const Ftp &ftp) {
    QHash<QString, Object> byHash;
    QHash<QString, int> pending;
    for (auto p : known)
        byHash.insert(str(p, "hash"), p);
    auto inspect = [&](QString path, QString remote = {}) {
        job.check();
        auto input = fs::u8path(path.toStdString());
        auto member = [&](std::ifstream &in, uint64_t offset, uint64_t length, std::string memberName) {
            job.check();
            auto origin = remote.isEmpty() ? path : remote;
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
            if (!rebuild && remote.isEmpty() && scanArchive(input, member))
                return;
            std::ifstream file(input, std::ios::binary);
            require(bool(file), "Cannot open file");
            member(file, 0, fs::file_size(input), {});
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
