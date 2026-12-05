#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "meter.h"
#include "probe.h"
#include "theme.h"
#include "translator.h"

namespace {

QByteArray json(const QJsonValue &value) {
    return value.isArray() ? QJsonDocument(value.toArray()).toJson() : QJsonDocument(value.toObject()).toJson();
}

QJsonObject source(int index, const QString &name, bool mute = false, int volume = 80,
                   const QString &monitorOf = {}, const QString &api = "alsa") {
    return {
        {"index", index},
        {"name", name},
        {"description", name + " desc"},
        {"mute", mute},
        {"monitor_source", monitorOf},
        {"volume", QJsonObject{{"mono", QJsonObject{{"value_percent", QString("%1%").arg(volume)}}}}},
        {"properties", QJsonObject{{"device.api", api}}},
        {"ports", QJsonArray{}},
        {"active_port", QJsonValue()},
    };
}

Snapshot snapshotWith(const QJsonArray &sources, const QString &defaultSource) {
    Snapshot snapshot;
    snapshot.serverReachable = true;
    snapshot.sources = json(sources);
    snapshot.defaultSource = defaultSource;
    snapshot.sourceOutputs = "[]";
    snapshot.cards = "[]";
    return snapshot;
}

const Finding *find(const Diagnosis &diagnosis, const QString &id) {
    for (const auto &finding : diagnosis.findings)
        if (finding.id == id)
            return &finding;
    return nullptr;
}

} // namespace

class MiccheckTests : public QObject {
    Q_OBJECT

private slots:
    void healthyMicrophoneIsOk()
    {
        const auto diagnosis = Probe::diagnose(snapshotWith({source(1, "mic")}, "mic"), 0);
        QCOMPARE(diagnosis.worst(), Finding::Ok);
        QCOMPARE(diagnosis.defaultSource, QString("mic"));
        QCOMPARE(diagnosis.sources.size(), 1);
    }

    void unreachableServerOffersRestart()
    {
        Snapshot snapshot;
        snapshot.serverError = "Connection refused";
        const auto diagnosis = Probe::diagnose(snapshot, 0);
        QCOMPARE(diagnosis.findings.size(), 1);
        QCOMPARE(diagnosis.findings.first().severity, Finding::Error);
        QCOMPARE(diagnosis.findings.first().fix.first(), QString("systemctl"));
    }

    void mutedMicrophoneIsAnError()
    {
        const auto diagnosis = Probe::diagnose(snapshotWith({source(1, "mic", true)}, "mic"), 0);
        const auto *mute = find(diagnosis, "mute");
        QVERIFY(mute);
        QCOMPARE(mute->severity, Finding::Error);
        QCOMPARE(mute->fix, QStringList({"pactl", "set-source-mute", "mic", "0"}));
    }

    void quietMicrophoneIsFlagged()
    {
        QCOMPARE(find(Probe::diagnose(snapshotWith({source(1, "mic", false, 0)}, "mic"), 0), "volume")->severity,
                 Finding::Error);
        QCOMPARE(find(Probe::diagnose(snapshotWith({source(1, "mic", false, 15)}, "mic"), 0), "volume")->severity,
                 Finding::Warning);
    }

    void monitorAsDefaultSwitchesToAMicrophone()
    {
        const auto diagnosis = Probe::diagnose(
            snapshotWith({source(1, "speakers.monitor", false, 100, "speakers"), source(2, "mic")}, "speakers.monitor"), 0);
        const auto *microphone = find(diagnosis, "microphone");
        QCOMPARE(microphone->severity, Finding::Error);
        QCOMPARE(microphone->fix, QStringList({"pactl", "set-default-source", "mic"}));
    }

    void noMicrophoneAtAll()
    {
        const auto diagnosis = Probe::diagnose(snapshotWith({source(1, "speakers.monitor", false, 100, "speakers")}, ""), 0);
        QCOMPARE(find(diagnosis, "microphone")->severity, Finding::Error);
        QVERIFY(diagnosis.sources.isEmpty());
    }

