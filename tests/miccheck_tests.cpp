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
#include "speakertest.h"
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
    for (const auto &finding : diagnosis.outputFindings)
        if (finding.id == id)
            return &finding;
    return nullptr;
}

QJsonObject sink(int index, const QString &name, bool mute = false, int volume = 60, const QJsonArray &ports = {},
                 const QString &activePort = {}, const QJsonObject &extra = {}) {
    QJsonObject properties{{"device.api", "alsa"}};
    for (auto it = extra.begin(); it != extra.end(); ++it)
        properties.insert(it.key(), it.value());
    return {
        {"index", index},
        {"name", name},
        {"description", name + " desc"},
        {"mute", mute},
        {"volume", QJsonObject{{"front-left", QJsonObject{{"value_percent", QString("%1%").arg(volume)}}}}},
        {"properties", properties},
        {"ports", ports},
        {"active_port", activePort.isEmpty() ? QJsonValue() : QJsonValue(activePort)},
    };
}

Snapshot outputSnapshot(const QJsonArray &sinks, const QString &defaultSink) {
    auto snapshot = snapshotWith({source(1, "mic")}, "mic");
    snapshot.sinks = json(sinks);
    snapshot.defaultSink = defaultSink;
    snapshot.sinkInputs = "[]";
    return snapshot;
}

