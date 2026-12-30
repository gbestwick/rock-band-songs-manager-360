#include "manager.h"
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
int progress(void *job, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<Job *>(job)->cancel.load();
}
bool valid(QString path) {
    return path.startsWith('/') &&
           path == QDir::cleanPath(path) + (path.endsWith('/') && path != "/" ? "/" : "") &&
           !path.contains(QRegularExpression(R"([\x00-\x1f\\])")) && !path.split('/').contains("..");
}
} // namespace

void Ftp::transfer(Job &job, QString path, QIODevice *dev, bool sending, QString command) const {
    job.check();
    require(valid(path) && !host.isEmpty(), "Invalid FTP host or path");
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
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 12L);
    curl_easy_setopt(c, CURLOPT_FTP_RESPONSE_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &job);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, dev);
    if (sending) {
        curl_easy_setopt(c, CURLOPT_UPLOAD, 1L);
        curl_easy_setopt(c, CURLOPT_READFUNCTION, sendFile);
        curl_easy_setopt(c, CURLOPT_READDATA, dev);
        curl_easy_setopt(c, CURLOPT_INFILESIZE_LARGE, curl_off_t(dev->size()));
    }
    curl_slist *cmds = nullptr;
    if (!command.isEmpty()) {
        cmds = curl_slist_append(nullptr, command.toUtf8().constData());
        require(cmds, "FTP command allocation failed");
        curl_easy_setopt(c, CURLOPT_QUOTE, cmds);
        curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    }
    auto code = curl_easy_perform(c);
    curl_slist_free_all(cmds);
    require(code == CURLE_OK,
            path + " — " + QString::fromUtf8(*error ? error : curl_easy_strerror(code)));
}
void Ftp::list(Job &job) const {
    QRegularExpression unixLine(R"(^([d-])\S*\s+\d+\s+\S+\s+\S+\s+(\d+)\s+\S+\s+\d+\s+\S+\s(.+)$)");
    QRegularExpression dos(R"(^\d+[-/]\d+[-/]\d+\s+\S+\s+(<DIR>|\d+)\s+(.+)$)",
                           QRegularExpression::CaseInsensitiveOption);
    auto queue = roots.split('\n', Qt::SkipEmptyParts);
    QSet<QString> seen;
    require(!queue.empty(), "Choose a content folder");
    while (!queue.empty()) {
        auto dir = queue.takeFirst().trimmed();
        if (!dir.endsWith('/'))
            dir += "/";
        if (seen.contains(dir))
            continue;
        seen.insert(dir);
        require(dir.count('/') < 40, "Too many nested folders");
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
            require(!name.contains('/') && valid(dir + name) &&
                        !name.contains(QChar::ReplacementCharacter),
                    "Unsupported FTP filename");
            if (folder)
                queue << dir + name + "/";
            else
                job.result.append(Object{{"path", dir + name}, {"size", size.toLongLong()}});
        }
    }
}
void Ftp::download(Job &job, Object remote, QString target) const {
    const auto expected = remote["size"].toInteger();
    const auto path = str(remote, "path");
    const QStorageInfo storage(QFileInfo(target).absolutePath());
    if (storage.isReady() && storage.bytesAvailable() >= 0)
        require(storage.bytesAvailable() >= expected,
                path + " needs " + bytes(expected) + " but the library has " +
                    bytes(storage.bytesAvailable()) + " free");
    QFile file(target);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        throw std::runtime_error((target + " — " + file.errorString()).toStdString());
    try {
        transfer(job, path, &file);
    } catch (const std::exception &) {
        if (file.error() != QFileDevice::NoError)
            throw std::runtime_error((target + " — " + file.errorString()).toStdString());
        throw;
    }
    if (!file.flush())
        throw std::runtime_error((target + " — " + file.errorString()).toStdString());
    require(file.size() == expected, "Incomplete download: " + path);
}
void Ftp::upload(Job &job, QString local, QString remote) const {
    QFile file(local);
    require(file.open(QIODevice::ReadOnly), file.errorString());
    require(!remote.endsWith('/'), "Expected package path");
    transfer(job, remote, &file, true);
}
void Ftp::removePackage(Job &job, QString remote) const {
    require(valid(remote) && !remote.endsWith('/'), "Expected package path");
    transfer(job, "/", nullptr, false, "DELE " + remote);
}
