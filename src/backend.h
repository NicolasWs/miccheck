#pragma once

#include <QFutureWatcher>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QVariantList>

#include "probe.h"

class Meter;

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

public:
    explicit Backend(Meter *meter = nullptr, QObject *parent = nullptr);
    ~Backend() override;

    QVariantList findings() const;
    QVariantList sources() const { return m_diagnosis.sources; }
    QVariantList recorders() const { return m_diagnosis.recorders; }
    QString status() const;
    QString headline() const;
    bool ready() const { return m_ready; }
    QString message() const { return m_message; }
    const Diagnosis &diagnosis() const { return m_diagnosis; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void fix(const QString &id);
    Q_INVOKABLE void fixAll();
    Q_INVOKABLE void setDefaultSource(const QString &name);

    // Re-runs the diagnosis on the last snapshot, after a language change.
    void rediagnose();

    // The live-test line of the checklist, from the meter's verdict.
    static QList<Finding> meterFindings(bool running, bool heard, bool silent, const QString &error);

signals:
    void changed();
    void messageChanged();

private:
    void collected();
    void runFix(const QStringList &command);
    QList<Finding> allFindings() const;

    QPointer<Meter> m_meter;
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