    void mutedSourceFeedingAVirtualMicrophone()
    {
        const auto diagnosis = Probe::diagnose(
            snapshotWith({source(1, "hw", true), source(2, "virtual", false, 80, {}, {})}, "virtual"), 0);
        QVERIFY(find(diagnosis, "upstream:hw"));
        // A hardware default doesn't care about other muted microphones.
        QVERIFY(!find(Probe::diagnose(snapshotWith({source(1, "hw"), source(2, "usb", true)}, "hw"), 0), "upstream:usb"));
    }

    void bluetoothMusicModeOffersHeadsetMode()
    {
        auto snapshot = snapshotWith({source(1, "mic")}, "mic");
        snapshot.cards = json(QJsonArray{QJsonObject{
            {"name", "bluez_card.AA"},
            {"active_profile", "a2dp-sink"},
            {"properties", QJsonObject{{"device.api", "bluez5"}, {"device.description", "Buds"}}},
            {"profiles", QJsonObject{
                {"a2dp-sink", QJsonObject{{"sources", 0}, {"sinks", 1}, {"priority", 40}, {"available", true}}},
                {"headset-head-unit", QJsonObject{{"sources", 1}, {"sinks", 1}, {"priority", 30}, {"available", true}}},
                {"headset-head-unit-cvsd", QJsonObject{{"sources", 1}, {"sinks", 1}, {"priority", 20}, {"available", true}}},
            }},
        }});
        const auto *profile = find(Probe::diagnose(snapshot, 0), "profile:bluez_card.AA");
        QVERIFY(profile);
        QCOMPARE(profile->fix, QStringList({"pactl", "set-card-profile", "bluez_card.AA", "headset-head-unit"}));
    }

    void otherProgramHoldingTheHardwareIsAnError()
    {
        auto snapshot = snapshotWith({source(1, "mic")}, "mic");
        snapshot.alsaCaptures = {AlsaCapture{"PCH", "pcm0c", 42, "zoom"}, AlsaCapture{"PCH", "pcm1c", 7, "pipewire"}};
        const auto diagnosis = Probe::diagnose(snapshot, 0);
        const auto *busy = find(diagnosis, "busy:42");
        QVERIFY(busy);
        QVERIFY(busy->confirm);
        QVERIFY(!find(diagnosis, "busy:7"));
        QVERIFY(!find(diagnosis, "access"));
    }

