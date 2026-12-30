#pragma once
#include <QtCore>
#include <atomic>
using Object = QJsonObject;
using List = QList<Object>;
struct Job {
    std::atomic_bool cancel{false};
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
struct Ftp {
    QString host, user, password, roots;
    int port = 21;
    void list(Job &) const;
    void download(Job &, Object remote, QString target) const;
    void upload(Job &, QString local, QString remote) const;
    void removePackage(Job &, QString remote) const;

  private:
    void transfer(Job &, QString path, QIODevice *device, bool upload = false,
                  QString command = {}) const;
};
void scan(Job &, QStringList inputs, QString root, List known, QString scratch, bool rebuild = false,
          const List &downloads = {}, const Ftp &ftp = {});
void publish(Job &, QString root, List pending, QString staging);
