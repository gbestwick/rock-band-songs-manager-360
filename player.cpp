#include "player.h"
#include "inventory.h"
#include "manager.h"
#include <QtConcurrent>
#include <al.h>
#include <alc.h>
#include <cmath>
#include <vorbis/vorbisfile.h>
#include "third_party/onyx_mogg/VorbisReader.h"

namespace {
struct Stream {
    const AudioRead &read;
    unsigned size, pos = 0;
    Playback &audio;
    QString error;
    static size_t get(void *out, size_t unit, size_t count, void *ptr) {
        auto &s = *static_cast<Stream *>(ptr);
        if (!unit || s.audio.stop || !s.error.isEmpty())
            return 0;
        count = std::min(count, (s.size - s.pos) / unit);
        try {
            s.read(s.pos, static_cast<char *>(out), unit * count);
            s.pos += unit * count;
            return count;
        } catch (const std::exception &e) {
            s.error = e.what();
            return 0;
        }
    }
    static int move(void *ptr, ogg_int64_t offset, int whence) {
        auto &s = *static_cast<Stream *>(ptr);
        qint64 base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? s.pos : s.size;
        if (offset < -base || offset > s.size - base)
            return -1;
        s.pos = base + offset;
        return 0;
    }
    static long tell(void *ptr) { return static_cast<Stream *>(ptr)->pos; }
};

double number(const std::vector<std::string> &values, size_t i, double fallback = 0) {
    if (i >= values.size())
        return fallback;
    bool ok;
    double n = QString::fromStdString(values[i]).toDouble(&ok);
    return ok && std::isfinite(n) ? n : fallback;
}

void output(Playback &audio, Stream &stream, const Song &song, bool full) {
    OggVorbis_File vf{};
    VorbisReader reader;
    ov_callbacks callbacks{Stream::get, Stream::move, nullptr, Stream::tell};
    if ((song.audioVersion >= 11 && song.audioVersion <= 16)) {
        unsigned char header[20];
        require(stream.size <= LONG_MAX && stream.size >= sizeof header, "Unsupported for Preview — invalid MOGG size");
        stream.read(0, reinterpret_cast<char *>(header), sizeof header);
        unsigned offset = header[4] | (header[5] << 8) | (header[6] << 16) | (header[7] << 24);
        require(header[0] == song.audioVersion && !header[1] && !header[2] && !header[3] &&
                    offset >= sizeof header && offset < stream.size, "Unsupported for Preview — invalid MOGG header");
        require(reader.Open(&stream, callbacks) == 0, "Unsupported for Preview — cannot decode MOGG");
        callbacks = {
            [](void *out, size_t unit, size_t count, void *ptr) -> size_t {
                return static_cast<VorbisReader *>(ptr)->ReadRaw(out, unit, count);
            },
            [](void *ptr, ogg_int64_t offset, int whence) -> int {
                return static_cast<VorbisReader *>(ptr)->SeekRaw(offset, whence);
            },
            nullptr,
            [](void *ptr) -> long { return static_cast<VorbisReader *>(ptr)->TellRaw(); }
        };
    }
    void *datasource = (song.audioVersion >= 11 && song.audioVersion <= 16) ? static_cast<void *>(&reader) : static_cast<void *>(&stream);
    require(ov_open_callbacks(datasource, &vf, nullptr, 0, callbacks) == 0,
            "Unsupported for Preview");
    auto clear = qScopeGuard([&] { ov_clear(&vf); });
    auto info = ov_info(&vf, 0);
    require(info && ov_streams(&vf) == 1 && info->rate >= 8000 && info->rate <= 192000 &&
                info->channels > 0 && info->channels <= 64,
            "Unsupported for Preview");
    const int rate = info->rate, channels = info->channels;
    const auto total = ov_pcm_total(&vf, 0);
    require(total > 0 && total <= 24LL * 3600 * rate, "Invalid song length");
    auto frame = [&](double ms) { return qint64(std::clamp(ms * rate / 1000., 0., double(total))); };
    auto begin = full ? 0 : frame(number(song.preview, 0));
    auto end = full ? total : frame(number(song.preview, 1));
    if (!full && (song.preview.size() < 2 || end <= begin)) {
        if (begin >= total)
            begin = 0;
        end = frame(begin * 1000. / rate + 30000);
    }
    audio.duration = (end - begin) * 1000 / rate;
    std::vector<std::array<float, 2>> gains(channels);
    for (int c = 0; c < channels; ++c) {
        double pan = std::clamp(number(song.pans, c, channels == 2 ? 2 * c - 1 : 0), -1., 1.);
        double gain = std::pow(10., std::clamp(number(song.vols, c), -100., 12.) / 20.);
        gains[c] = {float(gain * std::sqrt((1 - pan) / 2)), float(gain * std::sqrt((1 + pan) / 2))};
    }
    if (audio.stop)
        return;
    auto device = alcOpenDevice(nullptr);
    require(device, "Cannot open audio output");
    auto close = qScopeGuard([&] { alcCloseDevice(device); });
    auto context = alcCreateContext(device, nullptr);
    require(context, "Cannot create audio context");
    auto destroy = qScopeGuard([&] {
        alcMakeContextCurrent(nullptr);
        alcDestroyContext(context);
    });
    require(alcMakeContextCurrent(context), "Cannot activate audio output");
    ALuint source = 0, buffers[6]{};
    alGenSources(1, &source);
    alGenBuffers(6, buffers);
    auto release = qScopeGuard([&] {
        alSourceStop(source);
        alDeleteSources(1, &source);
        alDeleteBuffers(6, buffers);
    });
    require(alGetError() == AL_NO_ERROR, "Cannot allocate playback buffers");
    const int chunk = rate / 10;
    std::vector<short> pcm(chunk * 2);
    qint64 cursor = begin, played = begin;
    int queued = 0;
    auto fill = [&](ALuint buffer) {
        int n = 0;
        while (cursor < end && n < chunk && !audio.stop) {
            float **samples = nullptr;
            int section = 0;
            auto got =
                ov_read_float(&vf, &samples, int(std::min<qint64>(chunk - n, end - cursor)), &section);
            if (audio.stop)
                return;
            require(stream.error.isEmpty(), stream.error);
            require(got > 0 && section == 0, "Incomplete or invalid Vorbis audio");
            for (int i = 0; i < got; ++i) {
                float stereo[2]{};
                for (int c = 0; c < channels; ++c)
                    for (int side = 0; side < 2; ++side)
                        stereo[side] += samples[c][i] * gains[c][side];
                for (int side = 0; side < 2; ++side)
                    pcm[2 * n + side] = std::isfinite(stereo[side])
                                            ? short(std::clamp(stereo[side], -1.f, 1.f) * 32767)
                                            : 0;
                ++n;
            }
            cursor += got;
        }
        if (n) {
            alBufferData(buffer, AL_FORMAT_STEREO16, pcm.data(), n * 4, rate);
            alSourceQueueBuffers(source, 1, &buffer);
            ++queued;
        }
    };
    int request = 0;
    while (!audio.stop) {
        if (request >= 0) {
            alSourceStop(source);
            alSourceRewind(source);
            alSourcei(source, AL_BUFFER, 0);
            queued = 0;
            cursor = played = std::min<qint64>(begin + frame(request), end - 1);
            require(ov_pcm_seek(&vf, cursor) == 0, "Cannot seek in this song");
            for (auto buffer : buffers)
                fill(buffer);
        }
        ALint done = 0, state = 0;
        alGetSourcei(source, AL_BUFFERS_PROCESSED, &done);
        while (done-- > 0) {
            ALuint buffer;
            alSourceUnqueueBuffers(source, 1, &buffer);
            --queued;
            played = std::min<qint64>(played + chunk, end);
            fill(buffer);
        }
        audio.elapsed = (played - begin) * 1000 / rate;
        if (!queued || audio.stop)
            break;
        alSourcef(source, AL_GAIN, audio.volume.load() / 100.f);
        alGetSourcei(source, AL_SOURCE_STATE, &state);
        if (state != AL_PLAYING)
            alSourcePlay(source);
        require(alGetError() == AL_NO_ERROR, "Audio output failed");
        QThread::msleep(15);
        request = audio.seek.exchange(-1);
    }
}
} // namespace

