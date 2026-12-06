#include "cli.h"

#include "backend.h"
#include "probe.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QTextStream>

#include <cstdio>

namespace {

const char *usage =
    "Usage: miccheck [open]            Show the window\n"
    "       miccheck check [--json]    Diagnose once; exit 1 if anything stops the microphone or the sound\n"
    "       miccheck watch             Notify when an app records while the microphone is broken\n";

int check(bool json) {
    const Diagnosis diagnosis = Probe::diagnose(Probe::collect(), 0);
    QTextStream out(stdout);
    static const char *names[] = {"ok", "info", "warning", "error"};
    auto findingsJson = [](const QList<Finding> &list) {
        QJsonArray findings;
        for (const auto &finding : list)
            findings.append(QJsonObject::fromVariantMap(finding.toVariant()));
        return findings;
    };
    if (json) {
        out << QJsonDocument(QJsonObject{
                   {"status", names[diagnosis.worst()]},
                   {"defaultSource", diagnosis.defaultSource},
                   {"findings", findingsJson(diagnosis.findings)},
                   {"recorders", QJsonArray::fromVariantList(diagnosis.recorders)},
                   {"output", QJsonObject{
                        {"status", names[diagnosis.worstOutput()]},
                        {"defaultSink", diagnosis.defaultSink},
                        {"findings", findingsJson(diagnosis.outputFindings)},
                        {"players", QJsonArray::fromVariantList(diagnosis.players)},
                    }},
               }).toJson();
    } else {
        static const char *marks[] = {"ok  ", "info", "WARN", "FAIL"};
        auto print = [&](const QList<Finding> &list) {
            for (const auto &finding : list) {
                out << marks[finding.severity] << "  " << finding.title;
                if (!finding.detail.isEmpty())
                    out << " — " << finding.detail;
                out << "\n";
            }
        };
        out << "Microphone\n";
        print(diagnosis.findings);
        for (const auto &recorder : diagnosis.recorders) {
            const auto map = recorder.toMap();
            out << "rec   " << map.value("application").toString() << " ← " << map.value("source").toString() << "\n";
        }
        out << "\nSound output\n";
        print(diagnosis.outputFindings);
        for (const auto &player : diagnosis.players) {
            const auto map = player.toMap();
            out << "play  " << map.value("application").toString() << " → " << map.value("sink").toString() << "\n";
        }
    }
    return std::max(diagnosis.worst(), diagnosis.worstOutput()) == Finding::Error ? 1 : 0;
}

// Calls start recording before anyone speaks, so the moment an application
// opens the microphone is the moment to warn about a broken one.
int watch() {
    auto *backend = new Backend(nullptr, nullptr, qApp);
    auto *notified = new QSet<QString>;
    QObject::connect(backend, &Backend::changed, backend, [backend, notified] {
        const Diagnosis &diagnosis = backend->diagnosis();
        if (diagnosis.recorders.isEmpty()) {
            notified->clear();
            return;
        }
        for (const auto &finding : diagnosis.findings) {
            if (finding.severity != Finding::Error || notified->contains(finding.id))
                continue;
            notified->insert(finding.id);
            QProcess::startDetached("notify-send",
                                    {"--app-name=Mic Check", "--icon=miccheck", "--urgency=critical",
                                     finding.title, finding.detail});
        }
    });
    return QCoreApplication::exec();
}

} // namespace

bool isCommand(const QStringList &arguments) {
    const QString command = arguments.value(1);
    return command == "check" || command == "watch" || command == "help" || command == "--help" ||
           command == "-h";
}

int runCommand(const QStringList &arguments) {
    const QString command = arguments.value(1);
    if (command == "check")
        return check(arguments.contains("--json"));
    if (command == "watch")
        return watch();
    if (command == "help" || command == "--help" || command == "-h") {
        fputs(usage, stdout);
        return 0;
    }
    if (command.isEmpty() || command == "open")
        return -1;
    fputs(usage, stderr);
    return 1;
}
