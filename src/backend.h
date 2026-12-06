#pragma once

#include <QFutureWatcher>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QVariantList>

#include "probe.h"

class Meter;
class SpeakerTest;

// Keeps the diagnosis current: it re-checks whenever PipeWire reports a change
// and every few seconds for what PipeWire doesn't report (other programs
// opening the hardware, browser settings), and runs the fixes.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList findings READ findings NOTIFY changed)
    Q_PROPERTY(QVariantList sources READ sources NOTIFY changed)
    Q_PROPERTY(QVariantList recorders READ recorders NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString headline READ headline NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)
    Q_PROPERTY(QVariantList outputFindings READ outputFindings NOTIFY changed)
    Q_PROPERTY(QVariantList sinks READ sinks NOTIFY changed)
    Q_PROPERTY(QVariantList players READ players NOTIFY changed)
    Q_PROPERTY(QString outputStatus READ outputStatus NOTIFY changed)
    Q_PROPERTY(QString outputHeadline READ outputHeadline NOTIFY changed)

public:
    explicit Backend(Meter *meter = nullptr, SpeakerTest *speakerTest = nullptr, QObject *parent = nullptr);
    ~Backend() override;

    QVariantList findings() const;
    QVariantList sources() const { return m_diagnosis.sources; }
    QVariantList recorders() const { return m_diagnosis.recorders; }
    QString status() const;
    QString headline() const;
    bool ready() const { return m_ready; }
    QString message() const { return m_message; }
    QVariantList outputFindings() const;
    QVariantList sinks() const { return m_diagnosis.sinks; }
    QVariantList players() const { return m_diagnosis.players; }
    QString outputStatus() const;
    QString outputHeadline() const;
    const Diagnosis &diagnosis() const { return m_diagnosis; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void fix(const QString &id);
    // Fixes everything safe on one side: "input" (the default) or "output".
    Q_INVOKABLE void fixAll(const QString &side = "input");
    Q_INVOKABLE void setDefaultSource(const QString &name);
    Q_INVOKABLE void setDefaultSink(const QString &name);

    // Re-runs the diagnosis on the last snapshot, after a language change.
    void rediagnose();

    // The live-test line of the checklist, from the meter's verdict.
    static QList<Finding> meterFindings(bool running, bool heard, bool silent, const QString &error);
    // The speaker-test line of the output checklist.
    static QList<Finding> speakerFindings(bool running, bool asking, const QString &result, const QString &error);

    // Safe to run without asking: only PipeWire settings, nothing that
    // restarts a service, stops a program, or asks for a password.
    static bool isSafeFix(const Finding &finding);

signals:
    void changed();
    void messageChanged();

private:
    void collected();
    void runFix(const QStringList &command);
    QList<Finding> allFindings() const;
    QList<Finding> allOutputFindings() const;

    QPointer<Meter> m_meter;
    QPointer<SpeakerTest> m_speakerTest;
    Snapshot m_snapshot;
    Diagnosis m_diagnosis;
    bool m_ready = false;
    bool m_pending = false;
    QString m_message;
    QFutureWatcher<Snapshot> m_watcher;
    QProcess m_subscribe;
    QTimer m_debounce;
    QTimer m_poll;
    QList<QProcess *> m_fixes;
};