QString Playback::run(QString path, int track, QJsonObject metadata, bool full) {
    try {
        auto file = std::filesystem::u8path(path.toStdString());
        std::ifstream in(file, std::ios::binary);
        require(bool(in), "Cannot open library package");
        std::string title;
        bool found = false;
        readPackage(in, 0, std::filesystem::file_size(file), title, track,
                    [&](const Song &s, unsigned size, const AudioRead &read) {
                        require(s.key == str(metadata, "Shortname").toStdString() &&
                                    s.name == str(metadata, "Song").toStdString(),
                                "Package changed — refresh index");
                        found = true;
                        Stream stream{read, size, 0, *this, {}};
                        output(*this, stream, s, full);
                    });
        require(found, "Unsupported for Preview");
        return {};
    } catch (const std::exception &e) {
        return QString::fromUtf8(e.what());
    }
}

Player::Player(QSettings &settings) {
    auto layout = new QHBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    auto volume = new QSlider(Qt::Horizontal);
    volume->setRange(0, 100);
    volume->setValue(settings.value("player/volume", 60).toInt());
    audio.volume = volume->value();
    volume->setFixedWidth(90);
    volume->setAccessibleName("Playback volume");
    timeline->setAccessibleName("Song position");
    timeline->setObjectName("songPosition");
    play->setObjectName("playSong");
    stop->setObjectName("stopSong");
    automatic->setObjectName("autoPreview");
    title->setTextFormat(Qt::PlainText);
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(play);
    layout->addWidget(stop);
    layout->addWidget(title, 2);
    layout->addWidget(timeline, 1);
    layout->addWidget(time);
    layout->addWidget(full);
    layout->addWidget(automatic);
    layout->addWidget(new QLabel("Volume"));
    layout->addWidget(volume);
    delay.setSingleShot(true);
    connect(&delay, &QTimer::timeout, this, &Player::start);
    connect(play, &QPushButton::clicked, this, &Player::start);
    connect(stop, &QPushButton::clicked, this, &Player::halt);
    connect(volume, &QSlider::valueChanged, this, [this, &settings](int n) {
        audio.volume = n;
        settings.setValue("player/volume", n);
    });
    connect(timeline, &QSlider::sliderReleased, this, [this] { audio.seek = timeline->value(); });
    connect(timeline, &QSlider::actionTriggered, this, [this](int action) {
        if (action != QAbstractSlider::SliderMove)
            audio.seek = timeline->sliderPosition();
    });
    connect(full, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            automatic->setChecked(false);
        if (stop->isEnabled())
            start();
    });
    connect(automatic, &QCheckBox::toggled, this, [this](bool on) {
        if (on) {
            full->setChecked(false);
            if (play->isEnabled())
                delay.start(450);
        } else
            delay.stop();
    });
    connect(&worker, &QFutureWatcher<QString>::finished, this, [this] {
        active = false;
        if (pending) {
            launch();
            return;
        }
        if (audio.stop)
            return;
        auto error = worker.result();
        halt();
        if (!error.isEmpty()) {
            if (error.startsWith("Unsupported for Preview")) {
                song["clearVorbis"] = false;
                play->setEnabled(false);
            }
            title->setText(error);
            title->setToolTip(error);
        }
    });
    auto tick = new QTimer(this);
    connect(tick, &QTimer::timeout, this, [this] {
        if (!active || audio.stop || !audio.duration || timeline->isSliderDown())
            return;
        timeline->setEnabled(true);
        timeline->setRange(0, audio.duration);
        timeline->setSingleStep(1000);
        timeline->setPageStep(5000);
        timeline->setValue(audio.elapsed);
        auto clock = [](int ms) {
            return QString("%1:%2").arg(ms / 60000).arg(ms / 1000 % 60, 2, 10, QChar('0'));
        };
        time->setText(clock(audio.elapsed) + " / " + clock(audio.duration));
        title->setText(label);
    });
    tick->start(100);
    select({}, -1, {}, "Select a library song");
}