    void readsCaptureOwnersFromProc()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("asound/card0/pcm0c/sub0");
        QDir(dir.path()).mkpath("asound/card0/pcm1c/sub0");
        QDir(dir.path()).mkpath("42");
        write(dir.path() + "/asound/card0/id", "PCH\n");
        write(dir.path() + "/asound/card0/pcm0c/sub0/status", "state: RUNNING\nowner_pid   : 42\n");
        write(dir.path() + "/asound/card0/pcm1c/sub0/status", "closed\n");
        write(dir.path() + "/42/comm", "obs\n");
        const auto captures = Probe::readAlsaCaptures(dir.path());
        QCOMPARE(captures.size(), 1);
        QCOMPARE(captures.first().cardId, QString("PCH"));
        QCOMPARE(captures.first().command, QString("obs"));
    }

    void pipewireErrorsAreKept()
    {
        const QByteArray dump = json(QJsonArray{
            QJsonObject{{"type", "PipeWire:Interface:Node"},
                        {"info", QJsonObject{{"state", "error"}, {"error", "Device or resource busy"},
                                             {"props", QJsonObject{{"media.class", "Audio/Source"}, {"node.name", "usb"}}}}}},
            QJsonObject{{"type", "PipeWire:Interface:Node"},
                        {"info", QJsonObject{{"state", "error"},
                                             {"props", QJsonObject{{"media.class", "Audio/Sink"}, {"node.name", "hdmi"}}}}}},
        });
        auto snapshot = snapshotWith({source(1, "mic")}, "mic");
        snapshot.pipewire = Probe::reducePipewireDump(dump);
        const auto diagnosis = Probe::diagnose(snapshot, 0);
        QVERIFY(find(diagnosis, "node:usb"));
        QVERIFY(!find(diagnosis, "node:hdmi"));
    }

    void vanishedMicrophoneIsFound()
    {
        // The card's profile has a microphone, the DSP records from it, but
        // PipeWire has no node for it: the Asahi case where the driver is stuck.
        const QByteArray dump = json(QJsonArray{
            QJsonObject{{"type", "PipeWire:Interface:Device"}, {"id", 51},
                        {"info", QJsonObject{{"props", QJsonObject{{"device.name", "alsa_card.aop"}}}}}},
            QJsonObject{{"type", "PipeWire:Interface:Node"}, {"id", 45},
                        {"info", QJsonObject{{"state", "idle"},
                                             {"props", QJsonObject{{"media.class", "Stream/Input/Audio"},
                                                                   {"node.name", "dsp"},
                                                                   {"target.object", "RawMics"}}}}}},
        });
        auto snapshot = snapshotWith({source(1, "mic", false, 80, {}, {})}, "mic");
        snapshot.pipewire = Probe::reducePipewireDump(dump);
        snapshot.cards = json(QJsonArray{QJsonObject{
            {"name", "alsa_card.aop"}, {"active_profile", "HiFi"},
            {"properties", QJsonObject{{"device.description", "Built-in Audio"}}},
            {"profiles", QJsonObject{{"HiFi", QJsonObject{{"sources", 1}, {"available", true}}}}},
        }});
        auto diagnosis = Probe::diagnose(snapshot, 0);
        const auto *vanished = find(diagnosis, "vanished:alsa_card.aop");
        QVERIFY(vanished);
        QCOMPARE(vanished->steps.size(), 3);
        QVERIFY(!find(diagnosis, "orphan:dsp"));  // same cause, told once
        QVERIFY(!find(diagnosis, "access"));

        // Without the card, the orphaned stream still gives it away.
        snapshot.cards = "[]";
        diagnosis = Probe::diagnose(snapshot, 0);
        QVERIFY(find(diagnosis, "orphan:dsp"));
    }

    void mutedStreamsAndRecorders()
    {
        auto snapshot = snapshotWith({source(1, "mic")}, "mic");
        snapshot.sourceOutputs = json(QJsonArray{
            QJsonObject{{"index", 9}, {"source", 1}, {"mute", true}, {"corked", false},
                        {"properties", QJsonObject{{"application.name", "Chromium"}, {"application.process.id", "100"}}}},
            QJsonObject{{"index", 10}, {"source", 1}, {"mute", false}, {"corked", false},
                        {"properties", QJsonObject{{"application.name", "miccheck"}, {"application.process.id", "200"}}}},
        });
        const auto diagnosis = Probe::diagnose(snapshot, 200);
        QCOMPARE(find(diagnosis, "stream:9")->severity, Finding::Error);
        QCOMPARE(diagnosis.recorders.size(), 1);
        QCOMPARE(diagnosis.recorders.first().toMap().value("source").toString(), QString("mic desc"));
    }

    void browserBlocksAreFound()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("chromium/Default");
        QDir(dir.path()).mkpath("chromium/Guest Profile");
        write(dir.path() + "/chromium/Default/Preferences", "{\"profile\": {\"content_settings\": {\"exceptions\": { \"media_stream_mic\": { \"https://meet.google.com:443,*\": {\"setting\": 2}, \"https://teams.microsoft.com:443,*\": {\"setting\": 1}}}}}}");
        write(dir.path() + "/chromium/Guest Profile/Preferences", R"({"profile": {"default_content_setting_values": {"media_stream_mic": 2}}})");

        auto snapshot = snapshotWith({source(1, "mic")}, "mic");
        snapshot.browsers = Probe::readBrowsers(dir.path());
        QCOMPARE(snapshot.browsers.size(), 1);
        const auto diagnosis = Probe::diagnose(snapshot, 0);
        QStringList titles;
        for (const auto &finding : diagnosis.findings)
            if (finding.id.startsWith("site:"))
                titles << finding.title;
        QCOMPARE(titles, QStringList({"Chromium blocks the microphone on meet.google.com"}));
        QVERIFY(!find(diagnosis, "browsers"));
    }

    void captureSwitchOff()
    {
        const QString contents =
            "Simple mixer control 'Capture',0\n"
            "  Capabilities: cvolume cswitch\n"
            "  Front Left: Capture 39 [62%] [12.00dB] [off]\n"
            "Simple mixer control 'Headset Mic',0\n"
            "  Capabilities: cswitch\n"
            "  Mono: Capture [off]\n";
        QCOMPARE(Probe::offCaptureSwitches(contents), QStringList({"Capture"}));
        QVERIFY(Probe::offCaptureSwitches(QString(contents).replace("[off]", "[on]")).isEmpty());
    }

    void meterMeasuresPeaks()
    {
        QAudioFormat format;
        format.setSampleFormat(QAudioFormat::Int16);
        QByteArray silence(256, 0);
        QCOMPARE(Meter::peakLevel(silence, format), 0.0);
        QByteArray loud(4, 0);
        reinterpret_cast<qint16 *>(loud.data())[1] = -32767;
        QVERIFY(Meter::peakLevel(loud, format) > 0.99);

        format.setSampleFormat(QAudioFormat::Float);
        QByteArray quiet(sizeof(float), 0);
        *reinterpret_cast<float *>(quiet.data()) = 0.01f;  // -40 dB
        QVERIFY(qAbs(Meter::peakLevel(quiet, format) - 1.0 / 3) < 0.01);
    }

    void meterVerdicts()
    {
        QVERIFY(Backend::meterFindings(false, false, false, {}).isEmpty());
        QCOMPARE(Backend::meterFindings(true, false, true, {}).first().severity, Finding::Error);
        QCOMPARE(Backend::meterFindings(true, true, false, {}).first().severity, Finding::Ok);
        QCOMPARE(Backend::meterFindings(false, false, false, "busy").first().severity, Finding::Error);
    }

    void themeFallsBack()
    {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QString("black"));
    }

    void themeReadsAccent()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("theme");
        QFile colors(dir.path() + "/theme/colors.toml");
        QVERIFY(colors.open(QIODevice::WriteOnly));
        colors.write("accent = \"#112233\"\n");
        colors.close();

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#112233"));
        QCOMPARE(theme.accentForeground(), QString("white"));
    }

    void themeFollowsHyprlandRounding()
    {
        QTemporaryDir dir;
        const QString response = dir.filePath("response.json"), command = dir.filePath("hyprctl");
        auto write = [](const QString &path, const QByteArray &data) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        QVERIFY(write(command, "#!/bin/sh\ncat '" + response.toUtf8() + "'\n"));
        QVERIFY(QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(write(response, "{\"int\":0}"));

        Theme theme(dir.path(), nullptr, command);
        QCOMPARE(theme.radius(), 0);
        QVERIFY(write(response, "{\"int\":6}"));
        QTRY_COMPARE(theme.radius(), 6);
    }

    void translatorFallsBackToEnglish()
    {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile()
    {
        QTemporaryDir dir;
        write(dir.path() + "/language", "pt-BR\n");
        write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})");
        write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})");

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorPicksPluralForms()
    {
        QTemporaryDir dir;
        write(dir.path() + "/language", "ru\n");
        write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"}})");
        write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})");

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        QCOMPARE(Translator::pluralCategory("ar", 11), QString("many"));
        QCOMPARE(Translator::pluralCategory("ja", 1), QString("other"));
    }

private:
    static void write(const QString &path, const QByteArray &contents)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(contents);
    }
};

QTEST_MAIN(MiccheckTests)
#include "miccheck_tests.moc"
