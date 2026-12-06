#include "speakertest.h"

#include <QAudioDevice>
#include <QAudioSink>

#include <cmath>

namespace {
// Quiet enough for headphones on the ears.
constexpr double kAmplitude = 0.22;
// The server should take the sound within this, even with deep buffers.
constexpr int kStallMs = 2500;

void writeSample(char *&out, QAudioFormat::SampleFormat format, double value) {
    switch (format) {
    case QAudioFormat::Float: {
        const float sample = float(value);
        memcpy(out, &sample, sizeof sample);
        out += sizeof sample;
        break;
    }
    case QAudioFormat::Int16: {
        const qint16 sample = qint16(std::lround(value * 32767));
        memcpy(out, &sample, sizeof sample);
        out += sizeof sample;
        break;
    }
    case QAudioFormat::Int32: {
        const qint32 sample = qint32(std::llround(value * 2147483647.0));
        memcpy(out, &sample, sizeof sample);
        out += sizeof sample;
        break;
    }
    case QAudioFormat::UInt8:
        *out++ = char(quint8(std::lround(128 + value * 127)));
        break;
    default:
        break;
    }
}
} // namespace

SpeakerTest::SpeakerTest(QObject *parent) : QObject(parent) {
    m_tick.setInterval(100);
    connect(&m_tick, &QTimer::timeout, this, &SpeakerTest::tick);
    // A headset plugged in mid-test takes over the default output.
    m_stereo = QMediaDevices::defaultAudioOutput().preferredFormat().channelCount() >= 2;
    connect(&m_devices, &QMediaDevices::audioOutputsChanged, this, [this] {
        const bool stereo = QMediaDevices::defaultAudioOutput().preferredFormat().channelCount() >= 2;
        if (stereo != m_stereo && !running()) {
            m_stereo = stereo;
            emit changed();
        }
        if (running()) {
            stop();
            start();
        }
    });
}

SpeakerTest::~SpeakerTest() { stop(); }

QByteArray SpeakerTest::chime(const QAudioFormat &format) {
    const int rate = format.sampleRate() > 0 ? format.sampleRate() : 48000;
    const int channels = std::max(1, format.channelCount());
    const int bytes = format.bytesPerSample();
    if (bytes <= 0)
        return {};
    const int frames = rate * kSideMs / 1000;
    QByteArray data(qsizetype(frames) * 2 * channels * bytes, 0);
    char *out = data.data();
    // Two rising notes with a soft attack and a bell-like decay, on one side.
    for (int sideIndex = 0; sideIndex < 2; ++sideIndex) {
        for (int i = 0; i < frames; ++i) {
            const double t = double(i) / rate;
            const double note = t < 0.45 ? 0 : 0.45;
            const double local = t - note;
            const double frequency = note == 0 ? 659.25 : 880.0;
            const double envelope = local > 0.55 ? 0
                : std::min(1.0, local / 0.01) * std::exp(-local * 6);
            const double value = kAmplitude * envelope * std::sin(2 * M_PI * frequency * local);
            for (int channel = 0; channel < channels; ++channel)
                writeSample(out, format.sampleFormat(), channels == 1 || channel == sideIndex ? value : 0);
        }
    }
    return data;
}

void SpeakerTest::start() {
    if (running())
        return;
    m_asking = false;
    m_result.clear();
    m_error.clear();

    const QAudioDevice device = QMediaDevices::defaultAudioOutput();
    if (device.isNull()) {
        m_error = tr("There is no output device to play to.");
        emit resultChanged();
        emit changed();
        return;
    }
    m_format = device.preferredFormat();
    m_stereo = m_format.channelCount() >= 2;
    m_buffer.close();
    m_buffer.setData(chime(m_format));
    m_buffer.open(QIODevice::ReadOnly);

    m_sink = new QAudioSink(device, m_format, this);
    connect(m_sink, &QAudioSink::stateChanged, this, [this](QAudio::State state) {
        if (!m_sink)
            return;
        if (m_sink->error() == QAudio::OpenError || m_sink->error() == QAudio::FatalError) {
            m_error = tr("The output could not be opened. Its driver may be stuck.");
            stop();
            emit resultChanged();
        } else if (state == QAudio::IdleState && m_buffer.atEnd()) {
            stop();
            m_asking = true;
            emit changed();
        }
    });
    m_sink->start(&m_buffer);
    if (m_sink->error() != QAudio::NoError) {
        m_error = tr("The output could not be opened. Its driver may be stuck.");
        stop();
        emit resultChanged();
        return;
    }
    m_side = "left";
    m_elapsed.start();
    m_tick.start();
    emit changed();
    emit resultChanged();
}

void SpeakerTest::tick() {
    if (!m_sink)
        return;
    const qint64 played = m_sink->processedUSecs() / 1000;
    const QString side = played < kSideMs ? "left" : "right";
    if (side != m_side) {
        m_side = side;
        emit changed();
    }
    // The audio server never took the sound: nothing drives the output.
    if (m_elapsed.elapsed() > kStallMs + 2 * kSideMs && played < kSideMs / 2)
        finish("stalled");
    else if (m_elapsed.elapsed() > kStallMs + 2 * kSideMs + 1500) {
        // Played most of it but never reported the end; ask anyway.
        stop();
        m_asking = true;
        emit changed();
    }
}

void SpeakerTest::finish(const QString &result) {
    stop();
    m_asking = false;
    m_result = result;
    emit changed();
    emit resultChanged();
}

void SpeakerTest::answer(bool heard) {
    if (!m_asking)
        return;
    finish(heard ? "heard" : "notHeard");
}

void SpeakerTest::stop() {
    if (!m_sink)
        return;
    m_tick.stop();
    m_sink->disconnect(this);
    m_sink->stop();
    m_sink->deleteLater();
    m_sink = nullptr;
    m_side.clear();
    emit changed();
}