Player::~Player() {
    audio.stop = true;
    worker.waitForFinished();
}

void Player::select(QString file, int index, QJsonObject metadata, QString description) {
    path = file;
    track = index;
    song = metadata;
    label = description;
    halt();
    if (automatic->isChecked() && play->isEnabled())
        delay.start(450);
}

void Player::halt() {
    delay.stop();
    audio.stop = true;
    pending = false;
    stop->setEnabled(false);
    play->setEnabled(!path.isEmpty() && (song["clearVorbis"].toBool(true) || (song["audioVersion"].toInt() >= 11 && song["audioVersion"].toInt() <= 16)));
    title->setText(label);
    title->setToolTip(label);
    time->clear();
    timeline->setEnabled(false);
    timeline->setValue(0);
}

void Player::toggle() {
    if (stop->isEnabled())
        halt();
    else if (play->isEnabled())
        start();
}

void Player::start() {
    halt();
    if (!play->isEnabled())
        return;
    play->setEnabled(false);
    stop->setEnabled(true);
    title->setText("Loading… " + label);
    if (active)
        pending = true;
    else
        launch();
}

void Player::launch() {
    pending = false;
    active = true;
    audio.stop = false;
    audio.duration = 0;
    audio.elapsed = 0;
    audio.seek = -1;
    worker.setFuture(QtConcurrent::run(&Playback::run, &audio, path, track, song, full->isChecked()));
}

void Player::addActionTo(QMenu &menu) {
    if (!play->isEnabled() && !stop->isEnabled()) {
        menu.addAction("Unsupported for Preview")->setEnabled(false);
        return;
    }
    menu.addAction(stop->isEnabled()   ? "Stop playback"
                   : full->isChecked() ? "Play full song"
                                       : "Play preview",
                   this, &Player::toggle);
}
