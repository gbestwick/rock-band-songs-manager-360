#include "manager.h"
#include <algorithm>
#include <curl/curl.h>

namespace {
size_t receive(char *data, size_t n, size_t size, void *out) {
    auto dev = static_cast<QIODevice *>(out);
    if (!dev || (qobject_cast<QBuffer *>(dev) && dev->size() > 32 * 1024 * 1024))
        return 0;
    auto written = dev->write(data, n * size);
    return written < 0 ? 0 : written;
}
size_t sendFile(char *data, size_t n, size_t size, void *in) {
    auto got = static_cast<QIODevice *>(in)->read(data, n * size);
    return got < 0 ? CURL_READFUNC_ABORT : got;
}
struct Meter {
    Job &job;
    QElapsedTimer timer;
};
int progress(void *data, curl_off_t dl, curl_off_t received, curl_off_t ul, curl_off_t sent) {
    auto &meter = *static_cast<Meter *>(data);
    auto &job = meter.job;
    job.length = dl + ul;
    job.transferred = received + sent;
    auto ms = meter.timer.elapsed();
    job.rate = ms > 0 ? (received + sent) * 1000 / ms : 0;
    return job.cancel.load();
}
} // namespace

bool validFtpPath(const QString &path) {
    return path.startsWith('/') &&
           path == QDir::cleanPath(path) + (path.endsWith('/') && path != "/" ? "/" : "") &&
           !path.contains(QRegularExpression(R"([\x00-\x1f\\])")) && !path.split('/').contains("..");
}

