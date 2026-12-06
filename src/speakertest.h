#pragma once

#include <QAudioFormat>
#include <QBuffer>
#include <QElapsedTimer>
#include <QMediaDevices>
#include <QObject>
#include <QTimer>

class QAudioSink;

// Plays a short chime to the default output, first on the left, then on the
// right, and asks whether it was heard. Nothing on the computer can tell that
// sound really left the speakers, but it can tell when the audio server never
// takes the sound at all, which is how a stuck driver shows.
class SpeakerTest : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(QString side READ side NOTIFY changed)
    Q_PROPERTY(bool stereo READ stereo NOTIFY changed)
    Q_PROPERTY(bool asking READ asking NOTIFY changed)
    Q_PROPERTY(QString result READ result NOTIFY resultChanged)
    Q_PROPERTY(QString error READ error NOTIFY resultChanged)

public:
    explicit SpeakerTest(QObject *parent = nullptr);
    ~SpeakerTest() override;

    bool running() const { return m_sink != nullptr; }
    QString side() const { return m_side; }
    bool stereo() const { return m_stereo; }
    bool asking() const { return m_asking; }
    // "", "heard", "notHeard", or "stalled".
    QString result() const { return m_result; }
    QString error() const { return m_error; }

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void toggle() { running() ? stop() : start(); }
    Q_INVOKABLE void answer(bool heard);

    // The chime, in the given format: the left channel first, then the right.
    // A mono device plays it twice.
    static QByteArray chime(const QAudioFormat &format);
    static constexpr int kSideMs = 1100;

signals:
    void changed();
    void resultChanged();

private:
    void tick();
    void finish(const QString &result);

    QMediaDevices m_devices;
    QAudioSink *m_sink = nullptr;
    QBuffer m_buffer;
    QAudioFormat m_format;
    QElapsedTimer m_elapsed;
    QTimer m_tick;
    QString m_side;
    bool m_stereo = true;
    bool m_asking = false;
    QString m_result;
    QString m_error;
};
