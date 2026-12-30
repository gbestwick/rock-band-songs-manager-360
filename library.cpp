#include "inventory.h"
#include "manager.h"
namespace fs = std::filesystem;
namespace {
QString hashFile(Job &job, QString path, QIODevice *copy = nullptr, QString compare = {}) {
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
          QHash<QString, QString> origins) {
    QHash<QString, Object> byHash;
    QHash<QString, int> pending;
    for (auto p : known)
        byHash.insert(str(p, "hash"), p);
    auto inspect = [&](QString path) {
        job.check();
        job.progress(path);
        auto input = fs::u8path(path.toStdString());
        auto member = [&](std::ifstream &in, uint64_t offset, uint64_t length, std::string memberName) {
            job.check();
            auto origin = origins.value(path, path);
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
                        if (origins.contains(path))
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
                if (batch || (!rebuild && !old.empty())) {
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
            if (!rebuild && !origins.contains(path) && scanArchive(input, member))
                return;
            std::ifstream file(input, std::ios::binary);
            require(bool(file), "Cannot open file");
            member(file, 0, fs::file_size(input), {});
        } catch (std::exception &e) {
            job.check();
            job.errors << path + " — " + e.what();
        }
    };
    for (auto path : inputs) {
        if (QFileInfo(path).isDir()) {
            QDirIterator it(path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (it.hasNext())
                inspect(it.next());
        } else
            inspect(path);
    }
}
void publish(Job &job, QString root, List pending) {
    QDir base(root);
    for (auto p : pending) {
        job.check();
        auto source = p.take("source").toString();
        p.remove("duplicates");
        if (source.isEmpty()) {
            job.result << p;
            continue;
        }
        auto name = str(p, "name"), hash = str(p, "hash");
        job.progress(name);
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
            require(tmp.open(), "Cannot stage " + name);
            require(hashFile(job, source, &tmp) == hash && tmp.flush() &&
                        tmp.size() == p["size"].toInteger(),
                    "Copy failed or source changed");
            tmp.close();
            require(hashFile(job, tmp.fileName()) == hash, "Verification failed");
            require(!QFileInfo::exists(base.filePath(rel)), "Destination exists: " + rel);
            require(tmp.rename(base.filePath(rel)), tmp.errorString());
            tmp.setAutoRemove(false);
            p["rel"] = rel;
            job.result << p;
        } catch (std::exception &e) {
            job.errors << name + " — " + e.what();
        }
    }
}
