#include "backend.h"

#include "meter.h"
#include "speakertest.h"

#include <QCoreApplication>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

namespace {

QVariantList sorted(QList<Finding> findings) {
    // Problems first, so the window opens on what needs doing.
    std::stable_sort(findings.begin(), findings.end(),
                     [](const Finding &a, const Finding &b) { return a.severity > b.severity; });
    QVariantList list;
    for (const auto &finding : findings)
        list << finding.toVariant();
    return list;
}

QString statusOf(const QList<Finding> &findings) {
    Finding::Severity worst = Finding::Ok;
    for (const auto &finding : findings)
        worst = std::max(worst, finding.severity);
    return worst == Finding::Error ? "error" : worst == Finding::Warning ? "warning" : "ok";
}

QString worstTitle(const QList<Finding> &findings) {
    for (const auto severity : {Finding::Error, Finding::Warning})
        for (const auto &finding : findings)
            if (finding.severity == severity)
                return finding.title;
    return {};
}

} // namespace

Backend::Backend(Meter *meter, SpeakerTest *speakerTest, QObject *parent)
    : QObject(parent), m_meter(meter), m_speakerTest(speakerTest) {
    connect(&m_watcher, &QFutureWatcher<Snapshot>::finished, this, &Backend::collected);

    // Bursts of PipeWire events (a device appearing brings a dozen) collapse
    // into one check.
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(150);
    connect(&m_debounce, &QTimer::timeout, this, &Backend::refresh);

    // `pactl subscribe` prints a line for every change to sources, streams,
    // cards, and the default device.
    connect(&m_subscribe, &QProcess::readyReadStandardOutput, this, [this] {
        m_subscribe.readAllStandardOutput();
        m_debounce.start();
    });
    if (!QStandardPaths::findExecutable("pactl").isEmpty())
        m_subscribe.start("pactl", {"subscribe"});

    // Programs grabbing the hardware and browser settings raise no event.
    m_poll.setInterval(3000);
    connect(&m_poll, &QTimer::timeout, this, &Backend::refresh);
    m_poll.start();

    if (m_meter)
        connect(m_meter, &Meter::resultChanged, this, &Backend::changed);
    if (m_speakerTest)
        connect(m_speakerTest, &SpeakerTest::changed, this, &Backend::changed);
    refresh();
}

Backend::~Backend() {
    if (m_subscribe.state() != QProcess::NotRunning) {
        m_subscribe.kill();
        m_subscribe.waitForFinished(500);
    }
    m_watcher.waitForFinished();
}

void Backend::refresh() {
    if (m_watcher.isRunning()) {
        m_pending = true;
        return;
    }
    m_watcher.setFuture(QtConcurrent::run([] { return Probe::collect(); }));
}

void Backend::collected() {
    m_snapshot = m_watcher.result();
    m_ready = true;
    rediagnose();
    if (m_pending) {
        m_pending = false;
        refresh();
    }
}

void Backend::rediagnose() {
    if (!m_ready)
        return;
    m_diagnosis = Probe::diagnose(m_snapshot, QCoreApplication::applicationPid());
    emit changed();
}

QList<Finding> Backend::meterFindings(bool running, bool heard, bool silent, const QString &error) {
    if (!error.isEmpty())
        return {Finding{"signal", Finding::Error, tr("The microphone can't be recorded"), error,
                        tr("Restart audio"),
                        {"systemctl", "--user", "restart", "pipewire", "pipewire-pulse", "wireplumber"}, false,
                        {tr("A Bluetooth headset: switch it off and on again, or pick another microphone above."),
                         tr("Click Restart audio, then test again (Space).")}}};
    if (silent)
        return {Finding{"signal", Finding::Error, tr("The microphone hears almost nothing"),
                        tr("Everything above looks fine, but no sound arrives."),
                        tr("Restart audio"),
                        {"systemctl", "--user", "restart", "pipewire", "pipewire-pulse", "wireplumber"}, false,
                        {tr("Check for a mute key or switch on the laptop, the headset, or its cable."),
                         tr("Pick another microphone above, if you have one, and test again."),
                         tr("Click Restart audio, then test again."),
                         tr("Still silent: save your work and restart the computer, which resets a stuck sound driver.")}}};
    if (heard)
        return {Finding{"signal", Finding::Ok, tr("Sound is coming through"),
                        tr("The test picked up your voice.")}};
    if (running)
        return {Finding{"signal", Finding::Info, tr("Listening…"), tr("Say something.")}};
    return {};
}

