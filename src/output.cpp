// The output half of the diagnosis: why nothing comes out of the speakers or
// the headphones.

#include "probe.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace {

bool isBluetooth(const QJsonObject &props) { return props.value("device.api").toString() == "bluez5"; }

// Asahi's speaker amplifiers without the DSP in front of them: playing into
// them directly sounds thin, and is what speakersafetyd guards against.
bool isRawSpeakers(const QString &name) { return name.contains("RawSpeakers"); }

bool isNullSink(const QString &name) { return name == "auto_null" || name.startsWith("auto_null."); }

bool unpluggedPort(const QJsonObject &sink) {
    const QString active = sink.value("active_port").toString();
    for (const auto &value : sink.value("ports").toArray()) {
        const QJsonObject port = value.toObject();
        if (port.value("name").toString() == active)
            return port.value("availability").toString() == "not available";
    }
    return false;
}

// Telling an orphaned filter's sink from the filter's output stream: both
// halves carry the same link group.
QString linkGroup(const QJsonObject &sink) {
    return sink.value("properties").toObject().value("node.link-group").toString();
}

} // namespace

void Probe::diagnoseOutput(const Snapshot &snapshot, qint64 selfPid, Diagnosis &diagnosis) {
    auto &findings = diagnosis.outputFindings;

    if (!snapshot.serverReachable) {
        findings << Finding{"out-server", Finding::Error, tr("The audio server isn't responding"),
                            snapshot.serverError.isEmpty()
                                ? tr("PipeWire is not running, so nothing can play sound.")
                                : snapshot.serverError,
                            tr("Restart audio"), restartAudio};
        return;
    }

    const QJsonObject pipewire = QJsonDocument::fromJson(snapshot.pipewire).object();
    const QStringList stuckSteps{
        tr("Click Restart audio and wait a few seconds."),
        tr("Play the test sound again (Space)."),
        tr("If this is still here, the sound driver itself is stuck: save your work and restart the computer."),
    };

    // Filter chains whose output goes nowhere: their sink accepts sound and
    // drops it, with no error anywhere.
    QHash<QString, QJsonObject> orphanByGroup;
    QList<QJsonObject> orphans;
    for (const auto &value : pipewire.value("missingOutputTargets").toArray()) {
        const QJsonObject stream = value.toObject();
        orphans << stream;
        if (!stream.value("group").toString().isEmpty())
            orphanByGroup.insert(stream.value("group").toString(), stream);
    }

    const QJsonArray sinks = QJsonDocument::fromJson(snapshot.sinks).array();
    QHash<int, QString> descriptionByIndex;
    QJsonObject defaultSink;
    QList<QJsonObject> outputs;
    for (const auto &value : sinks) {
        const QJsonObject sink = value.toObject();
        const QString name = sink.value("name").toString();
        descriptionByIndex.insert(sink.value("index").toInt(), sink.value("description").toString());
        if (name == snapshot.defaultSink)
            defaultSink = sink;
        if (isNullSink(name) || (isRawSpeakers(name) && name != snapshot.defaultSink))
            continue;
        outputs << sink;
        diagnosis.sinks << QVariantMap{
            {"name", name},
            {"description", sink.value("description").toString()},
            {"isDefault", name == snapshot.defaultSink},
            {"muted", sink.value("mute").toBool()},
            {"volume", volumePercent(sink.value("volume").toObject())},
        };
    }
    diagnosis.defaultSink = snapshot.defaultSink;
    diagnosis.defaultSinkDescription = defaultSink.value("description").toString();

    // The replacement offered is the first output that can actually play:
    // plugged in, not muted, not dropping its sound, not the raw amplifiers.
    auto playable = [&](const QJsonObject &sink) {
        return !unpluggedPort(sink) && !isRawSpeakers(sink.value("name").toString()) &&
               !orphanByGroup.contains(linkGroup(sink));
    };
    QJsonObject best;
    for (const auto &sink : outputs)
        if (sink.value("name").toString() != snapshot.defaultSink && playable(sink) && !sink.value("mute").toBool()) {
            best = sink;
            break;
        }
    if (best.isEmpty())
        for (const auto &sink : outputs)
            if (sink.value("name").toString() != snapshot.defaultSink && playable(sink)) {
                best = sink;
                break;
            }
    const QString bestName = best.value("name").toString();
    const QString bestDescription = best.value("description").toString();
    const QStringList useBest = bestName.isEmpty() ? QStringList() : QStringList{"pactl", "set-default-sink", bestName};
    const QString useBestLabel = bestName.isEmpty() ? QString() : tr("Use %1").arg(bestDescription);

    const QString defaultName = defaultSink.value("name").toString();
    if (outputs.isEmpty()) {
        findings << Finding{"out-device", Finding::Error, tr("No speakers or headphones found"),
                            tr("PipeWire doesn't list any output device. It may be unplugged, switched off in a "
                               "sound card profile, or its driver may have stopped.")};
    } else if (defaultSink.isEmpty() || isNullSink(defaultName)) {
        findings << Finding{"out-device", Finding::Error, tr("No default output"),
                            tr("Applications that play to the default output have nowhere to send sound."),
                            useBestLabel, useBest};
    } else if (isRawSpeakers(defaultName)) {
        findings << Finding{"out-device", Finding::Warning, tr("Sound goes straight to the speaker amplifiers"),
                            tr("\"%1\" skips the speaker processing, so it sounds thin and the speaker "
                               "protection may turn it down.").arg(diagnosis.defaultSinkDescription),
                            useBestLabel, useBest};
    } else {
        findings << Finding{"out-device", Finding::Ok, tr("Output"), diagnosis.defaultSinkDescription};
    }

    if (!defaultSink.isEmpty() && !isNullSink(defaultName)) {
        if (defaultSink.value("mute").toBool())
            findings << Finding{"out-mute", Finding::Error, tr("The sound is muted"),
                                tr("\"%1\" is muted for the whole system.").arg(diagnosis.defaultSinkDescription),
                                tr("Unmute"), {"pactl", "set-sink-mute", defaultName, "0"}};
        else
            findings << Finding{"out-mute", Finding::Ok, tr("Not muted"), tr("The system isn't muting the sound.")};

        const int volume = volumePercent(defaultSink.value("volume").toObject());
        // Raised to a moderate level, not full: headphones may be on.
        if (volume < 5)
            findings << Finding{"out-volume", Finding::Error, tr("The volume is at %1%").arg(volume),
                                tr("That is too quiet to hear anything."),
                                tr("Raise to 50%"), {"pactl", "set-sink-volume", defaultName, "50%"}};
        else if (volume < 20)
            findings << Finding{"out-volume", Finding::Warning, tr("The volume is low (%1%)").arg(volume),
                                tr("You may barely hear the other people."),
                                tr("Raise to 50%"), {"pactl", "set-sink-volume", defaultName, "50%"}};
        else
            findings << Finding{"out-volume", Finding::Ok, tr("Volume"), tr("%1%").arg(volume)};

        if (unpluggedPort(defaultSink)) {
            QString availablePort;
            for (const auto &value : defaultSink.value("ports").toArray()) {
                const QJsonObject port = value.toObject();
                if (port.value("availability").toString() != "not available" &&
                    port.value("name").toString() != defaultSink.value("active_port").toString()) {
                    availablePort = port.value("name").toString();
                    break;
                }
            }
            findings << Finding{"out-port", Finding::Error, tr("Nothing is plugged into %1").arg(
                                    diagnosis.defaultSinkDescription),
                                tr("Sound goes to a jack with nothing connected to it."),
                                availablePort.isEmpty() ? useBestLabel : tr("Switch output"),
                                availablePort.isEmpty()
                                    ? useBest
                                    : QStringList{"pactl", "set-sink-port", defaultName, availablePort}};
        }
    }

    // Card profiles: Bluetooth headsets switched off or stuck in call mode,
    // sound cards switched off, and profiles promising outputs PipeWire
    // never made.
    const QJsonObject sinksPerDevice = pipewire.value("sinksPerDevice").toObject();
    QSet<int> recordingSources;
    for (const auto &value : QJsonDocument::fromJson(snapshot.sourceOutputs).array())
        recordingSources.insert(value.toObject().value("source").toInt());
    const QJsonArray sources = QJsonDocument::fromJson(snapshot.sources).array();
    bool hardwareMissing = false;
    for (const auto &value : QJsonDocument::fromJson(snapshot.cards).array()) {
        const QJsonObject card = value.toObject();
        const QJsonObject profiles = card.value("profiles").toObject();
        const QString active = card.value("active_profile").toString();
        const QString cardName = card.value("name").toString();
        const QJsonObject props = card.value("properties").toObject();
        const QString description = props.value("device.description").toString(cardName);
        const QJsonObject activeProfile = profiles.value(active).toObject();

        QString musicProfile;  // the best profile that plays without the microphone
        int bestPriority = -1;
        for (auto it = profiles.begin(); it != profiles.end(); ++it) {
            const QJsonObject profile = it.value().toObject();
            if (profile.value("sinks").toInt() > 0 && profile.value("available").toBool(true) &&
                profile.value("priority").toInt() > bestPriority) {
                musicProfile = it.key();
                bestPriority = profile.value("priority").toInt();
            }
        }

        if (activeProfile.value("sinks").toInt() > 0) {
            if (sinksPerDevice.contains(cardName) && sinksPerDevice.value(cardName).toInt() == 0) {
                hardwareMissing = true;
                findings << Finding{"out-vanished:" + cardName, Finding::Error,
                                    tr("The speakers of %1 have disappeared").arg(description),
                                    tr("The sound card is there, but PipeWire couldn't open its outputs, so "
                                       "nothing plays."),
                                    tr("Restart audio"), restartAudio, false, stuckSteps};
            }
            // A Bluetooth headset in call mode plays phone-quality mono.
            // Music mode turns its microphone off, so it's only offered when
            // nothing records from it.
            if (isBluetooth(props) && activeProfile.value("sources").toInt() > 0 && !musicProfile.isEmpty() &&
                profiles.value(musicProfile).toObject().value("sources").toInt() == 0) {
                bool recording = false;
                for (const auto &source : sources) {
                    const QJsonObject object = source.toObject();
                    if (object.value("properties").toObject().value("device.name").toString() == cardName &&
                        recordingSources.contains(object.value("index").toInt()))
                        recording = true;
                }
                findings << Finding{"out-callmode:" + cardName, Finding::Info,
                                    tr("%1 is in call mode").arg(description),
                                    recording
                                        ? tr("Sound is mono and phone quality while a call uses its microphone. "
                                             "That is normal during a call.")
                                        : tr("Sound is mono and phone quality while its microphone is on. Music "
                                             "mode sounds better, but turns the microphone off."),
                                    recording ? QString() : tr("Use music mode"),
                                    recording ? QStringList()
                                              : QStringList{"pactl", "set-card-profile", cardName, musicProfile}};
            }
            continue;
        }
        if (musicProfile.isEmpty())
            continue;
        const QStringList fix{"pactl", "set-card-profile", cardName, musicProfile};
        if (isBluetooth(props) && active == "off")
            findings << Finding{"out-profile:" + cardName, Finding::Warning, tr("%1 is switched off").arg(description),
                                tr("The headset is connected, but its sound profile is set to Off."),
                                tr("Turn on"), fix};
        else if (active == "off")
            findings << Finding{"out-profile:" + cardName, Finding::Warning, tr("%1 is switched off").arg(description),
                                tr("Its sound card profile is set to Off, which hides its outputs."),
                                tr("Turn on"), fix};
    }

    bool broken = hardwareMissing;
    for (const auto &stream : orphans) {
        broken = true;
        // Name the filter by the sink people pick, "MacBook Speakers", not by
        // its internal output stream.
        QString shown = stream.value("description").toString();
        bool isDefault = false;
        for (const auto &sink : outputs)
            if (!stream.value("group").toString().isEmpty() && linkGroup(sink) == stream.value("group").toString()) {
                shown = sink.value("description").toString();
                isDefault = sink.value("name").toString() == defaultName;
            }
        if (hardwareMissing && !isDefault)
            continue;  // Same cause, already explained above.
        Finding finding{"out-orphan:" + stream.value("name").toString(),
                        isDefault ? Finding::Error : Finding::Warning,
                        tr("%1 plays into a device that is gone").arg(shown),
                        tr("It sends its sound to \"%1\", which no longer exists, so nothing comes out.")
                            .arg(stream.value("target").toString()),
                        tr("Restart audio"), restartAudio, false, stuckSteps};
        if (!isDefault)
            finding.steps.prepend(tr("Your sound plays elsewhere for now; this only matters when you switch to %1.")
                                      .arg(shown));
        findings << finding;
    }
    for (const auto &value : pipewire.value("outputErrors").toArray()) {
        const QJsonObject node = value.toObject();
        broken = true;
        const QString name = node.value("name").toString();
        const bool bluetooth = name.startsWith("bluez_");
        findings << Finding{"out-node:" + name, Finding::Error,
                            tr("PipeWire can't play to %1").arg(node.value("description").toString()),
                            node.value("error").toString(tr("The device reported an error.")),
                            tr("Restart audio"), restartAudio, false,
                            bluetooth ? QStringList{tr("Turn the headset off and on again, or reconnect it."),
                                                    tr("Still failing: click Restart audio."),
                                                    tr("Move closer to the computer: weak Bluetooth drops the sound.")}
                                      : QStringList{}};
    }

    // Asahi Macs: without speakersafetyd the kernel keeps the speakers at a
    // whisper, or silent, to protect them.
    if (!snapshot.speakerSafety.isEmpty() && snapshot.speakerSafety != "active" &&
        snapshot.speakerSafety != "activating" && snapshot.speakerSafety != "reloading") {
        broken = true;
        findings << Finding{"out-safety", Finding::Error, tr("The speaker protection isn't running"),
                            tr("Without speakersafetyd (%1), the MacBook speakers stay silent or very quiet to "
                               "protect them. Headphones and Bluetooth still work.").arg(snapshot.speakerSafety),
                            tr("Start it"), {"pkexec", "systemctl", "restart", "speakersafetyd"}, false,
                            {tr("Click Start it and enter your password."),
                             tr("Play the test sound again (Space)."),
                             tr("Still failing: run journalctl -u speakersafetyd in a terminal to see why.")}};
    }
    if (!broken)
        findings << Finding{"out-access", Finding::Ok, tr("Sound path"),
                            tr("Every output is connected to a working device.")};

    // Playing streams, and per-application mutes or volumes at zero.
    for (const auto &value : QJsonDocument::fromJson(snapshot.sinkInputs).array()) {
        const QJsonObject input = value.toObject();
        const QJsonObject props = input.value("properties").toObject();
        // Filters' own streams aren't applications.
        if (props.contains("node.link-group") || props.value("node.virtual").toVariant().toString() == "true")
            continue;
        const QString application = props.value("application.name").toString();
        const qint64 pid = props.value("application.process.id").toVariant().toLongLong();
        if (selfPid && pid == selfPid)
            continue;
        const QString sink = descriptionByIndex.value(input.value("sink").toInt());
        const bool muted = input.value("mute").toBool();
        const int volume = volumePercent(input.value("volume").toObject());
        if (!application.isEmpty())
            diagnosis.players << QVariantMap{{"application", application}, {"sink", sink},
                                             {"paused", input.value("corked").toBool()},
                                             {"muted", muted || volume < 5}};
        const QString label = application.isEmpty() ? props.value("media.name").toString() : application;
        const QString index = QString::number(input.value("index").toInt());
        if (muted)
            findings << Finding{"out-stream:" + index, application.isEmpty() ? Finding::Info : Finding::Warning,
                                tr("%1 is muted in the mixer").arg(label),
                                tr("This one application is muted, so you hear nothing from it."),
                                tr("Unmute"), {"pactl", "set-sink-input-mute", index, "0"}};
        else if (volume < 5)
            findings << Finding{"out-stream:" + index, application.isEmpty() ? Finding::Info : Finding::Warning,
                                tr("%1 is turned down to %2%").arg(label).arg(volume),
                                tr("This one application is too quiet to hear."),
                                tr("Raise to 100%"), {"pactl", "set-sink-input-volume", index, "100%"}};
    }

    for (const auto &mixer : snapshot.mixers)
        for (const auto &control : offPlaybackSwitches(mixer.contents))
            findings << Finding{QString("out-mixer:%1").arg(mixer.index), Finding::Warning,
                                tr("Playback is switched off on %1").arg(mixer.cardId),
                                tr("The sound card's own Master switch is off, below PipeWire."),
                                tr("Switch on"),
                                {"amixer", "-c", QString::number(mixer.index), "sset", control, "unmute"}};
}
