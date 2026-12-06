QT += core gui qml quick quickcontrols2 multimedia concurrent

CONFIG += c++17 release
TARGET = miccheck
TEMPLATE = app

HEADERS += \
    src/backend.h \
    src/cli.h \
    src/meter.h \
    src/probe.h \
    src/speakertest.h \
    src/theme.h \
    src/translator.h

SOURCES += \
    src/main.cpp \
    src/backend.cpp \
    src/cli.cpp \
    src/meter.cpp \
    src/output.cpp \
    src/probe.cpp \
    src/speakertest.cpp \
    src/theme.cpp \
    src/translator.cpp

RESOURCES += src/resources.qrc
