/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisAndroidUtils.h"
#include "KisAndroidLogHandler.h"
#include <kis_debug.h>

#include <QFile>
#include <QStringList>
#include <QTemporaryFile>
#include <QUrl>

#include <QJniEnvironment>
#include <QJniObject>

namespace KisAndroidUtils
{

QString encodedContentUri(const QString &uri)
{
    return QUrl(uri).toString(QUrl::FullyEncoded);
}

void performInitialSetup()
{
    KisAndroidLogHandler::handler_init();

    QJniObject activity = QJniObject::callStaticObjectMethod("org/qtproject/qt/android/QtNative",
                                                             "activity",
                                                             "()Landroid/app/Activity;");
    if (activity.isValid()) {
        activity.callMethod<void>("copyAssets", "()V");
    } else {
        qWarning("performInitialSetup: activity not valid");
    }
}

bool looksLikeXiaomiDevice()
{
    // The device isn't going to change, so let's cache the slow JNI call.
    static bool checked;
    static bool result;
    if (!checked) {
        checked = true;
        result =
            QJniObject::callStaticMethod<jboolean>("org/krita/android/MainActivity", "looksLikeXiaomiDevice", "()Z");
    }
    return result;
}

bool isLowMemoryKillReportSupported()
{
    // The support is device-bound and will never change, so cache the JNI call.
    static bool checked;
    static bool result;
    if (!checked) {
        checked = true;
        result = QJniObject::callStaticMethod<jboolean>("org/krita/android/MainActivity",
                                                        "isLowMemoryKillReportSupported",
                                                        "()Z");
    }
    return result;
}

void clearJniException(const QString &location)
{
    QJniEnvironment env;
    if (env->ExceptionCheck()) {
        warnKrita << "JNI exception occurred" << location;
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
}

bool isInFullScreen()
{
    QJniObject activity = QJniObject::callStaticObjectMethod("org/qtproject/qt/android/QtNative",
                                                             "activity",
                                                             "()Landroid/app/Activity;");
    KisAndroidUtils::clearJniException(QStringLiteral("getting activity in isInFullScreen"));
    if (activity.isValid()) {
        bool fullScreen = activity.callMethod<jboolean>("isInFullScreen", "()Z");
        KisAndroidUtils::clearJniException(QStringLiteral("calling isInFullScreen"));
        return fullScreen;
    } else {
        qWarning("isInFullScreen: activity not valid");
        return false;
    }
}

void setFullScreen(bool fullScreen)
{
    QJniObject activity = QJniObject::callStaticObjectMethod("org/qtproject/qt/android/QtNative",
                                                             "activity",
                                                             "()Landroid/app/Activity;");
    KisAndroidUtils::clearJniException(QStringLiteral("getting activity in setFullScreen"));
    if (activity.isValid()) {
        activity.callMethod<void>("setFullScreenOnUiThread", "(Z)V", jboolean(fullScreen));
        KisAndroidUtils::clearJniException(QStringLiteral("calling setFullScreenOnUiThread"));
    } else {
        qWarning("setFullScreen: activity not valid");
    }
}

namespace
{
bool clearPendingJniException(const QString &location)
{
    QJniEnvironment env;
    if (!env->ExceptionCheck()) {
        return false;
    }

    warnKrita << "JNI exception occurred" << location;
    env->ExceptionDescribe();
    env->ExceptionClear();
    return true;
}

QString androidDescriptorMode(QIODevice::OpenMode openMode)
{
    if (openMode.testFlag(QIODevice::Append)) {
        return QStringLiteral("wa");
    }
    if (openMode.testFlag(QIODevice::WriteOnly) && openMode.testFlag(QIODevice::Truncate)) {
        return QStringLiteral("rwt");
    }
    if (openMode.testFlag(QIODevice::ReadOnly) && openMode.testFlag(QIODevice::WriteOnly)) {
        return QStringLiteral("rw");
    }
    if (openMode.testFlag(QIODevice::WriteOnly)) {
        return QStringLiteral("w");
    }
    return QStringLiteral("r");
}

// The tree URI of a folder from the folder picker followed by the names of a
// file below it, as scripts build the path of an exported file, names no
// document that ContentResolver opens. The content file engine of Qt resolves
// the names and creates a missing file.
bool isPathBelowTreeUri(const QString &path)
{
    const QStringList segments = QUrl(path).path(QUrl::FullyEncoded).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    return segments.size() > 2 && segments.at(0) == QLatin1String("tree")
        && !segments.contains(QLatin1String("document"));
}

// Looks up the ContentResolver of the activity and parses a content URI for
// the calls that address a document directly.
bool resolveContentUri(const QString &path, QJniObject *outResolver, QJniObject *outUri, QString *outErrorMessage)
{
    const QJniObject activity = QJniObject::callStaticObjectMethod(
        "org/qtproject/qt/android/QtNative",
        "activity",
        "()Landroid/app/Activity;");
    if (clearPendingJniException(QStringLiteral("getting activity to open an Android content URI"))
        || !activity.isValid()) {
        if (outErrorMessage) {
            *outErrorMessage = QStringLiteral("failed to get the Android activity for '%1'").arg(path);
        }
        return false;
    }

    *outResolver = activity.callObjectMethod(
        "getContentResolver",
        "()Landroid/content/ContentResolver;");
    if (clearPendingJniException(QStringLiteral("getting ContentResolver to open an Android content URI"))
        || !outResolver->isValid()) {
        if (outErrorMessage) {
            *outErrorMessage = QStringLiteral("failed to get Android ContentResolver for '%1'").arg(path);
        }
        return false;
    }

    const QJniObject javaPath = QJniObject::fromString(encodedContentUri(path));
    *outUri = QJniObject::callStaticObjectMethod(
        "android/net/Uri",
        "parse",
        "(Ljava/lang/String;)Landroid/net/Uri;",
        javaPath.object<jstring>());
    if (clearPendingJniException(QStringLiteral("parsing an Android content URI")) || !outUri->isValid()) {
        if (outErrorMessage) {
            *outErrorMessage = QStringLiteral("failed to parse Android content URI '%1'").arg(path);
        }
        return false;
    }

    return true;
}

// A file opened by path or, for a document URI, through the
// ParcelFileDescriptor of its provider. The descriptor stays owned by the
// ParcelFileDescriptor and is closed through it after the file, because a
// provider such as MediaStore updates the recorded size of a document only
// when the client closes the ParcelFileDescriptor; a detached descriptor
// leaves the old size, and Qt then stops reading the document there.
struct ContentFile
{
    QFile file;
    QJniObject descriptor;

    ~ContentFile()
    {
        file.close();
        if (descriptor.isValid()) {
            descriptor.callMethod<void>("close", "()V");
            clearPendingJniException(QStringLiteral("closing an Android content URI"));
        }
    }
};

bool openFile(ContentFile &contentFile,
              const QString &path,
              QIODevice::OpenMode openMode,
              QString *outErrorMessage)
{
    QFile &file = contentFile.file;
    file.setFileName(path);
    if (!path.startsWith(QLatin1String("content://")) || isPathBelowTreeUri(path)) {
        if (file.open(openMode)) {
            return true;
        }
        if (outErrorMessage) {
            *outErrorMessage = QStringLiteral("failed to open file '%1': %2").arg(path).arg(file.errorString());
        }
        return false;
    }

    QJniObject resolver;
    QJniObject uri;
    if (!resolveContentUri(path, &resolver, &uri, outErrorMessage)) {
        return false;
    }

    const QJniObject javaMode = QJniObject::fromString(androidDescriptorMode(openMode));
    const QJniObject descriptor = resolver.callObjectMethod(
        "openFileDescriptor",
        "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;",
        uri.object<jobject>(),
        javaMode.object<jstring>());
    if (clearPendingJniException(QStringLiteral("opening an Android content URI")) || !descriptor.isValid()) {
        if (outErrorMessage) {
            *outErrorMessage = QStringLiteral("failed to open Android content URI '%1'").arg(path);
        }
        return false;
    }

    contentFile.descriptor = descriptor;
    const int fileDescriptor = descriptor.callMethod<jint>("getFd", "()I");
    if (clearPendingJniException(QStringLiteral("getting an Android content URI file descriptor"))
        || fileDescriptor < 0) {
        if (outErrorMessage) {
            *outErrorMessage = QStringLiteral("failed to acquire a file descriptor for Android content URI '%1'")
                                   .arg(path);
        }
        return false;
    }

    if (!file.open(fileDescriptor, openMode, QFileDevice::DontCloseHandle)) {
        if (outErrorMessage) {
            *outErrorMessage = QStringLiteral("failed to attach the file descriptor for Android content URI '%1': %2")
                                   .arg(path)
                                   .arg(file.errorString());
        }
        return false;
    }

    return true;
}

bool copyFileContents(const QString &inputPath,
                      const QString &outputPath,
                      QFile &inputFile,
                      QFile &outputFile,
                      QString *outErrorMessage)
{
    QByteArray buffer;
    buffer.resize(BUFSIZ);
    while (true) {
        qint64 read = inputFile.read(buffer.data(), BUFSIZ);
        if (read < 0) {
            if (outErrorMessage) {
                *outErrorMessage = QStringLiteral("failed to read from input file '%1': %2")
                                       .arg(inputPath)
                                       .arg(inputFile.errorString());
            }
            return false;
        } else if (read > 0) {
            qint64 written = outputFile.write(buffer, read);
            if (written < 0) {
                if (outErrorMessage) {
                    *outErrorMessage = QStringLiteral("failed to write %1 byte(s) to output file '%2': %3")
                                           .arg(read)
                                           .arg(outputPath)
                                           .arg(outputFile.errorString());
                }
                return false;
            } else if (written != read) {
                if (outErrorMessage) {
                    *outErrorMessage =
                        QStringLiteral("tried to write %1 byte(s) to output file '%2', but only wrote %3")
                            .arg(read)
                            .arg(outputPath)
                            .arg(written);
                }
                return false;
            }
        } else {
            if (outputFile.flush()) {
                if (outErrorMessage) {
                    outErrorMessage->clear();
                }
                return true;
            } else {
                if (outErrorMessage) {
                    *outErrorMessage = QStringLiteral("failed to flush output file '%1': %2")
                                           .arg(outputPath)
                                           .arg(outputFile.errorString());
                }
                return false;
            }
        }
    }
}
} // namespace

bool copyFile(const QString &inputPath, const QString &outputPath, QString *outErrorMessage)
{
    ContentFile input;
    if (!openFile(input, inputPath, QIODevice::ReadOnly, outErrorMessage)) {
        return false;
    }

    ContentFile output;
    if (!openFile(output, outputPath, QIODevice::WriteOnly | QIODevice::Truncate, outErrorMessage)) {
        return false;
    }

    return copyFileContents(inputPath, outputPath, input.file, output.file, outErrorMessage);
}

bool copyFileToTemporary(const QString &inputPath, QTemporaryFile &outputFile, QString *outErrorMessage)
{
    ContentFile input;
    if (!openFile(input, inputPath, QIODevice::ReadOnly, outErrorMessage)) {
        return false;
    }

    if (!outputFile.open()) {
        if (outErrorMessage) {
            *outErrorMessage = QStringLiteral("failed to open temporary output file: %1").arg(outputFile.errorString());
        }
        return false;
    }

    if (outErrorMessage) {
        outErrorMessage->clear();
    }
    return copyFileContents(inputPath, outputFile.fileName(), input.file, outputFile, outErrorMessage);
}


bool isEmptyDocument(const QString &uri)
{
    if (!uri.startsWith(QLatin1String("content://")) || isPathBelowTreeUri(uri)) {
        return false;
    }

    QJniObject resolver;
    QJniObject javaUri;
    if (!resolveContentUri(uri, &resolver, &javaUri, nullptr)) {
        return false;
    }

    const QJniObject javaMode = QJniObject::fromString(QStringLiteral("r"));
    const QJniObject descriptor = resolver.callObjectMethod(
        "openFileDescriptor",
        "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;",
        javaUri.object<jobject>(),
        javaMode.object<jstring>());
    if (clearPendingJniException(QStringLiteral("opening an Android content URI to measure it"))
        || !descriptor.isValid()) {
        return false;
    }

    // getStatSize reports -1 for a pipe, whose length is unknown, so only a
    // document that the provider reports as zero bytes counts as empty.
    const jlong size = descriptor.callMethod<jlong>("getStatSize", "()J");
    const bool sizeFailed = clearPendingJniException(QStringLiteral("measuring an Android content URI"));
    descriptor.callMethod<void>("close", "()V");
    clearPendingJniException(QStringLiteral("closing an Android content URI"));
    return !sizeFailed && size == 0;
}

bool removeDocument(const QString &uri)
{
    QJniObject resolver;
    QJniObject javaUri;
    if (!resolveContentUri(uri, &resolver, &javaUri, nullptr)) {
        return false;
    }

    const jboolean removed = QJniObject::callStaticMethod<jboolean>(
        "android/provider/DocumentsContract",
        "deleteDocument",
        "(Landroid/content/ContentResolver;Landroid/net/Uri;)Z",
        resolver.object<jobject>(),
        javaUri.object<jobject>());
    if (clearPendingJniException(QStringLiteral("deleting an Android document")) || !removed) {
        warnKrita << "Could not delete the Android document" << uri;
        return false;
    }
    return true;
}

} // namespace KisAndroidUtils
