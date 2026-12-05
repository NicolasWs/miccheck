#include "meter.h"

#include <QAudioDevice>
#include <QAudioSource>
#include <QIODevice>

#include <algorithm>
#include <cmath>

namespace {
// Even a quiet room peaks above -50 dB on a working microphone; below that
// the input is dead, though a DSP chain may add a little noise of its own.
constexpr double kSilence = 0.003;
// A voice clearly reaches -40 dB.
constexpr double kVoice = 0.01;
constexpr int kVerdictAfterMs = 4000;
}

Meter::Meter(QObject *parent) : QObject(parent) {
    // The bar falls back smoothly between buffers instead of flickering.
    m_decay.setInterval(50);
    connect(&m_decay, &QTimer::timeout, this, [this] {
        if (m_level > 0) {
            m_level = std::max(0.0, m_level - 0.03);
            emit levelChanged();
        }
    });
    // Plugging in a headset changes the default input; follow it.
    connect(&m_devices, &QMediaDevices::audioInputsChanged, this, [this] {
        if (running()) {
            stop();
            start();
        }
    });
}

Meter::~Meter() { stop(); }

double Meter::peakLevel(const QByteArray &data, const QAudioFormat &format, double *linearPeak) {
    double peak = 0;
    switch (format.sampleFormat()) {
    case QAudioFormat::Float: {
        const auto *samples = reinterpret_cast<const float *>(data.constData());
        for (qsizetype i = 0; i < data.size() / qsizetype(sizeof(float)); ++i)
            peak = std::max(peak, double(std::fabs(samples[i])));
        break;
    }
    case QAudioFormat::Int16: {
        const auto *samples = reinterpret_cast<const qint16 *>(data.constData());
        for (qsizetype i = 0; i < data.size() / 2; ++i)
            peak = std::max(peak, std::abs(int(samples[i])) / 32768.0);
        break;
    }
    case QAudioFormat::Int32: {
        const auto *samples = reinterpret_cast<const qint32 *>(data.constData());
        for (qsizetype i = 0; i < data.size() / 4; ++i)
            peak = std::max(peak, std::fabs(double(samples[i])) / 2147483648.0);
        break;
    }
    case QAudioFormat::UInt8: {
        const auto *samples = reinterpret_cast<const quint8 *>(data.constData());
        for (qsizetype i = 0; i < data.size(); ++i)
            peak = std::max(peak, std::abs(int(samples[i]) - 128) / 128.0);
        break;
    }
    default:
        break;
    }
    peak = std::min(peak, 1.0);
    if (linearPeak)
        *linearPeak = peak;
    if (peak <= 0.001)
        return 0;
    return std::clamp((20 * std::log10(peak) + 60) / 60, 0.0, 1.0);
}

void Meter::start() {
    if (running())
        return;
    m_heard = m_silent = false;
    m_loudest = 0;
    m_error.clear();

    const QAudioDevice device = QMediaDevices::defaultAudioInput();
    if (device.isNull()) {
        m_error = tr("There is no input device to listen to.");
        emit resultChanged();
        return;
    }
    m_format = device.preferredFormat();
    m_source = new QAudioSource(device, m_format, this);
    connect(m_source, &QAudioSource::stateChanged, this, [this](QAudio::State) {
        if (!m_source || m_source->error() == QAudio::NoError)
            return;
        m_error = m_source->error() == QAudio::OpenError
            ? tr("The microphone could not be opened. Another program may hold it.")
            : tr("The microphone stopped delivering sound.");
        stop();
        emit resultChanged();
    });
    m_io = m_source->start();
    if (!m_io) {
        m_error = tr("The microphone could not be opened. Another program may hold it.");
        stop();
        emit resultChanged();
        return;
    }
    connect(m_io, &QIODevice::readyRead, this, &Meter::read);
    m_elapsed.start();
    m_decay.start();
    emit runningChanged();
    emit resultChanged();
}

void Meter::stop() {
    if (!m_source)
        return;
    m_decay.stop();
    m_source->disconnect(this);
    m_source->stop();
    m_source->deleteLater();
    m_source = nullptr;
    m_level = 0;
    emit levelChanged();
    emit runningChanged();
}

void Meter::read() {
    if (!m_io)
        return;
    double linear = 0;
    const double level = peakLevel(m_io->readAll(), m_format, &linear);
    m_loudest = std::max(m_loudest, linear);
    if (level > m_level) {
        m_level = level;
        emit levelChanged();
    }
    const bool heard = m_loudest >= kVoice;
    const bool silent = !heard && m_elapsed.elapsed() > kVerdictAfterMs && m_loudest < kSilence;
    if (heard != m_heard || silent != m_silent) {
        m_heard = heard;
        m_silent = silent;
        emit resultChanged();
    }
}
