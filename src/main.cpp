// miccheck — shows why calls can't hear you, and fixes it.

#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QUrl>

#include "backend.h"
#include "cli.h"
#include "meter.h"
#include "speakertest.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    QStringList arguments;
    for (int i = 0; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);

    // Commands run without a display, from a terminal, a script, or the bar.
    const bool command = isCommand(arguments);
    if (command)
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QGuiApplication app(argc, argv);
    app.setApplicationName("miccheck");
    app.setApplicationVersion("0.1.0");

    // Matches the window to miccheck.desktop, so the compositor (Wayland
    // app_id) and the launcher pick up the installed icon.
    app.setDesktopFileName("miccheck");
    app.setWindowIcon(QIcon::fromTheme("miccheck"));

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    if (command || arguments.size() > 1) {
        const int code = runCommand(arguments);
        if (code >= 0)
            return code;
    }

    QQuickStyle::setStyle("Material");

    Theme theme;
    Meter meter;
    SpeakerTest speakerTest;
    Backend backend(&meter, &speakerTest);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::rediagnose);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("meter", &meter);
    engine.rootContext()->setContextProperty("speakerTest", &speakerTest);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    return app.exec();
}
