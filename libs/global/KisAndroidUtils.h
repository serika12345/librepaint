/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef __KISANDROIDUTILS_H_
#define __KISANDROIDUTILS_H_

#include <QString>
#include <kritaglobal_export.h>

class QTemporaryFile;

namespace KisAndroidUtils
{

// Installs the Android log handler and copies assets.
KRITAGLOBAL_EXPORT void performInitialSetup();

// Check whether we seem to be running on a Xiaomi device, which requires
// enabling several workarounds by default. If we need additional workarounds
// in the future, change this to return an enum or a flag set instead, depending
// on what's actually needed.
KRITAGLOBAL_EXPORT bool looksLikeXiaomiDevice();

// Check whether the device supports reporting low-memory situations as an exit
// reason. Devices that don't will instead report a SIGKILL.
KRITAGLOBAL_EXPORT bool isLowMemoryKillReportSupported();

// Checks , logs and clears the pending exception in the Java Native Interface.
// If an exception occurs while one is pending, the application dies. Some Qt
// stuff, such as QDesktopServices, can throw JNI errors and don't clear them.
KRITAGLOBAL_EXPORT void clearJniException(const QString &location);

// Checks whether we are in immersive mode, which is basically full-screen.
KRITAGLOBAL_EXPORT bool isInFullScreen();

// Enters or exits immersive mode if we're not in that state already.
KRITAGLOBAL_EXPORT void setFullScreen(bool fullScreen);

// Preserve the encoded document URI used by Android's URI permission grant.
KRITAGLOBAL_EXPORT QString encodedContentUri(const QString &uri);

// QFile::copy doesn't work on sandboxed directories, use this instead. The
// value placed in outErrorMessage is not translated, use it for logging or
// present it to the user as an internal error. On success, it will be cleared.
KRITAGLOBAL_EXPORT bool
copyFile(const QString &inputPath, const QString &outputPath, QString *outErrorMessage = nullptr);

KRITAGLOBAL_EXPORT bool
copyFileToTemporary(const QString &inputPath, QTemporaryFile &outputFile, QString *outErrorMessage = nullptr);

// A system file picker creates the document for a save before the export
// writes it. Report whether the provider holds that document with zero bytes,
// so a failed or cancelled export can remove what the picker created without
// touching a document that already had contents.
KRITAGLOBAL_EXPORT bool isEmptyDocument(const QString &uri);

// Deletes a document through its provider. Returns false when the provider
// refuses or the URI does not name a document.
KRITAGLOBAL_EXPORT bool removeDocument(const QString &uri);

} // namespace KisAndroidUtils

#endif // __KISANDROIDUTILS_H_
