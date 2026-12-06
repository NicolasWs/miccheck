#include "probe.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>

namespace {

struct Result {
    bool ok = false;
    QByteArray out;
    QString error;
};

// The audio tools answer in milliseconds; a timeout means the server is hung,
// which is itself worth reporting rather than waiting on.
Result run(const QString &program, const QStringList &arguments, int timeout = 3000) {
    Result result;
    if (QStandardPaths::findExecutable(program).isEmpty()) {
        result.error = Probe::tr("%1 is not installed").arg(program);
        return result;
    }
    QProcess process;
    process.start(program, arguments);
    if (!process.waitForFinished(timeout)) {
        process.kill();
        process.waitForFinished(500);
        result.error = Probe::tr("%1 did not answer").arg(program);
        return result;
    }
    result.out = process.readAllStandardOutput();
    result.ok = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (!result.ok)
        result.error = QString::fromUtf8(process.readAllStandardError()).trimmed();
    return result;
}

QString readText(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// Processes that open capture devices on behalf of everyone else. Anything
// else holding a capture substream keeps PipeWire, and so the browser, out.
bool isAudioService(const QString &command) {
    static const QStringList services{"pipewire", "wireplumber", "pipewire-pulse", "pulseaudio",
                                      "speakersafetyd", "jackd", "jackdbus"};
    return services.contains(command);
}

QString siteLabel(QString pattern) {
    pattern = pattern.section(',', 0, 0);
    pattern.remove(QRegularExpression("^https?://"));
    pattern.remove(QRegularExpression(":443$"));
    pattern.remove("[*.]");
    return pattern;
}

} // namespace

const QStringList Probe::restartAudio{"systemctl", "--user", "restart", "pipewire", "pipewire-pulse", "wireplumber"};

int Probe::volumePercent(const QJsonObject &volume) {
    int highest = 0;
    for (const auto &channel : volume)
        highest = std::max(highest, channel.toObject().value("value_percent").toString().remove('%').toInt());
    return highest;
}

QVariantMap Finding::toVariant() const {
    static const char *names[] = {"ok", "info", "warning", "error"};
    return {{"id", id}, {"severity", names[severity]}, {"title", title}, {"detail", detail},
            {"fixLabel", fixLabel}, {"fix", fix}, {"confirm", confirm}, {"steps", steps}};
}

static Finding::Severity worstOf(const QList<Finding> &findings) {
    Finding::Severity worst = Finding::Ok;
    for (const auto &finding : findings)
        worst = std::max(worst, finding.severity);
    return worst;
}

Finding::Severity Diagnosis::worst() const { return worstOf(findings); }
Finding::Severity Diagnosis::worstOutput() const { return worstOf(outputFindings); }

QList<AlsaCapture> Probe::readAlsaCaptures(const QString &procRoot) {
    QList<AlsaCapture> captures;
    static const QRegularExpression ownerPattern(R"(owner_pid\s*:\s*(\d+))");
    const QDir asound(procRoot + "/asound");
    for (const auto &card : asound.entryList({"card*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QDir cardDir(asound.filePath(card));
        const QString cardId = readText(cardDir.filePath("id")).trimmed();
        for (const auto &pcm : cardDir.entryList({"pcm*c"}, QDir::Dirs)) {
            const QDir pcmDir(cardDir.filePath(pcm));
            for (const auto &sub : pcmDir.entryList({"sub*"}, QDir::Dirs)) {
                const QString status = readText(pcmDir.filePath(sub + "/status"));
                const auto match = ownerPattern.match(status);
                if (status.startsWith("closed") || !match.hasMatch())
                    continue;
                AlsaCapture capture;
                capture.cardId = cardId.isEmpty() ? card : cardId;
                capture.device = pcm;
                capture.pid = match.captured(1).toLongLong();
                capture.command = readText(QString("%1/%2/comm").arg(procRoot).arg(capture.pid)).trimmed();
                captures << capture;
            }
        }
    }
    return captures;
}

// Keeps only the microphone settings of each profile, so the GUI thread never
// parses the multi-megabyte Preferences files.
QList<BrowserProfile> Probe::readBrowsers(const QString &configRoot) {
    static const QList<QPair<QString, QString>> browsers{
        {"Chromium", "chromium"},
        {"Google Chrome", "google-chrome"},
        {"Brave", "BraveSoftware/Brave-Browser"},
        {"Microsoft Edge", "microsoft-edge"},
        {"Vivaldi", "vivaldi"},
    };
    const QString root = configRoot.isEmpty() ? QDir::homePath() + "/.config" : configRoot;
    QList<BrowserProfile> profiles;
    for (const auto &[browser, directory] : browsers) {
        const QDir dir(root + "/" + directory);
        for (const auto &profile : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (profile != "Default" && !profile.startsWith("Profile "))
                continue;
            QFile file(dir.filePath(profile + "/Preferences"));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject settings = QJsonDocument::fromJson(file.readAll()).object().value("profile").toObject();
            const QJsonObject reduced{
                {"name", settings.value("name")},
                {"default", settings.value("default_content_setting_values").toObject().value("media_stream_mic")},
                {"exceptions", settings.value("content_settings").toObject().value("exceptions").toObject()
                                   .value("media_stream_mic")},
            };
            profiles << BrowserProfile{browser, profile, QJsonDocument(reduced).toJson(QJsonDocument::Compact)};
        }
    }
    return profiles;
}

QStringList Probe::offPlaybackSwitches(const QString &contents) {
    // Only the card-wide Master switch: Speaker and Headphone switches are
    // flipped by the jack detection as headphones come and go.
    QStringList off;
    for (const auto &block : contents.split("Simple mixer control ", Qt::SkipEmptyParts)) {
        const QString name = block.section('\'', 1, 1);
        if (name != "Master" || !block.contains("pswitch"))
            continue;
        for (const auto &line : block.split('\n'))
            if (line.contains(": Playback") && line.contains("[off]")) {
                off << name;
                break;
            }
    }
    return off;
}

QStringList Probe::offCaptureSwitches(const QString &contents) {
    // Only the card-wide Capture switch: per-input switches like "Headset Mic"
    // are turned off on purpose by PipeWire when another input is in use.
    QStringList off;
    for (const auto &block : contents.split("Simple mixer control ", Qt::SkipEmptyParts)) {
        const QString name = block.section('\'', 1, 1);
        if (name != "Capture" || !block.contains("cswitch"))
            continue;
        for (const auto &line : block.split('\n'))
            if (line.contains(": Capture") && line.contains("[off]")) {
                off << name;
                break;
            }
    }
    return off;
}

// Keeps what the diagnosis needs from the whole graph: nodes in an error
// state, streams waiting for a device that no longer exists, and how many
// microphones each sound card actually has.
QByteArray Probe::reducePipewireDump(const QByteArray &dump) {
    const QJsonArray objects = QJsonDocument::fromJson(dump).array();
    QSet<QString> nodeNames;
    QHash<int, QString> deviceNames;
    for (const auto &value : objects) {
        const QJsonObject object = value.toObject();
        const QJsonObject props = object.value("info").toObject().value("props").toObject();
        if (object.value("type").toString() == "PipeWire:Interface:Node")
            nodeNames.insert(props.value("node.name").toString());
        else if (object.value("type").toString() == "PipeWire:Interface:Device")
            deviceNames.insert(object.value("id").toInt(), props.value("device.name").toString());
    }

    QJsonArray errors, missingTargets, outputErrors, missingOutputTargets;
    QJsonObject sourcesPerDevice, sinksPerDevice;
    for (const auto &name : deviceNames) {
        sourcesPerDevice.insert(name, 0);
        sinksPerDevice.insert(name, 0);
    }
    for (const auto &value : objects) {
        const QJsonObject object = value.toObject();
        if (object.value("type").toString() != "PipeWire:Interface:Node")
            continue;
        const QJsonObject info = object.value("info").toObject();
        const QJsonObject props = info.value("props").toObject();
        const QString mediaClass = props.value("media.class").toString();
        const QString name = props.value("node.name").toString();
        const QString description = props.value("node.description").toString(name);

        if (mediaClass == "Audio/Source") {
            const QString device = deviceNames.value(props.value("device.id").toVariant().toInt());
            if (!device.isEmpty())
                sourcesPerDevice.insert(device, sourcesPerDevice.value(device).toInt() + 1);
        } else if (mediaClass == "Audio/Sink") {
            const QString device = deviceNames.value(props.value("device.id").toVariant().toInt());
            if (!device.isEmpty())
                sinksPerDevice.insert(device, sinksPerDevice.value(device).toInt() + 1);
        }
        const bool capture = mediaClass.contains("Source") || mediaClass.contains("Stream/Input");
        if (capture && info.value("state").toString() == "error")
            errors.append(QJsonObject{{"name", name}, {"description", description}, {"error", info.value("error")}});
        // A filter chain (echo cancellation, Asahi's speaker-mic DSP) pinned
        // to a device that vanished records silence without any error.
        const QString target = props.value("target.object").toString();
        if (mediaClass.startsWith("Stream/Input/Audio") && !target.isEmpty() && !target.at(0).isDigit() &&
            !nodeNames.contains(target))
            missingTargets.append(QJsonObject{{"name", name}, {"description", description}, {"target", target}});

        // The same on the way out: Asahi's speaker DSP plays into the raw
        // speaker device, and when that one is gone the speakers are silent.
        const bool playback = mediaClass.contains("Sink") || mediaClass.startsWith("Stream/Output/Audio");
        if (playback && info.value("state").toString() == "error")
            outputErrors.append(QJsonObject{{"name", name}, {"description", description}, {"error", info.value("error")}});
        if (mediaClass.startsWith("Stream/Output/Audio") && !target.isEmpty() && !target.at(0).isDigit() &&
            !nodeNames.contains(target))
            missingOutputTargets.append(QJsonObject{{"name", name}, {"description", description}, {"target", target},
                                                    {"group", props.value("node.link-group")}});
    }
    return QJsonDocument(QJsonObject{{"errors", errors}, {"missingTargets", missingTargets},
                                     {"sourcesPerDevice", sourcesPerDevice}, {"outputErrors", outputErrors},
                                     {"missingOutputTargets", missingOutputTargets},
                                     {"sinksPerDevice", sinksPerDevice}})
        .toJson(QJsonDocument::Compact);
}

Snapshot Probe::collect(const QString &procRoot, const QString &configRoot) {
    Snapshot snapshot;
    const auto info = run("pactl", {"info"});
    snapshot.serverReachable = info.ok;
    if (!info.ok) {
        snapshot.serverError = info.error;
        return snapshot;
    }
    snapshot.defaultSource = QString::fromUtf8(run("pactl", {"get-default-source"}).out).trimmed();
    snapshot.sources = run("pactl", {"-f", "json", "list", "sources"}).out;
    snapshot.sourceOutputs = run("pactl", {"-f", "json", "list", "source-outputs"}).out;
    snapshot.cards = run("pactl", {"-f", "json", "list", "cards"}).out;
    snapshot.defaultSink = QString::fromUtf8(run("pactl", {"get-default-sink"}).out).trimmed();
    snapshot.sinks = run("pactl", {"-f", "json", "list", "sinks"}).out;
    snapshot.sinkInputs = run("pactl", {"-f", "json", "list", "sink-inputs"}).out;
    const auto safety = run("systemctl", {"show", "--property=LoadState,ActiveState", "speakersafetyd"});
    if (safety.ok && safety.out.contains("LoadState=loaded")) {
        static const QRegularExpression state("ActiveState=(\\S+)");
        snapshot.speakerSafety = state.match(QString::fromUtf8(safety.out)).captured(1);
    }
    const auto dump = run("pw-dump", {});
    if (dump.ok)
        snapshot.pipewire = reducePipewireDump(dump.out);
    snapshot.alsaCaptures = readAlsaCaptures(procRoot);

    const QDir asound(procRoot + "/asound");
    for (const auto &card : asound.entryList({"card*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool numbered = false;
        const int index = card.mid(4).toInt(&numbered);
        if (!numbered)
            continue;
        const auto mixer = run("amixer", {"-c", QString::number(index), "scontents"});
        if (mixer.ok)
            snapshot.mixers << MixerCard{index, readText(asound.filePath(card + "/id")).trimmed(),
                                         QString::fromUtf8(mixer.out)};
    }
    snapshot.browsers = readBrowsers(configRoot);
    return snapshot;
}

Diagnosis Probe::diagnose(const Snapshot &snapshot, qint64 selfPid) {
    Diagnosis diagnosis;
    auto &findings = diagnosis.findings;

    if (!snapshot.serverReachable) {
        findings << Finding{"server", Finding::Error, tr("The audio server isn't responding"),
                            snapshot.serverError.isEmpty()
                                ? tr("PipeWire is not running, so no application can use a microphone.")
                                : snapshot.serverError,
                            tr("Restart audio"), restartAudio};
        diagnoseOutput(snapshot, selfPid, diagnosis);
        return diagnosis;
    }

    // Sources: microphones and the monitors of every output.
    const QJsonArray sources = QJsonDocument::fromJson(snapshot.sources).array();
    QHash<int, QString> descriptionByIndex;
    QJsonObject defaultSource;
    QList<QJsonObject> microphones;
    for (const auto &value : sources) {
        const QJsonObject source = value.toObject();
        const QJsonObject props = source.value("properties").toObject();
        const bool monitor = !source.value("monitor_source").toString().isEmpty() ||
                             props.value("device.class").toString() == "monitor";
        const QString name = source.value("name").toString();
        descriptionByIndex.insert(source.value("index").toInt(), source.value("description").toString());
        if (name == snapshot.defaultSource)
            defaultSource = source;
        if (!monitor)
            microphones << source;
        if (!monitor || name == snapshot.defaultSource)
            diagnosis.sources << QVariantMap{
                {"name", name},
                {"description", source.value("description").toString()},
                {"isDefault", name == snapshot.defaultSource},
                {"muted", source.value("mute").toBool()},
                {"volume", volumePercent(source.value("volume").toObject())},
            };
    }
    diagnosis.defaultSource = snapshot.defaultSource;
    diagnosis.defaultDescription = defaultSource.value("description").toString();

    const bool defaultIsMonitor = !defaultSource.isEmpty() &&
        (!defaultSource.value("monitor_source").toString().isEmpty() ||
         defaultSource.value("properties").toObject().value("device.class").toString() == "monitor");
    // The replacement offered is the first unmuted microphone.
    QJsonObject best;
    for (const auto &mic : microphones)
        if (!mic.value("mute").toBool()) {
            best = mic;
            break;
        }
    if (best.isEmpty() && !microphones.isEmpty())
        best = microphones.first();
    const QString bestMicrophone = best.value("name").toString();

    if (microphones.isEmpty()) {
        findings << Finding{"microphone", Finding::Error, tr("No microphone found"),
                            tr("PipeWire doesn't list any input device. It may be unplugged, switched off "
                               "in a sound card profile, or disabled in the firmware.")};
    } else if (defaultSource.isEmpty()) {
        findings << Finding{"microphone", Finding::Error, tr("No default microphone"),
                            tr("Applications that use the default input won't get any sound."),
                            tr("Use %1").arg(best.value("description").toString()),
                            {"pactl", "set-default-source", bestMicrophone}};
    } else if (defaultIsMonitor) {
        findings << Finding{"microphone", Finding::Error, tr("The default input is your speakers"),
                            tr("\"%1\" records what your computer plays, not your voice.")
                                .arg(diagnosis.defaultDescription),
                            tr("Use a microphone"), {"pactl", "set-default-source", bestMicrophone}};
    } else {
        findings << Finding{"microphone", Finding::Ok, tr("Microphone"), diagnosis.defaultDescription};
    }

    if (!defaultSource.isEmpty() && !defaultIsMonitor) {
        const QString name = defaultSource.value("name").toString();
        if (defaultSource.value("mute").toBool())
            findings << Finding{"mute", Finding::Error, tr("The microphone is muted"),
                                tr("It is muted for the whole system, so calls only get silence, even when "
                                   "they show you as unmuted."),
                                tr("Unmute"), {"pactl", "set-source-mute", name, "0"}};
        else
            findings << Finding{"mute", Finding::Ok, tr("Not muted"), tr("The system isn't muting the microphone.")};

        const int volume = volumePercent(defaultSource.value("volume").toObject());
        if (volume < 5)
            findings << Finding{"volume", Finding::Error, tr("The volume is at %1%").arg(volume),
                                tr("That is too quiet for anyone to hear you."),
                                tr("Raise to 100%"), {"pactl", "set-source-volume", name, "100%"}};
        else if (volume < 25)
            findings << Finding{"volume", Finding::Warning, tr("The volume is low (%1%)").arg(volume),
                                tr("People may have trouble hearing you."),
                                tr("Raise to 100%"), {"pactl", "set-source-volume", name, "100%"}};
        else
            findings << Finding{"volume", Finding::Ok, tr("Volume"), tr("%1%").arg(volume)};

        const QString activePort = defaultSource.value("active_port").toString();
        QString availablePort;
        bool activeUnplugged = false;
        for (const auto &value : defaultSource.value("ports").toArray()) {
            const QJsonObject port = value.toObject();
            const bool unplugged = port.value("availability").toString() == "not available";
            if (port.value("name").toString() == activePort)
                activeUnplugged = unplugged;
            else if (!unplugged && availablePort.isEmpty())
                availablePort = port.value("name").toString();
        }
        if (activeUnplugged)
            findings << Finding{"port", Finding::Warning, tr("The selected input is unplugged"),
                                tr("\"%1\" is set to an input that nothing is connected to.")
                                    .arg(diagnosis.defaultDescription),
                                availablePort.isEmpty() ? QString() : tr("Switch input"),
                                availablePort.isEmpty() ? QStringList()
                                                        : QStringList{"pactl", "set-source-port", name, availablePort}};

        // A virtual microphone (echo cancellation, a DSP chain) is fed by
        // another source, and muting that one silences it just the same.
        const QJsonObject props = defaultSource.value("properties").toObject();
        const bool isVirtual = props.value("device.api").toString().isEmpty() ||
                               props.value("node.virtual").toVariant().toString() == "true";
        if (isVirtual)
            for (const auto &mic : microphones)
                if (mic.value("name").toString() != name && mic.value("mute").toBool())
                    findings << Finding{"upstream:" + mic.value("name").toString(), Finding::Warning,
                                        tr("\"%1\" is muted").arg(mic.value("description").toString()),
                                        tr("Your microphone is a virtual one that may be fed by this source."),
                                        tr("Unmute"),
                                        {"pactl", "set-source-mute", mic.value("name").toString(), "0"}};
    }

    const QJsonObject pipewire = QJsonDocument::fromJson(snapshot.pipewire).object();
    const QJsonObject sourcesPerDevice = pipewire.value("sourcesPerDevice").toObject();
    const QStringList stuckSteps{
        tr("Click Restart audio and wait a few seconds."),
        tr("If this is still here, the sound driver itself is stuck: save your work and restart the computer."),
        tr("Then run the sound test again (Space)."),
    };

    // Card profiles: Bluetooth headsets in music mode, cards switched off,
    // and cards whose profile promises a microphone PipeWire never made.
    bool hardwareMissing = false;
    for (const auto &value : QJsonDocument::fromJson(snapshot.cards).array()) {
        const QJsonObject card = value.toObject();
        const QJsonObject profiles = card.value("profiles").toObject();
        const QString active = card.value("active_profile").toString();
        const QString cardName = card.value("name").toString();
        if (profiles.value(active).toObject().value("sources").toInt() > 0) {
            if (sourcesPerDevice.contains(cardName) && sourcesPerDevice.value(cardName).toInt() == 0) {
                hardwareMissing = true;
                const QString description = card.value("properties").toObject().value("device.description")
                                                .toString(cardName);
                findings << Finding{"vanished:" + cardName, Finding::Error,
                                    tr("The microphone of %1 has disappeared").arg(description),
                                    tr("The sound card is there, but its microphone could not be opened, so "
                                       "everything recorded from it is silent."),
                                    tr("Restart audio"), restartAudio, false, stuckSteps};
            }
            continue;
        }
        QString bestProfile;
        int bestPriority = -1;
        for (auto it = profiles.begin(); it != profiles.end(); ++it) {
            const QJsonObject profile = it.value().toObject();
            if (profile.value("sources").toInt() > 0 && profile.value("available").toBool(true) &&
                profile.value("priority").toInt() > bestPriority) {
                bestProfile = it.key();
                bestPriority = profile.value("priority").toInt();
            }
        }
        if (bestProfile.isEmpty())
            continue;
        const QJsonObject props = card.value("properties").toObject();
        const QString description = props.value("device.description").toString(card.value("name").toString());
        const QStringList fix{"pactl", "set-card-profile", card.value("name").toString(), bestProfile};
        if (props.value("device.api").toString() == "bluez5")
            findings << Finding{"profile:" + card.value("name").toString(), Finding::Warning,
                                tr("%1 is in music mode").arg(description),
                                tr("Bluetooth headsets turn their microphone off in high-quality playback "
                                   "mode. Switch to the headset mode to talk in calls."),
                                tr("Use headset mode"), fix};
        else if (active == "off")
            findings << Finding{"profile:" + card.value("name").toString(), Finding::Warning,
                                tr("%1 is switched off").arg(description),
                                tr("Its sound card profile is set to Off, which hides its microphone."),
                                tr("Turn on"), fix};
    }

    // Exclusive access: another program holding the hardware, or PipeWire
    // failing to open a device.
    bool blocked = false;
    for (const auto &capture : snapshot.alsaCaptures) {
        if (isAudioService(capture.command))
            continue;
        blocked = true;
        const QString command = capture.command.isEmpty() ? tr("Another program") : capture.command;
        findings << Finding{QString("busy:%1").arg(capture.pid), Finding::Error,
                            tr("%1 has the microphone to itself").arg(command),
                            tr("Process %1 opened the %2 capture device directly, so PipeWire and your "
                               "browser can't use it.").arg(capture.pid).arg(capture.cardId),
                            tr("Stop %1").arg(command), {"kill", QString::number(capture.pid)}, true,
                            {tr("Quit %1 yourself, or click Stop.").arg(command),
                             tr("Reload the call page, or leave and rejoin the call.")}};
    }
    for (const auto &value : pipewire.value("missingTargets").toArray()) {
        const QJsonObject stream = value.toObject();
        blocked = true;
        if (hardwareMissing)
            continue;  // Same cause, already explained above.
        findings << Finding{"orphan:" + stream.value("name").toString(), Finding::Error,
                            tr("%1 is waiting for a device that is gone").arg(stream.value("description").toString()),
                            tr("It records from \"%1\", which no longer exists, so it only passes on silence.")
                                .arg(stream.value("target").toString()),
                            tr("Restart audio"), restartAudio, false, stuckSteps};
    }
    for (const auto &value : pipewire.value("errors").toArray()) {
        const QJsonObject node = value.toObject();
        blocked = true;
        findings << Finding{"node:" + node.value("name").toString(), Finding::Error,
                            tr("PipeWire can't open %1").arg(node.value("description").toString()),
                            node.value("error").toString(tr("The device reported an error.")),
                            tr("Restart audio"), restartAudio};
    }
    if (!blocked)
        findings << Finding{"access", Finding::Ok, tr("Device access"),
                            tr("No other program is holding the microphone.")};

    // Recording streams, and per-application mutes the call can't see.
    for (const auto &value : QJsonDocument::fromJson(snapshot.sourceOutputs).array()) {
        const QJsonObject output = value.toObject();
        const QJsonObject props = output.value("properties").toObject();
        const QString application = props.value("application.name").toString();
        const qint64 pid = props.value("application.process.id").toVariant().toLongLong();
        if (selfPid && pid == selfPid)
            continue;
        const QString source = descriptionByIndex.value(output.value("source").toInt());
        const bool muted = output.value("mute").toBool();
        if (!application.isEmpty())
            diagnosis.recorders << QVariantMap{{"application", application}, {"source", source},
                                               {"paused", output.value("corked").toBool()}, {"muted", muted}};
        if (muted) {
            const QString label = application.isEmpty() ? props.value("media.name").toString() : application;
            findings << Finding{QString("stream:%1").arg(output.value("index").toInt()),
                                application.isEmpty() ? Finding::Warning : Finding::Error,
                                tr("%1's recording is muted").arg(label),
                                tr("This one stream is muted in the mixer, so it records silence."),
                                tr("Unmute"),
                                {"pactl", "set-source-output-mute", QString::number(output.value("index").toInt()), "0"}};
        }
    }

    // Browsers that remember "Block" for a site, or for every site.
    bool browserBlocked = false;
    for (const auto &profile : snapshot.browsers) {
        const QJsonObject settings = QJsonDocument::fromJson(profile.preferences).object();
        const QString name = profile.profile == "Default"
            ? profile.browser
            : QString("%1 (%2)").arg(profile.browser, settings.value("name").toString(profile.profile));
        if (settings.value("default").toInt() == 2) {
            browserBlocked = true;
            findings << Finding{"browser:" + name, Finding::Warning,
                                tr("%1 blocks the microphone on every site").arg(name),
                                tr("No site can ask for the microphone."),
                                {}, {}, false,
                                {tr("Open %1's settings.").arg(profile.browser),
                                 tr("Go to Privacy and security, then Site settings, then Microphone."),
                                 tr("Choose \"Sites can ask to use your microphone\", then reload the call page.")}};
        }
        const QJsonObject exceptions = settings.value("exceptions").toObject();
        for (auto it = exceptions.begin(); it != exceptions.end(); ++it) {
            if (it.value().toObject().value("setting").toInt() != 2)
                continue;
            browserBlocked = true;
            const QString site = siteLabel(it.key());
            findings << Finding{"site:" + name + it.key(), Finding::Warning,
                                tr("%1 blocks the microphone on %2").arg(name, site),
                                tr("The site can't ask for the microphone until you allow it."),
                                {}, {}, false,
                                {tr("Open %1 in %2.").arg(site, profile.browser),
                                 tr("Click the icon left of the address."),
                                 tr("Set Microphone to Allow, then reload the page.")}};
        }
    }
    if (!browserBlocked && !snapshot.browsers.isEmpty())
        findings << Finding{"browsers", Finding::Ok, tr("Browsers"), tr("No site is blocked from the microphone.")};

    for (const auto &mixer : snapshot.mixers)
        for (const auto &control : offCaptureSwitches(mixer.contents))
            findings << Finding{QString("mixer:%1").arg(mixer.index), Finding::Warning,
                                tr("Capture is switched off on %1").arg(mixer.cardId),
                                tr("The sound card's own capture switch is off, below PipeWire."),
                                tr("Switch on"),
                                {"amixer", "-c", QString::number(mixer.index), "sset", control, "cap"}};

    diagnoseOutput(snapshot, selfPid, diagnosis);
    return diagnosis;
}
