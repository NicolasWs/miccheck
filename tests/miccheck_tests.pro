QT += core gui quick quickcontrols2 multimedia concurrent testlib
CONFIG += c++17 testcase
TARGET = miccheck_tests
TEMPLATE = app

INCLUDEPATH += ../src

HEADERS += ../src/backend.h ../src/meter.h ../src/probe.h ../src/speakertest.h ../src/theme.h ../src/translator.h
SOURCES += miccheck_tests.cpp ../src/backend.cpp ../src/meter.cpp ../src/probe.cpp ../src/output.cpp ../src/speakertest.cpp ../src/theme.cpp \
    ../src/translator.cpp
