#pragma once

#include <QByteArray>
#include <QCoreApplication>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// A capture substream the kernel reports as open, and who opened it.
struct AlsaCapture {
    QString cardId;
    QString device;
    qint64 pid = 0;
    QString command;
};

// One sound card's simple mixer controls, as `amixer -c N scontents` prints them.
struct MixerCard {
    int index = 0;
    QString cardId;
    QString contents;
};

// A Chromium-family browser profile's Preferences file.
struct BrowserProfile {
    QString browser;
    QString profile;
    QByteArray preferences;
};

// Everything the diagnosis looks at, gathered in one pass. Collecting runs the
// audio tools and reads the disk, so it happens off the GUI thread; diagnosing
// is a pure function of this, so tests feed it recorded output.
struct Snapshot {
    bool serverReachable = false;
    QString serverError;
    QString defaultSource;
    QByteArray sources;
    QByteArray sourceOutputs;
    QByteArray cards;
    QString defaultSink;
    QByteArray sinks;
    QByteArray sinkInputs;
    // speakersafetyd's systemd state ("active", "failed", ...), empty where
    // it isn't installed. Asahi Macs keep their speakers silent without it.
    QString speakerSafety;
    QByteArray pipewire;  // reduced by reducePipewireDump()
    QList<AlsaCapture> alsaCaptures;
    QList<MixerCard> mixers;
    QList<BrowserProfile> browsers;
};

// One line of the checklist. A fix is a command the user can run with one
// click; an empty fix means the user has to act elsewhere.
struct Finding {
    enum Severity { Ok, Info, Warning, Error };

    QString id;
    Severity severity = Ok;
    QString title = {};
    QString detail = {};
    QString fixLabel = {};
    QStringList fix = {};
    bool confirm = false;
    QStringList steps = {};  // what to do, in order, when one click is not enough

    QVariantMap toVariant() const;
};

struct Diagnosis {
    QList<Finding> findings;
    QVariantList sources;    // {name, description, isDefault, muted, volume}
    QVariantList recorders;  // {application, source, paused, muted}
    QString defaultSource;
    QString defaultDescription;

    // The same, for what the computer plays.
    QList<Finding> outputFindings;
    QVariantList sinks;    // {name, description, isDefault, muted, volume}
    QVariantList players;  // {application, sink, paused, muted}
    QString defaultSink;
    QString defaultSinkDescription;

    Finding::Severity worst() const;
    Finding::Severity worstOutput() const;
};

class Probe {
    Q_DECLARE_TR_FUNCTIONS(Probe)

public:
    // Gathers a snapshot from the running system. The roots are parameters so
    // tests can point them at fixtures.
    static Snapshot collect(const QString &procRoot = "/proc", const QString &configRoot = {});

    static Diagnosis diagnose(const Snapshot &snapshot, qint64 selfPid);

    // Speakers and headphones; diagnose() calls it, filling the output half.
    static void diagnoseOutput(const Snapshot &snapshot, qint64 selfPid, Diagnosis &diagnosis);

    static QList<AlsaCapture> readAlsaCaptures(const QString &procRoot);
    static QList<BrowserProfile> readBrowsers(const QString &configRoot);
    static QStringList offCaptureSwitches(const QString &amixerContents);
    static QStringList offPlaybackSwitches(const QString &amixerContents);
    static QByteArray reducePipewireDump(const QByteArray &dump);

    static int volumePercent(const QJsonObject &volume);
    static const QStringList restartAudio;
};