QList<Finding> Backend::speakerFindings(bool running, bool asking, const QString &result, const QString &error) {
    const QStringList notHeardSteps{
        tr("Check the volume keys, and that headphones aren't plugged in when you expect the speakers."),
        tr("Pick another output above, if you have one, and play the sound again."),
        tr("Click Restart audio, then play the sound again."),
        tr("Still nothing: save your work and restart the computer, which resets a stuck sound driver."),
    };
    if (!error.isEmpty())
        return {Finding{"out-test", Finding::Error, tr("The output can't play sound"), error, tr("Restart audio"),
                        Probe::restartAudio, false, notHeardSteps.mid(1)}};
    if (result == "stalled")
        return {Finding{"out-test", Finding::Error, tr("The sound never left the computer"),
                        tr("The audio server didn't take the test sound, so nothing is driving the output."),
                        tr("Restart audio"), Probe::restartAudio, false, notHeardSteps.mid(1)}};
    if (result == "notHeard")
        return {Finding{"out-test", Finding::Error, tr("You didn't hear the test sound"),
                        tr("Everything above looks fine, but no sound reached you."), tr("Restart audio"),
                        Probe::restartAudio, false, notHeardSteps}};
    if (result == "heard")
        return {Finding{"out-test", Finding::Ok, tr("Sound is coming out"), tr("You heard the test sound.")}};
    if (asking)
        return {Finding{"out-test", Finding::Info, tr("Did you hear the sound?"),
                        tr("Answer below, so the check knows.")}};
    if (running)
        return {Finding{"out-test", Finding::Info, tr("Playing…"), tr("Listen for a chime.")}};
    return {};
}

bool Backend::isSafeFix(const Finding &finding) {
    static const QStringList unsafe{"systemctl", "pkexec", "kill"};
    return finding.severity >= Finding::Warning && !finding.confirm && !finding.fix.isEmpty() &&
           !unsafe.contains(finding.fix.first());
}

QList<Finding> Backend::allFindings() const {
    QList<Finding> findings = m_diagnosis.findings;
    if (m_meter)
        findings += meterFindings(m_meter->running(), m_meter->heard(), m_meter->silent(), m_meter->error());
    return findings;
}

QList<Finding> Backend::allOutputFindings() const {
    QList<Finding> findings = m_diagnosis.outputFindings;
    if (m_speakerTest)
        findings += speakerFindings(m_speakerTest->running(), m_speakerTest->asking(), m_speakerTest->result(),
                                    m_speakerTest->error());
    return findings;
}

QVariantList Backend::findings() const { return sorted(allFindings()); }
QVariantList Backend::outputFindings() const { return sorted(allOutputFindings()); }

QString Backend::status() const { return m_ready ? statusOf(allFindings()) : "checking"; }
QString Backend::outputStatus() const { return m_ready ? statusOf(allOutputFindings()) : "checking"; }

QString Backend::headline() const {
    if (!m_ready)
        return tr("Checking your microphone…");
    const QString title = worstTitle(allFindings());
    return title.isEmpty() ? tr("Your microphone is ready") : title;
}

QString Backend::outputHeadline() const {
    if (!m_ready)
        return tr("Checking your speakers…");
    const QString title = worstTitle(allOutputFindings());
    return title.isEmpty() ? tr("Your sound output is ready") : title;
}

void Backend::fix(const QString &id) {
    for (const auto &finding : allFindings() + allOutputFindings())
        if (finding.id == id && !finding.fix.isEmpty()) {
            runFix(finding.fix);
            return;
        }
}

// Fixes that only change PipeWire settings. Stopping another program or
// restarting the audio server always waits for the user to ask.
void Backend::fixAll(const QString &side) {
    for (const auto &finding : side == "output" ? allOutputFindings() : allFindings())
        if (isSafeFix(finding))
            runFix(finding.fix);
}

void Backend::setDefaultSource(const QString &name) { runFix({"pactl", "set-default-source", name}); }
void Backend::setDefaultSink(const QString &name) { runFix({"pactl", "set-default-sink", name}); }

void Backend::runFix(const QStringList &command) {
    auto *process = new QProcess(this);
    m_fixes << process;
    connect(process, &QProcess::finished, this, [this, process, command](int code, QProcess::ExitStatus status) {
        m_fixes.removeAll(process);
        const QString error = QString::fromUtf8(process->readAllStandardError()).trimmed();
        process->deleteLater();
        const QString message = code == 0 && status == QProcess::NormalExit
            ? QString()
            : tr("“%1” failed: %2").arg(command.join(' '), error.isEmpty() ? tr("exit code %1").arg(code) : error);
        if (message != m_message) {
            m_message = message;
            emit messageChanged();
        }
        // The audio server needs a moment to come back after a restart.
        QTimer::singleShot(command.first() == "systemctl" || command.first() == "pkexec" ? 1500 : 100, this,
                           &Backend::refresh);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, command](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_fixes.removeAll(process);
        process->deleteLater();
        m_message = tr("“%1” could not be started.").arg(command.first());
        emit messageChanged();
    });
    process->start(command.first(), command.mid(1));
}
