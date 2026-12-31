#pragma once
#include <QtCore>
#include <atomic>
using Object = QJsonObject;
using List = QList<Object>;
struct ImportSource {
    QString hash;
    QSet<QString> packages;
};
using ImportSources = QMap<QString, ImportSource>;
struct Job {
    std::atomic_bool cancel{false};
    std::atomic<qint64> transferred{0}, length{0}, rate{0};
    QStringList history;
    QStringList errors;
    List result;
    std::function<void(QString)> progress;
    void item(qsizetype number, qsizetype total, const QString &path) const {
        Q_ASSERT(number >= 1 && number <= total);
        progress(QString("%1 of %2  —  ").arg(number).arg(total) + path);
    }
    void check() const {
        if (cancel)
            throw std::runtime_error("Cancelled");
    }
};
inline void require(bool ok, QString why) {
    if (!ok)
        throw std::runtime_error(why.toStdString());
}
inline QString str(const Object &o, QString key) { return o.value(key).toString(); }
inline QString bytes(qint64 n) { return QLocale().formattedDataSize(n); }
bool validFtpPath(const QString &path);
bool omitted(const QStringList &rules, const QString &path);
struct Ftp {
    QString host, user, password, roots;
    int port = 21;
    void list(Job &, bool recursive = true, const QStringList &rules = {}) const;
    void download(Job &, Object remote, QString target, bool ascii = false) const;
    void sendPackage(Job &, QString local, QString remote, QString hash, QString replaceHash = {}) const;
    void removePackage(Job &, QString remote, QString hash) const;
    void removeUnverified(Job &, const QString &remote, qint64 size) const;
    QString digest(Job &, QString remote) const;
    void verify(Job &, QString remote, QString hash) const;

  private:
    void transfer(Job &, QString path, QIODevice *device, bool upload = false,
                  QStringList commands = {}, bool ascii = false) const;
};
QString hashFile(Job &, QString path, QIODevice *copy = nullptr, QString compare = {});
void scan(Job &, QStringList inputs, QString root, List known, QString scratch, bool rebuild = false,
          const List &downloads = {}, const Ftp &ftp = {}, ImportSources *sources = nullptr);
void removeSources(Job &job, QString root, const ImportSources &sources, const List &saved);
void publish(Job &, QString root, List pending, QString staging);
void recoverPackages(Job &, const Ftp &, const List &, const QString &scratch);
