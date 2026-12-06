#pragma once

#include <QAudioFormat>
#include <QElapsedTimer>
#include <QMediaDevices>
#include <QObject>
#include <QPointer>
#include <QTimer>

class QAudioSource;
class QIODevice;

// Records from the default input and reports how loud it is, so the user can
// see whether sound actually arrives. A microphone that is muted below
// PipeWire, or by a privacy switch, delivers exact digital silence.
class Meter : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(double level READ level NOTIFY levelChanged)
    Q_PROPERTY(bool heard READ heard NOTIFY resultChanged)
    Q_PROPERTY(bool silent READ silent NOTIFY resultChanged)
    Q_PROPERTY(QString error READ error NOTIFY resultChanged)

public:
    explicit Meter(QObject *parent = nullptr);
    ~Meter() override;

    bool running() const { return m_source != nullptr; }
    double level() const { return m_level; }
    bool heard() const { return m_heard; }
    bool silent() const { return m_silent; }
    QString error() const { return m_error; }

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void toggle() { running() ? stop() : start(); }

    // Peak of one buffer as 0..1, on a -60 dB to 0 dB scale.
    static double peakLevel(const QByteArray &data, const QAudioFormat &format, double *linearPeak = nullptr);

signals:
    void runningChanged();
    void levelChanged();
    void resultChanged();

private:
    void read();
    void tick();
    bool open();
    void close();

    QMediaDevices m_devices;
    QAudioSource *m_source = nullptr;
    QPointer<QIODevice> m_io;
    QAudioFormat m_format;
    QElapsedTimer m_elapsed;
    QTimer m_decay;
    double m_level = 0;
    double m_loudest = 0;
    qint64 m_bytes = 0;
    bool m_retried = false;
    bool m_heard = false;
    bool m_silent = false;
    QString m_error;
};