// The Asahi speaker DSP: a sink and an output stream in one link group,
// pinned to the raw speaker device.
QByteArray speakerDspDump(bool rawSpeakersPresent) {
    QJsonArray objects{
        QJsonObject{{"type", "PipeWire:Interface:Node"},
                    {"info", QJsonObject{{"state", "suspended"},
                                         {"props", QJsonObject{{"media.class", "Audio/Sink"},
                                                               {"node.name", "audio_effect.j293-convolver"},
                                                               {"node.link-group", "filter-chain-1"}}}}}},
        QJsonObject{{"type", "PipeWire:Interface:Node"},
                    {"info", QJsonObject{{"state", "suspended"},
                                         {"props", QJsonObject{{"media.class", "Stream/Output/Audio"},
                                                               {"node.name", "effect_output.j293-convolver"},
                                                               {"node.link-group", "filter-chain-1"},
                                                               {"target.object", "alsa_output.platform-sound.RawSpeakers"}}}}}},
    };
    if (rawSpeakersPresent)
        objects.append(QJsonObject{{"type", "PipeWire:Interface:Node"},
                                   {"info", QJsonObject{{"state", "suspended"},
                                                        {"props", QJsonObject{{"media.class", "Audio/Sink"},
                                                                              {"node.name", "alsa_output.platform-sound.RawSpeakers"}}}}}});
    return json(objects);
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

    void healthyOutputIsOk()
    {
        const auto diagnosis = Probe::diagnose(outputSnapshot({sink(1, "speakers")}, "speakers"), 0);
        QCOMPARE(diagnosis.worstOutput(), Finding::Ok);
        QCOMPARE(diagnosis.defaultSink, QString("speakers"));
        QCOMPARE(diagnosis.sinks.size(), 1);
        QVERIFY(find(diagnosis, "out-access"));
    }

    void unreachableServerBreaksOutputToo()
    {
        Snapshot snapshot;
        const auto diagnosis = Probe::diagnose(snapshot, 0);
        QCOMPARE(diagnosis.worstOutput(), Finding::Error);
        QCOMPARE(find(diagnosis, "out-server")->fix.first(), QString("systemctl"));
    }

    void mutedAndQuietOutput()
    {
        const auto muted = Probe::diagnose(outputSnapshot({sink(1, "speakers", true)}, "speakers"), 0);
        QCOMPARE(find(muted, "out-mute")->fix, QStringList({"pactl", "set-sink-mute", "speakers", "0"}));
        QCOMPARE(find(Probe::diagnose(outputSnapshot({sink(1, "speakers", false, 0)}, "speakers"), 0), "out-volume")
                     ->severity, Finding::Error);
        const auto quiet = Probe::diagnose(outputSnapshot({sink(1, "speakers", false, 10)}, "speakers"), 0);
        const auto *low = find(quiet, "out-volume");
        QCOMPARE(low->severity, Finding::Warning);
        QCOMPARE(low->fix.last(), QString("50%"));
    }

    void noDefaultOutputPicksOne()
    {
        const auto diagnosis = Probe::diagnose(outputSnapshot({sink(1, "auto_null"), sink(2, "speakers")}, "auto_null"), 0);
        const auto *device = find(diagnosis, "out-device");
        QCOMPARE(device->severity, Finding::Error);
        QCOMPARE(device->fix, QStringList({"pactl", "set-default-sink", "speakers"}));
        QCOMPARE(diagnosis.sinks.size(), 1);  // the null sink isn't a choice
    }

    void unpluggedHeadphonesSwitchToSpeakers()
    {
        const QJsonArray ports{QJsonObject{{"name", "[Out] Headphones"}, {"availability", "not available"}}};
        const auto diagnosis = Probe::diagnose(
            outputSnapshot({sink(1, "headphones", false, 100, ports, "[Out] Headphones"), sink(2, "speakers")},
                           "headphones"), 0);
        const auto *port = find(diagnosis, "out-port");
        QCOMPARE(port->severity, Finding::Error);
        QCOMPARE(port->fix, QStringList({"pactl", "set-default-sink", "speakers"}));
    }

    void orphanedSpeakerDsp()
    {
        const QJsonObject group{{"node.link-group", "filter-chain-1"}};
        const QJsonArray sinks{sink(1, "audio_effect.j293-convolver", false, 60, {}, {}, group), sink(2, "bt")};

        auto snapshot = outputSnapshot(sinks, "audio_effect.j293-convolver");
        snapshot.pipewire = Probe::reducePipewireDump(speakerDspDump(false));
        auto diagnosis = Probe::diagnose(snapshot, 0);
        const auto *orphan = find(diagnosis, "out-orphan:effect_output.j293-convolver");
        QVERIFY(orphan);
        QCOMPARE(orphan->severity, Finding::Error);
        QCOMPARE(orphan->title, QString("audio_effect.j293-convolver desc plays into a device that is gone"));
        QVERIFY(!find(diagnosis, "out-access"));

        // Playing elsewhere, the dead speakers are only a warning.
        snapshot.defaultSink = "bt";
        diagnosis = Probe::diagnose(snapshot, 0);
        QCOMPARE(find(diagnosis, "out-orphan:effect_output.j293-convolver")->severity, Finding::Warning);

        // With the raw device back, all is well.
        snapshot.pipewire = Probe::reducePipewireDump(speakerDspDump(true));
        QVERIFY(!find(Probe::diagnose(snapshot, 0), "out-orphan:effect_output.j293-convolver"));
    }

    void rawSpeakersAreHiddenUnlessDefault()
    {
        const QJsonArray sinks{sink(1, "alsa_output.platform-sound.RawSpeakers"), sink(2, "dsp")};
        QCOMPARE(Probe::diagnose(outputSnapshot(sinks, "dsp"), 0).sinks.size(), 1);
        const auto diagnosis = Probe::diagnose(outputSnapshot(sinks, "alsa_output.platform-sound.RawSpeakers"), 0);
        QCOMPARE(find(diagnosis, "out-device")->severity, Finding::Warning);
        QCOMPARE(find(diagnosis, "out-device")->fix.last(), QString("dsp"));
    }

    void vanishedSpeakers()
    {
        const QByteArray dump = json(QJsonArray{
            QJsonObject{{"type", "PipeWire:Interface:Device"}, {"id", 53},
                        {"info", QJsonObject{{"props", QJsonObject{{"device.name", "alsa_card.platform-sound"}}}}}},
        });
        auto snapshot = outputSnapshot({sink(2, "bt")}, "bt");
        snapshot.pipewire = Probe::reducePipewireDump(dump);
        snapshot.cards = json(QJsonArray{QJsonObject{
            {"name", "alsa_card.platform-sound"}, {"active_profile", "HiFi"},
            {"properties", QJsonObject{{"device.description", "Built-in Audio"}}},
            {"profiles", QJsonObject{{"HiFi", QJsonObject{{"sinks", 2}, {"sources", 0}, {"available", true}}}}},
        }});
        QCOMPARE(find(Probe::diagnose(snapshot, 0), "out-vanished:alsa_card.platform-sound")->severity, Finding::Error);
    }

    void bluetoothCallModeOffersMusicOnlyWhenIdle()
    {
        auto snapshot = outputSnapshot({sink(2, "bt")}, "bt");
        QJsonObject btSource = source(5, "bt_in");
        btSource.insert("properties", QJsonObject{{"device.api", "bluez5"}, {"device.name", "bluez_card.AA"}});
        snapshot.sources = json(QJsonArray{source(1, "mic"), btSource});
        snapshot.cards = json(QJsonArray{QJsonObject{
            {"name", "bluez_card.AA"},
            {"active_profile", "headset-head-unit"},
            {"properties", QJsonObject{{"device.api", "bluez5"}, {"device.description", "Buds"}}},
            {"profiles", QJsonObject{
                {"a2dp-sink", QJsonObject{{"sources", 0}, {"sinks", 1}, {"priority", 40}, {"available", true}}},
                {"headset-head-unit", QJsonObject{{"sources", 1}, {"sinks", 1}, {"priority", 30}, {"available", true}}},
            }},
        }});
        const auto idle = Probe::diagnose(snapshot, 0);
        const auto *mode = find(idle, "out-callmode:bluez_card.AA");
        QCOMPARE(mode->severity, Finding::Info);
        QCOMPARE(mode->fix, QStringList({"pactl", "set-card-profile", "bluez_card.AA", "a2dp-sink"}));

        snapshot.sourceOutputs = json(QJsonArray{QJsonObject{{"index", 3}, {"source", 5}, {"mute", false},
                                                             {"properties", QJsonObject{{"application.name", "Chromium"}}}}});
        const auto inCall = Probe::diagnose(snapshot, 0);
        QVERIFY(find(inCall, "out-callmode:bluez_card.AA")->fix.isEmpty());
    }

    void bluetoothSwitchedOffTurnsOnInMusicMode()
    {
        auto snapshot = outputSnapshot({sink(1, "speakers")}, "speakers");
        snapshot.cards = json(QJsonArray{QJsonObject{
            {"name", "bluez_card.AA"}, {"active_profile", "off"},
            {"properties", QJsonObject{{"device.api", "bluez5"}, {"device.description", "Buds"}}},
            {"profiles", QJsonObject{
                {"off", QJsonObject{{"sources", 0}, {"sinks", 0}, {"priority", 0}}},
                {"a2dp-sink", QJsonObject{{"sources", 0}, {"sinks", 1}, {"priority", 40}, {"available", true}}},
                {"headset-head-unit", QJsonObject{{"sources", 1}, {"sinks", 1}, {"priority", 30}, {"available", true}}},
            }},
        }});
        const auto diagnosis = Probe::diagnose(snapshot, 0);
        QCOMPARE(find(diagnosis, "out-profile:bluez_card.AA")->fix.last(), QString("a2dp-sink"));
    }

    void bluetoothErrorsAreReported()
    {
        const QByteArray dump = json(QJsonArray{QJsonObject{
            {"type", "PipeWire:Interface:Node"},
            {"info", QJsonObject{{"state", "error"}, {"error", "Received error event"},
                                 {"props", QJsonObject{{"media.class", "Audio/Sink"}, {"node.name", "bluez_output.AA.1"},
                                                       {"node.description", "Buds"}}}}}}});
        auto snapshot = outputSnapshot({sink(1, "bluez_output.AA.1")}, "bluez_output.AA.1");
        snapshot.pipewire = Probe::reducePipewireDump(dump);
        const auto diagnosis = Probe::diagnose(snapshot, 0);
        const auto *node = find(diagnosis, "out-node:bluez_output.AA.1");
        QCOMPARE(node->severity, Finding::Error);
        QCOMPARE(node->steps.size(), 3);
        QVERIFY(!find(diagnosis, "node:bluez_output.AA.1"));  // not a microphone problem
    }

    void speakerSafetyDaemon()
    {
        auto snapshot = outputSnapshot({sink(1, "speakers")}, "speakers");
        snapshot.speakerSafety = "failed";
        const auto *safety = find(Probe::diagnose(snapshot, 0), "out-safety");
        QCOMPARE(safety->severity, Finding::Error);
        QCOMPARE(safety->fix.first(), QString("pkexec"));
        QVERIFY(!Backend::isSafeFix(*safety));
        snapshot.speakerSafety = "active";
        QVERIFY(!find(Probe::diagnose(snapshot, 0), "out-safety"));
        snapshot.speakerSafety.clear();  // not an Asahi Mac
        QVERIFY(!find(Probe::diagnose(snapshot, 0), "out-safety"));
    }

    void mutedPlayersAndFilterStreams()
    {
        auto snapshot = outputSnapshot({sink(1, "speakers")}, "speakers");
        snapshot.sinkInputs = json(QJsonArray{
            QJsonObject{{"index", 7}, {"sink", 1}, {"mute", true}, {"corked", false},
                        {"volume", QJsonObject{{"mono", QJsonObject{{"value_percent", "100%"}}}}},
                        {"properties", QJsonObject{{"application.name", "Firefox"}}}},
            QJsonObject{{"index", 8}, {"sink", 1}, {"mute", false}, {"corked", false},
                        {"volume", QJsonObject{{"mono", QJsonObject{{"value_percent", "0%"}}}}},
                        {"properties", QJsonObject{{"application.name", "Spotify"}}}},
            QJsonObject{{"index", 9}, {"sink", 1}, {"mute", true},
                        {"properties", QJsonObject{{"node.link-group", "filter-chain-1"}}}},
        });
        const auto diagnosis = Probe::diagnose(snapshot, 0);
        QCOMPARE(find(diagnosis, "out-stream:7")->fix, QStringList({"pactl", "set-sink-input-mute", "7", "0"}));
        QCOMPARE(find(diagnosis, "out-stream:8")->fix.last(), QString("100%"));
        QVERIFY(!find(diagnosis, "out-stream:9"));
        QCOMPARE(diagnosis.players.size(), 2);
        QCOMPARE(diagnosis.players.first().toMap().value("sink").toString(), QString("speakers desc"));
    }

    void masterSwitchOff()
    {
        const QString contents =
            "Simple mixer control 'Master',0\n"
            "  Capabilities: pvolume pswitch\n"
            "  Front Left: Playback 40 [62%] [off]\n"
            "Simple mixer control 'Speaker',0\n"
            "  Capabilities: pswitch pswitch-joined\n"
            "  Mono: Playback [off]\n";
        QCOMPARE(Probe::offPlaybackSwitches(contents), QStringList({"Master"}));
        QVERIFY(Probe::offPlaybackSwitches(QString(contents).replace("[off]", "[on]")).isEmpty());
    }

    void speakerVerdicts()
    {
        QVERIFY(Backend::speakerFindings(false, false, {}, {}).isEmpty());
        QCOMPARE(Backend::speakerFindings(true, false, {}, {}).first().severity, Finding::Info);
        QCOMPARE(Backend::speakerFindings(false, true, {}, {}).first().severity, Finding::Info);
        QCOMPARE(Backend::speakerFindings(false, false, "heard", {}).first().severity, Finding::Ok);
        QCOMPARE(Backend::speakerFindings(false, false, "notHeard", {}).first().steps.size(), 4);
        QCOMPARE(Backend::speakerFindings(false, false, "stalled", {}).first().severity, Finding::Error);
        QCOMPARE(Backend::speakerFindings(false, false, {}, "stuck").first().severity, Finding::Error);
    }

    void chimePlaysLeftThenRight()
    {
        QAudioFormat format;
        format.setSampleRate(48000);
        format.setChannelCount(2);
        format.setSampleFormat(QAudioFormat::Float);
        const QByteArray data = SpeakerTest::chime(format);
        const int frames = 48000 * SpeakerTest::kSideMs / 1000;
        QCOMPARE(data.size(), qsizetype(frames) * 2 * 2 * qsizetype(sizeof(float)));
        const auto *samples = reinterpret_cast<const float *>(data.constData());
        auto peak = [&](int from, int to, int channel) {
            float most = 0;
            for (int i = from; i < to; ++i)
                most = std::max(most, std::fabs(samples[i * 2 + channel]));
            return most;
        };
        QVERIFY(peak(0, frames, 0) > 0.1f);
        QCOMPARE(peak(0, frames, 1), 0.0f);
        QCOMPARE(peak(frames, 2 * frames, 0), 0.0f);
        QVERIFY(peak(frames, 2 * frames, 1) > 0.1f);
        QVERIFY(peak(0, 2 * frames, 0) < 0.25f);  // gentle on headphones

        format.setChannelCount(1);
        format.setSampleFormat(QAudioFormat::Int16);
        QCOMPARE(SpeakerTest::chime(format).size(), qsizetype(frames) * 2 * 2);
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
