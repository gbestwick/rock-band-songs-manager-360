#pragma once
#include <QtWidgets>
#include <atomic>

struct Playback {
    std::atomic_bool stop{false};
    std::atomic_int volume{60}, elapsed{0}, duration{0}, seek{-1};
    QString run(QString path, int track, QJsonObject song, bool full);
};

class Player : public QWidget {
    Playback audio;
    QFutureWatcher<QString> worker;
    QTimer delay;
    QPushButton *play = new QPushButton("Play");
    QPushButton *stop = new QPushButton("Stop");
    QLabel *title = new QLabel;
    QLabel *time = new QLabel;
    QSlider *timeline = new QSlider(Qt::Horizontal);
    QCheckBox *full = new QCheckBox("Full song");
    QCheckBox *automatic = new QCheckBox("Auto-preview");
    QString path, label;
    QJsonObject song;
    int track = -1;
    bool pending = false, active = false;
    void start();
    void launch();
    void halt();

  public:
    explicit Player(QSettings &settings);
    ~Player() override;
    void select(QString file, int index, QJsonObject metadata, QString description);
    void toggle();
    void addActionTo(QMenu &menu);
};
