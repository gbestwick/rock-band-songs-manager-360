#include "player.h"

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc != 2)
        return 1;
    QJsonObject tone{{"Shortname", "tone"}, {"Song", "Tone"}};
    Playback audio;
    auto error = audio.run(argv[1], 0, tone, false);
    qInfo() << error << audio.elapsed.load() << audio.duration.load();
    if (!error.isEmpty() || audio.duration != 750 || audio.elapsed != 750)
        return 2;
    if (!audio.run(argv[1], 1, {{"Shortname", "other"}, {"Song", "Other"}}, false).startsWith("Unsupported for Preview"))
        return 3;
    audio.seek = 1650;
    QElapsedTimer timer;
    timer.start();
    error = audio.run(argv[1], 0, tone, true);
    qInfo() << error << audio.elapsed.load() << audio.duration.load() << timer.elapsed();
    if (!error.isEmpty() || audio.duration != 2000 || audio.elapsed != 2000 || timer.elapsed() < 250 ||
        timer.elapsed() > 1700)
        return 4;
    QTemporaryDir dir;
    if (!dir.isValid())
        return 5;
    QSettings settings(dir.filePath("player.ini"), QSettings::IniFormat);
    Player player(settings);
    auto play = player.findChild<QPushButton *>("playSong");
    auto stop = player.findChild<QPushButton *>("stopSong");
    auto progress = player.findChild<QSlider *>("songPosition");
    auto automatic = player.findChild<QCheckBox *>("autoPreview");
    if (!play || !stop || !progress || !automatic || play->isEnabled())
        return 6;
    auto wait = [&](auto ready) {
        timer.restart();
        while (!ready() && timer.elapsed() < 3000) {
            app.processEvents();
            QThread::msleep(5);
        }
        return ready();
    };
    player.select(argv[1], 0, tone, "Tone");
    player.toggle();
    if (!wait([&] { return progress->value() > 0; }))
        return 7;
    player.select(argv[1], 1, {{"clearVorbis", false}}, "Unsupported for Preview");
    if (play->isEnabled() || stop->isEnabled())
        return 8;
    automatic->setChecked(true);
    player.select(argv[1], 0, tone, "Tone");
    if (!wait([&] { return progress->value() > 0; }))
        return 9;
    if (!wait([&] { return play->isEnabled() && !stop->isEnabled(); }))
        return 10;
    qInfo() << "Playback controls passed";
    return 0;
}
