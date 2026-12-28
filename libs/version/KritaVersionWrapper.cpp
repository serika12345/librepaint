/*
 *  SPDX-FileCopyrightText: 2015 Boudewijn Rempt <boud@valdyas.org>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "KritaVersionWrapper.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

#include <algorithm>

#if defined(Q_OS_DARWIN)
#include <CoreFoundation/CoreFoundation.h>
#elif defined(Q_OS_WIN)
#include <windows.h>

#include <vector>
#endif

#include <kritaversion.h>
#include <kritagitversion.h>
#include <QtGlobal>

QString KritaVersionWrapper::versionString(bool checkGit)
{
    QString kritaVersion = QStringLiteral(KRITA_VERSION_STRING);
    QString version = kritaVersion;

    if (checkGit) {
#ifdef KRITA_GIT_SHA1_STRING
        QString gitVersion = QStringLiteral(KRITA_GIT_SHA1_STRING);
        version = QStringLiteral("%1 (git %2)").arg(kritaVersion, gitVersion);
#endif
    }
    return version;
}

namespace
{
// A component of an application identifier that ends with "dev" marks the
// development channel, as in local.librepaint.macos.dev,
// io.github.serika12345.librepaint.dev.debug and the identifier
// local.librepaint.ipad.xcodedev of a development provisioning profile.
bool namesDevelopmentChannel(const QString &identifier)
{
    const QStringList components = identifier.split(QLatin1Char('.'));
    return std::any_of(components.begin(), components.end(), [](const QString &component) {
        return component.endsWith(QLatin1String("dev"));
    });
}

bool detectDevelopmentChannel()
{
#if defined(Q_OS_DARWIN)
    CFBundleRef bundle = CFBundleGetMainBundle();
    CFStringRef identifier = bundle ? CFBundleGetIdentifier(bundle) : nullptr;
    return identifier && namesDevelopmentChannel(QString::fromCFString(identifier));
#elif defined(Q_OS_ANDROID)
    // The process of an application is named after its package; a service in
    // a process of its own appends ":name".
    QFile commandLine(QStringLiteral("/proc/self/cmdline"));
    if (!commandLine.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray process = commandLine.readAll().split('\0').value(0);
    return namesDevelopmentChannel(QString::fromUtf8(process.split(':').value(0)));
#else
#if defined(Q_OS_WIN)
    std::vector<wchar_t> buffer(32768);
    const DWORD size = GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size()));
    const QString executable = QString::fromWCharArray(buffer.data(), int(size));
#else
    const QString executable = QFileInfo(QStringLiteral("/proc/self/exe")).canonicalFilePath();
#endif
    // The development installation and the build tree hold this marker
    // beside the data of the program.
    return !executable.isEmpty()
        && QFileInfo::exists(QFileInfo(executable).dir().filePath(
            QStringLiteral("../share/librepaint/development-channel")));
#endif
}
}

bool KritaVersionWrapper::isDevelopersBuild()
{
    static const bool development = detectDevelopmentChannel();
    return development;
}
