#pragma once

#include <QStringList>

// Commands that need no display. Returns -1 when the arguments ask for the
// window instead.
int runCommand(const QStringList &arguments);

bool isCommand(const QStringList &arguments);