void Ftp::transfer(Job &job, QString path, QIODevice *dev, bool sending, QStringList commands, bool ascii) const {
    job.check();
    require(validFtpPath(path) && !host.isEmpty(), "Invalid FTP host or path");
    QUrl url;
    url.setScheme("ftp");
    url.setHost(host);
    url.setPort(port);
    url.setPath("/" + path);
    require(url.isValid() && !url.host().isEmpty(), "Invalid console address");
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(curl_easy_init(), curl_easy_cleanup);
    auto c = handle.get();
    require(c, "Cannot initialise FTP");
    char error[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(c, CURLOPT_URL, url.toEncoded().constData());
    curl_easy_setopt(c, CURLOPT_USERNAME, user.toUtf8().constData());
    curl_easy_setopt(c, CURLOPT_PASSWORD, password.toUtf8().constData());
    curl_easy_setopt(c, CURLOPT_PROXY, "");
    curl_easy_setopt(c, CURLOPT_TRANSFERTEXT, ascii && !sending ? 1L : 0L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 12L);
    curl_easy_setopt(c, CURLOPT_FTP_RESPONSE_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
    Meter meter{job, {}};
    meter.timer.start();
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &meter);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, dev);
    if (sending) {
        curl_easy_setopt(c, CURLOPT_UPLOAD, 1L);
        curl_easy_setopt(c, CURLOPT_FTP_CREATE_MISSING_DIRS, long(CURLFTP_CREATE_DIR_RETRY));
        curl_easy_setopt(c, CURLOPT_READFUNCTION, sendFile);
        curl_easy_setopt(c, CURLOPT_READDATA, dev);
        curl_easy_setopt(c, CURLOPT_INFILESIZE_LARGE, curl_off_t(dev->size()));
    }
    curl_slist *cmds = nullptr;
    if (!commands.isEmpty()) {
        for (const auto &command : commands) {
            auto next = curl_slist_append(cmds, command.toUtf8().constData());
            if (!next) {
                curl_slist_free_all(cmds);
                throw std::runtime_error("FTP command allocation failed");
            }
            cmds = next;
        }
        curl_easy_setopt(c, CURLOPT_QUOTE, cmds);
        curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    }
    CURLcode code;
    for (int attempt = 1;; ++attempt) {
        job.check();
        meter.timer.restart();
        code = curl_easy_perform(c);
        // Only retry transient failures on reads and uploads to our private staging name.
        if (attempt >= 3 || cmds || job.cancel ||
            (code != CURLE_OPERATION_TIMEDOUT && code != CURLE_COULDNT_CONNECT &&
             code != CURLE_PARTIAL_FILE && code != CURLE_RECV_ERROR && code != CURLE_SEND_ERROR))
            break;
        if (dev->isSequential())
            break;
        if (!sending) {
            if (auto *file = qobject_cast<QFile *>(dev)) {
                if (!file->resize(0))
                    break;
            } else if (auto *buffer = qobject_cast<QBuffer *>(dev)) {
                buffer->buffer().clear();
            } else {
                break;
            }
        }
        if (!dev->seek(0))
            break;
        job.history << QString("Retry %1 of 2 — %2").arg(attempt).arg(path);
        QThread::msleep(300 * attempt);
    }
    job.length = 0;
    curl_slist_free_all(cmds);
    require(code == CURLE_OK,
            path + " — " + QString::fromUtf8(*error ? error : curl_easy_strerror(code)));
}
bool omitted(const QStringList &rules, const QString &path) {
    for (const auto &rule : rules) {
        // Keep the slash in folder rules so /Pack/ never matches /Pack2/.
        if (rule.endsWith('/') ? path.startsWith(rule, Qt::CaseInsensitive)
                               : path.compare(rule, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

// The default targets and content types come from RB3-Xbox360-Title-IDs.json.
static int songPathDepth(const QString &path, bool blitz) {
    const auto parts = path.toUpper().split('/', Qt::SkipEmptyParts);
    if (parts.size() > 1 && parts[1] != "CONTENT")
        return -1;
    if (parts.size() > 2 && parts[2] != "0000000000000000")
        return -1;
    if (parts.size() > 3 && parts[3] != "45410829" && parts[3] != "45410869" &&
        parts[3] != "45410914" && !(blitz && parts[3] == "5841122D"))
        return -1;
    if (parts.size() > 4 && parts[4] != "00000001" && parts[4] != "00000002")
        return -1;
    return parts.size();
}

void Ftp::list(Job &job, bool recursive, const QStringList &rules) const {
    QRegularExpression unixLine(R"(^([d-])\S*\s+\d+\s+\S+\s+\S+\s+(\d+)\s+\S+\s+\d+\s+\S+\s(.+)$)");
    QRegularExpression dos(R"(^\d+[-/]\d+[-/]\d+\s+\S+\s+(<DIR>|\d+)\s+(.+)$)",
                           QRegularExpression::CaseInsensitiveOption);
    auto queue = roots.split('\n', Qt::SkipEmptyParts);
    const auto scanRoots = queue;
    auto permitsBlitz = [&](const QString &path) {
        const auto volume = path.section('/', 1, 1);
        const auto prefix = "/" + volume + "/Content/0000000000000000/5841122D/";
        return std::any_of(scanRoots.cbegin(), scanRoots.cend(), [&](const QString &root) {
            auto normalized = root.trimmed();
            if (!normalized.endsWith('/'))
                normalized += "/";
            return normalized.startsWith(prefix, Qt::CaseInsensitive) &&
                   songPathDepth(normalized, true) >= 0;
        });
    };
    QSet<QString> seen;
    require(!queue.empty(), "Choose a content folder");
    while (!queue.empty()) {
        auto dir = queue.takeFirst().trimmed();
        if (!dir.endsWith('/'))
            dir += "/";
        const int depth = recursive ? songPathDepth(dir, permitsBlitz(dir)) : 5;
        if (depth < 0)
            continue;
        if (seen.contains(dir) || omitted(rules, dir))
            continue;
        seen.insert(dir);
        require(dir.count('/') < 40, "Too many nested folders");
        if (recursive)
            job.progress(dir);
        QByteArray data;
        QBuffer out(&data);
        out.open(QIODevice::WriteOnly);
        transfer(job, dir, &out);
        for (auto line : QString::fromUtf8(data).split('\n', Qt::SkipEmptyParts)) {
            if (line.endsWith('\r'))
                line.chop(1);
            if (line.isEmpty() || line.startsWith("total "))
                continue;
            auto match = unixLine.match(line);
            bool folder;
            QString name, size;
            if (match.hasMatch()) {
                folder = match.captured(1) == "d";
                size = match.captured(2);
                name = match.captured(3);
            } else {
                match = dos.match(line);
                require(match.hasMatch(), "Unrecognised FTP listing: " + line.left(100));
                size = match.captured(1);
                folder = size.startsWith('<');
                name = match.captured(2);
            }
            if (name == "." || name == "..")
                continue;
            require(!name.contains('/') && validFtpPath(dir + name) &&
                        !name.contains(QChar::ReplacementCharacter),
                    "Unsupported FTP filename");
            if (folder && recursive)
                queue << dir + name + "/";
            else if (depth >= 5 && !omitted(rules, dir + name))
                job.result.append(Object{{"path", dir + name}, {"size", folder ? -1 : size.toLongLong()}});
        }
    }
}
void Ftp::download(Job &job, Object remote, QString target, bool ascii) const {
    const auto expected = remote["size"].toInteger();
    const auto path = str(remote, "path");
    const QStorageInfo storage(QFileInfo(target).absolutePath());
    if (storage.isReady() && storage.bytesAvailable() >= 0)
        require(storage.bytesAvailable() >= expected, path + " needs " + bytes(expected) +
                                                          " but the library has " +
                                                          bytes(storage.bytesAvailable()) + " free");
    QFile file(target);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        throw std::runtime_error((target + " — " + file.errorString()).toStdString());
    try {
        transfer(job, path, &file, false, {}, ascii);
    } catch (const std::exception &) {
        if (file.error() != QFileDevice::NoError)
            throw std::runtime_error((target + " — " + file.errorString()).toStdString());
        throw;
    }
    if (!file.flush())
        throw std::runtime_error((target + " — " + file.errorString()).toStdString());
    require(ascii || file.size() == expected, "Incomplete download: " + path);
}
QString Ftp::digest(Job &job, QString remote) const {
    class Digest : public QIODevice {
      public:
        QCryptographicHash sha{QCryptographicHash::Sha256};
        qint64 readData(char *, qint64) override { return -1; }
        qint64 writeData(const char *data, qint64 n) override {
            sha.addData(QByteArrayView(data, n));
            return n;
        }
    } out;
    out.open(QIODevice::WriteOnly | QIODevice::Unbuffered);
    transfer(job, remote, &out);
    return QString::fromLatin1(out.sha.result().toHex());
}
void Ftp::verify(Job &job, QString remote, QString hash) const {
    require(digest(job, remote) == hash, "Contents differ: " + remote);
}
void Ftp::sendPackage(Job &job, QString local, QString remote, QString hash, QString replaceHash) const {
    require(validFtpPath(remote) && !remote.endsWith('/'), "Invalid upload path");
    QFile file(local);
    require(file.open(QIODevice::ReadOnly), "Cannot read " + local);
    Ftp folder = *this;
    folder.roots = remote.left(remote.lastIndexOf('/') + 1);
    const auto temp = folder.roots + "rb-" + QUuid::createUuid().toString(QUuid::Id128) + ".part";
    auto destinationExists = [&](Job &check) {
        check.result.clear();
        folder.list(check, false);
        for (const auto &entry : std::as_const(check.result))
            if (str(entry, "path").compare(remote, Qt::CaseInsensitive) == 0)
                return true;
        return false;
    };
    bool installed = false;
    try {
        transfer(job, temp, &file, true);
        verify(job, temp, hash);
        if (replaceHash.isEmpty()) {
            require(!destinationExists(job), "Destination already exists: " + remote);
            transfer(job, "/", nullptr, false, {"RNFR " + temp, "RNTO " + remote});
            return;
        }
        verify(job, remote, replaceHash);
        job.check();
        // Finish the swap or restore the original even if cancellation arrives between renames.
        Job swap;
        const auto backup = folder.roots + "rb-" + QUuid::createUuid().toString(QUuid::Id128) + ".part";
        auto rename = [&](const QString &from, const QString &to) {
            transfer(swap, "/", nullptr, false, {"RNFR " + from, "RNTO " + to});
        };
        job.progress("Installing verified repair — " + remote);
        try {
            rename(remote, backup);
            verify(swap, backup, replaceHash);
            require(!destinationExists(swap), "Destination changed during repair: " + remote);
            rename(temp, remote);
            installed = true;
            verify(swap, remote, hash);
        } catch (...) {
            try {
                if (!destinationExists(swap)) {
                    rename(backup, remote);
                    verify(swap, remote, replaceHash);
                    job.history << "Restored original: " + remote;
                } else {
                    job.errors << "Check Xbox file and possible backup: " + remote + "\n" + backup;
                }
            } catch (...) {
                job.errors << "Check original Xbox file: " + remote + " and backup: " + backup;
            }
            throw;
        }
        try {
            transfer(swap, "/", nullptr, false, {"DELE " + backup});
        } catch (...) {
            job.errors << "Repair verified. Check for leftover backup: " + backup;
            job.history << job.errors.last();
        }
    } catch (...) {
        if (!replaceHash.isEmpty())
            job.history << job.errors;
        if (installed)
            throw;
        Job cleanup;
        try {
            transfer(cleanup, "/", nullptr, false, {"DELE " + temp});
        } catch (...) {
            job.errors << "Check for unfinished upload: " + temp;
        }
        throw;
    }
}
void Ftp::removePackage(Job &job, QString remote, QString hash) const {
    require(validFtpPath(remote) && !remote.endsWith('/'), "Expected package path");
    verify(job, remote, hash);
    transfer(job, "/", nullptr, false, {"DELE " + remote});
}

void Ftp::removeUnverified(Job &job, const QString &remote, qint64 size) const {
    require(validFtpPath(remote) && !remote.endsWith('/') && size >= 0, "Expected an Xbox file");
    Ftp folder = *this;
    folder.roots = remote.left(remote.lastIndexOf('/') + 1);
    job.result.clear();
    folder.list(job, false);
    const auto matches = std::count_if(job.result.cbegin(), job.result.cend(), [&](const Object &file) {
        return str(file, "path") == remote && file["size"].toInteger() == size;
    });
    require(matches == 1, "Xbox file missing or changed: " + remote);
    transfer(job, "/", nullptr, false, {"DELE " + remote});
}
