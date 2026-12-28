#pragma once

#include <QString>
#include <QStringList>
#include <QtTypes>

namespace WinShareHelper {

// Triggers the native Windows 10/11 Share UI ("Share" popup) for the given top-level window handle
// and local file paths. Must be called from the GUI (STA) thread.
// On non-Windows platforms and in MinGW builds, returns false and sets errorOut.
bool showShareUi(quintptr hwnd, const QStringList& filePaths, const QString& title, QString* errorOut = nullptr);

} // namespace WinShareHelper
