/*
* SPDX-FileCopyrightText: 1999 Matthias Elter <me@kde.org>
* SPDX-FileCopyrightText: 2002 Patrick Julien <freak@codepimps.org>
* SPDX-FileCopyrightText: 2015 Boudewijn Rempt <boud@valdyas.org>
*
*  SPDX-License-Identifier: GPL-2.0-or-later
*
*  This program is distributed in the hope that it will be useful,
*  but WITHOUT ANY WARRANTY; without even the implied warranty of
*  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*  GNU General Public License for more details.
*
*  You should have received a copy of the GNU General Public License
*  along with this program; if not, write to the Free Software
*  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
*/

#include <KisLatencyProbe.h>
#include <KisBuildChannel.h>
#include <KConfig>
#include <KisL1Switches.h>
#include <KLocalizedTranslator>
#include <klocalizedstring.h>
#include <QByteArray>
#include <QDate>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QLocale>
#include <QMessageBox>
#include <QOperatingSystemVersion>
#include <QPixmap>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QThread>
#include <QTranslator>
#include <QUrl>
#include <QImageReader>

#include <kaboutdata.h>

#include <application/ui/orchestration/KisApplication.h>
#include <application/ui/workspace/KisMainWindow.h>
#include <KisSupportedArchitectures.h>
#include <KisUsageLogger.h>
#include <KoConfig.h>
#include <KoResourcePaths.h>
#include <application/kis_config.h>
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
#include <input/ui/kis_input_profile_manager.h>
#endif
#include <kis_debug.h>
#include <KisQpaPlatformChoice.h>
#include <kis_image_config.h>
#include <kritaversion.h>
#include <opengl/kis_opengl.h>
#include <opengl/KisOpenGLStartupCheck.h>

#include "application/ui/orchestration/KisApplicationArguments.h"
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <utils/KisAppimageThumbnails.h>
#endif
#include "document/KisDocument.h"
#include "application/ui/orchestration/KisPart.h"
#include "theme/KisUiFont.h"
#include "application/ui/orchestration/KisQtWidgetsTweaker.h"
#include "application/ui/workspace/kis_splash_screen.h"
#include "KisOverlayDiag.h"

#ifdef Q_OS_WIN
#include "KisWindowsPointerEventFilter.h"
#include "KisWindowsPointerTimes.h"
#include "wintab/KisWintabPacketPeeker.h"
#include <dialogs/KisDlgCustomTabletResolution.h>
#endif

#ifdef Q_OS_IOS
#include <QAction>
#include <QList>
#include <QMetaObject>
#include <QPointF>
#include <QPointer>
#include <QTimer>
#include <QWindow>
#include <KoToolManager.h>
#include <application/ui/workspace/KisView.h>
#include <application/ui/workspace/KisViewManager.h>
#include <input/ui/kis_input_manager.h>
#include <input/ui/kis_tool_proxy.h>
#include <kactioncollection.h>
#include <kis_canvas2.h>
#include <kis_config_notifier.h>
#include <resources/kis_popup_palette.h>

#include <optional>

#include "KisIOSCaptureHeartbeat.h"
#include "KisIOSLifecycleHandler.h"
#include "KisIOSMemoryWarningHandler.h"
#include "KisIOSPencilInteraction.h"
#include "KisIOSEditingGestures.h"
#include "KisIOSPredictedTouches.h"
#endif

#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <KisAndroidCrashHandler.h>
#include <KisAndroidUtils.h>
#endif

#if defined Q_OS_WIN
#include <QtGui/private/qguiapplication_p.h>
#include <QtGui/qpa/qplatformintegration.h>
#include <windows.h>
#include <winuser.h>
#include "config-high-dpi-scale-factor-rounding-policy.h"
#include "config-set-has-border-in-full-screen-default.h"
#ifdef HAVE_SET_HAS_BORDER_IN_FULL_SCREEN_DEFAULT
#include <QtPlatformHeaders/QWindowsWindowFunctions>
#endif
#include <QLibrary>
#endif

#ifdef Q_OS_MACOS
#include "libs/macosutils/KisMacosEntitlements.h"
#include "libs/macosutils/KisMacosSystemProber.h"
#endif

#ifdef Q_OS_HAIKU
#include <unistd.h>
#include <sys/types.h>
#include <signal.h>
#endif

#if defined HAVE_KCRASH
#include <kcrash.h>
#elif defined USE_DRMINGW
namespace
{
template<typename T, typename U>
inline T cast_to_function(U v) noexcept
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return reinterpret_cast<T>(reinterpret_cast<void *>(v));
}

void tryInitDrMingw()
{
    const QString pathStr = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("exchndl.dll");

    QLibrary hMod(pathStr);
    if (!hMod.load()) {
        return;
    }

    using ExcHndlSetLogFileNameA_type = BOOL(APIENTRY *)(const char *);

    // No need to call ExcHndlInit since the crash handler is installed on DllMain
    const auto myExcHndlSetLogFileNameA = cast_to_function<ExcHndlSetLogFileNameA_type>(hMod.resolve("ExcHndlSetLogFileNameA"));
    if (!myExcHndlSetLogFileNameA) {
        return;
    }

    // Set the log file path to %LocalAppData%\librepaintcrash.log
    const QString logFile = QDir(KisBuildChannel::configLocation()).absoluteFilePath("librepaintcrash.log");
    const QByteArray logFilePath = QDir::toNativeSeparators(logFile).toLocal8Bit();
    myExcHndlSetLogFileNameA(logFilePath.data());
}
} // namespace
#endif

namespace
{

void installTranslators(KisApplication &app);

// The top of a CMake build tree holds CMakeCache.txt and an installation does
// not, so the executable finds out at run time whether it runs from a build
// tree. The build path then stays out of the program, and the incremental build
// and the packages compile the same main.cc.
bool runsFromBuildTree(const QString &applicationDir)
{
    QDir directory(applicationDir);
    do {
        if (QFileInfo::exists(directory.filePath(QStringLiteral("CMakeCache.txt")))) {
            return true;
        }
    } while (directory.cdUp());
    return false;
}

#ifdef Q_OS_IOS
void persistKisIOSCanvasSuccessMarker()
{
    // Keep the same successful-canvas marker used by Android. This lets the
    // normal startup path distinguish a suspended app from a prior GL failure.
    const QString configPath = KisBuildChannel::configLocation();
    if (!configPath.isEmpty()) {
        QSettings displayConfig(configPath + QStringLiteral("/librepaintdisplayrc"), QSettings::IniFormat);
        displayConfig.setValue("canvasState", "OPENGL_SUCCESS");
        displayConfig.sync();
    }
}

class KisIOSRecoverySaveCoordinator
{
public:
    void start()
    {
        cancelPendingWork();
        ++m_generation;
        m_allSuccessful = true;

        if (KisPart::exists()) {
            m_documents = KisPart::instance()->documents();
        }

        qInfo() << "iPadOS recovery checkpoint queued for" << m_documents.size() << "documents";
        KisUsageLogger::log(
            QString("iPadOS recovery checkpoint queued for %1 document(s)")
                .arg(m_documents.size()));

        const quint64 generation = m_generation;
        QTimer::singleShot(0, qApp, [this, generation] {
            if (generation == m_generation) {
                processNextDocument();
            }
        });
    }

    void expire()
    {
        if (!m_documents.isEmpty() || m_currentDocument) {
            qWarning() << "iPadOS recovery checkpoint expired before all documents completed";
            KisUsageLogger::log("iPadOS recovery checkpoint expired before all documents completed");
        }
        cancelPendingWork();
        ++m_generation;
    }

private:
    void processNextDocument()
    {
        while (!m_documents.isEmpty()) {
            m_currentDocument = m_documents.takeFirst();
            if (!m_currentDocument) {
                continue;
            }

            const quint64 generation = m_generation;
            const quint64 documentToken = ++m_documentToken;
            KisDocument *document = m_currentDocument.data();

            m_finishedConnection = QObject::connect(
                document,
                &KisDocument::sigRecoveryAutoSaveFinished,
                qApp,
                [this, generation, documentToken](const QString &filePath, bool success) {
                    if (generation != m_generation || documentToken != m_documentToken) {
                        return;
                    }

                    qInfo() << "iPadOS recovery checkpoint document finished:"
                            << filePath << "success:" << success;
                    KisUsageLogger::log(
                        QString("iPadOS recovery checkpoint document finished: %1; success: %2")
                            .arg(filePath, success ? QStringLiteral("true") : QStringLiteral("false")));
                    m_allSuccessful = m_allSuccessful && success;
                    finishCurrentDocument();
                    processNextDocumentLater(generation);
                });

            m_destroyedConnection = QObject::connect(
                document,
                &QObject::destroyed,
                qApp,
                [this, generation, documentToken] {
                    if (generation != m_generation || documentToken != m_documentToken) {
                        return;
                    }

                    qWarning() << "Document closed while writing the iPadOS recovery checkpoint";
                    m_allSuccessful = false;
                    finishCurrentDocument();
                    processNextDocumentLater(generation);
                });

            const KisDocument::RecoveryAutoSaveStartResult result =
                document->requestRecoveryAutoSave();

            if (result == KisDocument::RecoveryAutoSaveStartResult::Started
                || result == KisDocument::RecoveryAutoSaveStartResult::AlreadySaving) {
                return;
            }

            finishCurrentDocument();

            if (result == KisDocument::RecoveryAutoSaveStartResult::Failed) {
                qWarning() << "Could not start the iPadOS recovery checkpoint for a document";
                m_allSuccessful = false;
            }
        }

        qInfo() << "iPadOS recovery checkpoint completed; success:" << m_allSuccessful;
        KisUsageLogger::log(
            QString("iPadOS recovery checkpoint completed; success: %1")
                .arg(m_allSuccessful ? QStringLiteral("true") : QStringLiteral("false")));
        finishKisIOSBackgroundTask();
    }

    void processNextDocumentLater(quint64 generation)
    {
        QTimer::singleShot(0, qApp, [this, generation] {
            if (generation == m_generation) {
                processNextDocument();
            }
        });
    }

    void finishCurrentDocument()
    {
        QObject::disconnect(m_finishedConnection);
        QObject::disconnect(m_destroyedConnection);
        m_finishedConnection = {};
        m_destroyedConnection = {};
        m_currentDocument.clear();
    }

    void cancelPendingWork()
    {
        finishCurrentDocument();
        m_documents.clear();
    }

    quint64 m_generation {0};
    quint64 m_documentToken {0};
    bool m_allSuccessful {true};
    QList<QPointer<KisDocument>> m_documents;
    QPointer<KisDocument> m_currentDocument;
    QMetaObject::Connection m_finishedConnection;
    QMetaObject::Connection m_destroyedConnection;
};

KisIOSRecoverySaveCoordinator s_iosRecoverySaveCoordinator;

void handleKisIOSLifecycleTransition(KisIOSLifecycleEvent event)
{
    const char *eventName = "unknown";
    switch (event) {
    case KisIOSLifecycleEvent::WillResignActive:
        eventName = "will-resign-active";
        break;
    case KisIOSLifecycleEvent::DidEnterBackground:
        eventName = "did-enter-background";
        break;
    case KisIOSLifecycleEvent::WillEnterForeground:
        eventName = "will-enter-foreground";
        break;
    case KisIOSLifecycleEvent::DidBecomeActive:
        eventName = "did-become-active";
        break;
    case KisIOSLifecycleEvent::BackgroundTaskExpired:
        eventName = "background-task-expired";
        break;
    }
    KisUsageLogger::log(QString("iPadOS lifecycle: %1").arg(QString::fromLatin1(eventName)));

    switch (event) {
    case KisIOSLifecycleEvent::WillResignActive:
        persistKisIOSCanvasSuccessMarker();
        break;
    case KisIOSLifecycleEvent::DidEnterBackground:
        s_iosRecoverySaveCoordinator.start();
        break;
    case KisIOSLifecycleEvent::WillEnterForeground:
        break;
    case KisIOSLifecycleEvent::DidBecomeActive:
        break;
    case KisIOSLifecycleEvent::BackgroundTaskExpired:
        s_iosRecoverySaveCoordinator.expire();
        break;
    }
}

// Opens the palette as KisPopupWidgetAction does, so that a press outside
// closes it, and opens it for every tool.
void toggleKisIOSPopupPalette(KisMainWindow *mainWindow, std::optional<QPointF> globalPosition)
{
    KisView *view = mainWindow->activeView();
    KisCanvas2 *canvas = view ? view->canvasBase() : nullptr;
    KisPopupPalette *palette = canvas ? canvas->popupPalette() : nullptr;
    if (!palette) {
        return;
    }
    if (palette->onScreen()) {
        palette->dismiss();
        return;
    }

    // The palette keeps itself inside the canvas.
    const QWidget *canvasWidget = canvas->canvasWidget();
    const QPoint position = globalPosition
        ? canvasWidget->mapFromGlobal(globalPosition->toPoint())
        : canvasWidget->rect().center();
    mainWindow->viewManager()->inputManager()->registerPopupWidget(palette);
    palette->popup(position);
}

void handleKisIOSPencilAction(KisIOSPencilAction pencilAction, std::optional<QPointF> globalPosition)
{
    KisMainWindow *mainWindow = KisPart::instance()->currentMainwindow();
    if (!mainWindow) {
        return;
    }

    // A grip on the barrel can squeeze or tap the pen while it draws. QAction
    // does not pass the event filter that blocks the brush controls during a
    // stroke, so drop the gesture unless the tool hovers (KisTool::HOVER_MODE).
    // The mode is negative for a tool that is not a KisTool.
    const KisToolProxy *toolProxy = mainWindow->viewManager()->inputManager()->toolProxy();
    if (toolProxy && toolProxy->activeToolMode() > 0) {
        return;
    }

    // The gesture proves that the Pencil is active even when it has not
    // touched the screen yet. Establish the same device that Qt iOS uses for
    // tablet events so the first mouse-to-Pencil transition does not overwrite
    // the preset selected by this gesture.
    KoToolManager *toolManager = KoToolManager::instance();
    if (toolManager->currentInputDevice().isMouse()) {
        toolManager->switchInputDeviceRequested(KoInputDevice::stylus());
    }

    QString actionName;
    switch (pencilAction) {
    case KisIOSPencilAction::None:
        return;
    case KisIOSPencilAction::TogglePopupPalette:
        toggleKisIOSPopupPalette(mainWindow, globalPosition);
        return;
    case KisIOSPencilAction::ToggleBrushEditor:
        actionName = QStringLiteral("show_brush_editor");
        break;
    case KisIOSPencilAction::SwitchPrevious:
        actionName = QStringLiteral("previous_preset");
        break;
    case KisIOSPencilAction::SwitchEraser: {
        // The gesture erases with the brush in use. When the eraser brush is in
        // use, the gesture returns to the paint brush instead.
        const QAction *eraserPreset =
            mainWindow->actionCollection()->action(QStringLiteral("eraser_preset_action"));
        actionName = eraserPreset && eraserPreset->isChecked()
            ? QStringLiteral("eraser_preset_action")
            : QStringLiteral("erase_action");
        break;
    }
    }

    QAction *action = mainWindow->actionCollection()->action(actionName);
    if (!action || !action->isEnabled()) {
        qWarning() << "Apple Pencil action is unavailable:" << actionName;
        return;
    }

    action->trigger();
    qInfo() << "Apple Pencil triggered:" << actionName;
}
#endif

} // namespace

#ifdef Q_OS_WIN
namespace
{
using pSetDisplayAutoRotationPreferences_t = decltype(&SetDisplayAutoRotationPreferences);

void resetRotation()
{
    QLibrary user32Lib("user32");
    if (!user32Lib.load()) {
        qWarning() << "Failed to load user32.dll! This really should not happen.";
        return;
    }
    auto pSetDisplayAutoRotationPreferences = cast_to_function<pSetDisplayAutoRotationPreferences_t>(user32Lib.resolve("SetDisplayAutoRotationPreferences"));
    if (!pSetDisplayAutoRotationPreferences) {
        dbgKrita << "Failed to load function SetDisplayAutoRotationPreferences";
        return;
    }
    bool result = pSetDisplayAutoRotationPreferences(ORIENTATION_PREFERENCE_NONE);
    dbgKrita << "SetDisplayAutoRotationPreferences(ORIENTATION_PREFERENCE_NONE) returned" << result;
}
} // namespace
#endif

#ifdef Q_OS_ANDROID
extern "C" JNIEXPORT void JNICALL
Java_org_krita_android_JNIWrappers_saveState(JNIEnv* /*env*/,
                                             jobject /*obj*/,
                                             jint    /*n*/)
{
    if (!KisPart::exists()) return;

    KisPart *kisPart = KisPart::instance();
    QList<QPointer<KisDocument>> list = kisPart->documents();
    for (QPointer<KisDocument> &doc: list)
    {
        doc->autoSaveOnPause();
    }

    const QString configPath = KisBuildChannel::configLocation();
    QSettings kritarc(configPath + QStringLiteral("/librepaintdisplayrc"), QSettings::IniFormat);
    kritarc.setValue("canvasState", "OPENGL_SUCCESS");
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_krita_android_JNIWrappers_hasMainWindowLoaded(JNIEnv * /*env*/,
                                                       jobject /*obj*/,
                                                       jint /*n*/)
{
    if (!KisPart::exists()) {
        return false;
    }

    KisMainWindow *mainWindow = KisPart::instance()->currentMainwindow();
    return (bool)mainWindow;
}

extern "C" JNIEXPORT void JNICALL
Java_org_krita_android_JNIWrappers_openFileFromIntent(JNIEnv* /*env*/,
                                                      jobject /*obj*/,
                                                      jstring str)
{
    QJniObject jUri(str);
    if (jUri.isValid()) {
        QString uri = jUri.toString();
        // Intents can carry a file URL, which QFile would read as a literal
        // path. The manifest declares the file scheme, so open its local path.
        const QUrl url(uri);
        if (url.isLocalFile()) {
            uri = url.toLocalFile();
        }
        QMetaObject::invokeMethod(KisApplication::instance(), "fileOpenRequested",
                                  Qt::QueuedConnection, Q_ARG(QString, uri));
    }
}

#define MAIN_EXPORT __attribute__ ((visibility ("default")))
#define MAIN_FN main
#elif defined Q_OS_WIN
#define MAIN_EXPORT __declspec(dllexport)
#define MAIN_FN krita_main
#else
#define MAIN_EXPORT
#define MAIN_FN main
#endif

extern "C" MAIN_EXPORT int MAIN_FN(int argc, char **argv)
{
#ifdef Q_OS_ANDROID
    KisAndroidUtils::performInitialSetup();
#endif

    // The per-user directories follow the application name, and the files of
    // 1.0.3 have to reach the current names before anything reads them.
    QCoreApplication::setApplicationName(KisBuildChannel::applicationName());
    KisBuildChannel::migrateLegacyLocations();

#ifdef Q_OS_WIN
    // A measurement launch redirects stderr to app.err. Without a console,
    // Qt's default handler sends every message to the debugger instead, so
    // the renderer choice and the first frame check would not reach app.err.
    // Only measurement runs change the destination.
    if (qEnvironmentVariableIsSet("LIBREPAINT_LATENCY_LOG") &&
        !qEnvironmentVariableIsSet("QT_FORCE_STDERR_LOGGING")) {
        qputenv("QT_FORCE_STDERR_LOGGING", "1");
    }
#endif

#ifdef Q_OS_WIN
    // Fix QCommandLineParser help output with UTF-8 codepage:
    if (GetACP() == CP_UTF8) {
        SetConsoleOutputCP(CP_UTF8);
    }
#endif

    bool runningInKDE = !qgetenv("KDE_FULL_SESSION").isEmpty();

#if defined HAVE_X11
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", kisDefaultQpaPlatform(qgetenv("XDG_SESSION_TYPE"),
                                                         qgetenv("WAYLAND_DISPLAY")));
    }
#elif defined Q_OS_WIN
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "windows:darkmode=1");
    }
#endif

    // Workaround a bug in QNetworkManager
    qputenv("QT_BEARER_POLL_TIMEOUT", QByteArray::number(-1));

    // A per-user unique string, without /, because QLocalServer cannot use names with a / in it
    QString key = "Krita5" + KisBuildChannel::identitySuffix() + QStandardPaths::writableLocation(QStandardPaths::HomeLocation).replace("/", "_");
    key = key.replace(":", "_").replace("\\","_");

    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts, true);

    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings, true);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    //Does nothing on Qt6.
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps, true);
#endif
    QCoreApplication::setAttribute(Qt::AA_DisableShaderDiskCache, true);

    // In Qt6, QImageReader has an allocation limit to prevent large memory allocations.
    // However in Qt5 this doesn't exist, and can easily trigger in KisFileIconCreator while creating icons on large thumbnails.
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QImageReader::setAllocationLimit(0);
#endif

#if defined(Q_OS_WIN) && defined(HAVE_HIGH_DPI_SCALE_FACTOR_ROUNDING_POLICY)
    // This rounding policy depends on a series of patches to Qt related to
    // https://bugreports.qt.io/browse/QTBUG-53022. These patches are applied
    // in ext_qt for WIndows (patches 0031-0036).
    //
    // The rounding policy can be set externally by setting the environment
    // variable `QT_SCALE_FACTOR_ROUNDING_POLICY` to one of the following:
    //   Round:            Round up for .5 and above.
    //   Ceil:             Always round up.
    //   Floor:            Always round down.
    //   RoundPreferFloor: Round up for .75 and above.
    //   PassThrough:      Don't round.
    //
    // The default is set to RoundPreferFloor for better behaviour than before,
    // but can be overridden by the above environment variable.
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::RoundPreferFloor);
#endif

#ifdef Q_OS_ANDROID
    KisAndroidCrashHandler::handler_init();

    const QByteArray fontConfigPath =
        QFile::encodeName(KoResourcePaths::getApplicationRoot()) + "/share/etc/fonts/";
    qputenv("FONTCONFIG_PATH", fontConfigPath);
    qputenv("XDG_CACHE_HOME",
            QFile::encodeName(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)));
#endif

/**
 * MLT installation notes.
 *
 * On Linux and Android MLT is installed into a versioned
 * location, i.e. 'mlt-7'. On Windows and MacOS into a non-versioned
 * one, i.e. 'mlt'.
 *
 * On Windows and MacOS MLT uses detects all the paths via the relative
 * path against the currently running executable, so we don't have to
 * configure anything special for these platforms.
 *
 * On Linux and Android MLT does not have such detection, so we should
 * configure environment variables manually and instruct MLT where to
 * look for plugins, profiles and presets. Otherwise MLT will look for
 * plugins from the **build environment** location.
 */
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    // APPIMAGE SOUND ADDITIONS
    // MLT needs a few environment variables set to properly function in an appimage context.
    // The following code should be configured to **only** run when we detect that Krita is being
    // run within an appimage. Checking for the presence of an APPDIR path env variable seems to be
    // enough to filter out this step for non-appimage krita builds.
    const bool isInAppimage = qEnvironmentVariableIsSet("APPIMAGE");
    if (isInAppimage) {
        QString appimageMountDir = qgetenv("APPDIR");

        {   // MLT
            //Plugins Path is where mlt should expect to find its plugin libraries.
            const QString mltLibs = "/usr/lib/mlt-7";
            const QString mltData = "/usr/share/mlt-7";

            qputenv("MLT_ROOT_DIR", (appimageMountDir + "/usr").toUtf8());
            qputenv("MLT_REPOSITORY", (appimageMountDir + mltLibs).toUtf8());
            qputenv("MLT_DATA", (appimageMountDir + mltData).toUtf8());
            qputenv("MLT_PROFILES_PATH", (appimageMountDir + mltData + "/profiles").toUtf8());
            qputenv("MLT_PRESETS_PATH", (appimageMountDir + mltData + "/presets").toUtf8());
        }

        {
            /**
             * Since we package our own fontconfig into AppImage we should explicitly add
             * system configuration file into the search list. Otherwise it will not be found.
             *
             * Please note that FONTCONFIG_PATH should be set **before** we create our first
             * instance of QApplication for openGL probing, because it will make fontconfig
             * to be loaded before this environment variable set.
             */
            if (qgetenv("FONTCONFIG_PATH").isEmpty()) {
                const QString defaultFontsConfig = "/etc/fonts/fonts.conf";
                const QFileInfo info(defaultFontsConfig);
                if (info.exists()) {
                    qputenv("FONTCONFIG_PATH", QFile::encodeName(QDir::toNativeSeparators(info.absolutePath())));
                }
            }
        }
    }
#endif

    const QDir configPath(KisBuildChannel::configLocation());
    QSettings kritarc(configPath.absoluteFilePath("librepaintdisplayrc"), QSettings::IniFormat);
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // Checked before anything writes the configuration of this run.
    const bool isNewInstallation = !QFile::exists(configPath.absoluteFilePath("librepaintrc"));
#endif

    // KFI18N is broken on Android. See kswitchlanguagedialog_p.cpp for details.
    // If/when removing this, also remove the matching logic from there!
#ifdef Q_OS_ANDROID
    static constexpr bool ALLOW_FALLBACK_LANGUAGES = false;
#else
    static constexpr bool ALLOW_FALLBACK_LANGUAGES = true;
#endif

    QString root;
    QString language;
    {
        // Create a temporary application to get the root
        QCoreApplication app(argc, argv);
        Q_UNUSED(app);
        root = KoResourcePaths::getApplicationRoot();
        QSettings languageoverride(configPath.absoluteFilePath("klanguageoverridesrc"), QSettings::IniFormat);
        languageoverride.beginGroup("Language");
        language = languageoverride.value(qAppName(), "").toString();
    }

    bool enableOpenGLDebug = false;
    bool openGLDebugSynchronous = false;
    bool logUsage = true;
    {
        bool enableHighDpiScaling = kritarc.value("EnableHiDPI", true).toBool() || !qgetenv("KRITA_HIDPI").isEmpty();
        // The AA_(Enable|Disable)HighDpiScaling attributes no longer have an
        // effect on Qt6, high-DPI scaling is always enabled. To "disable" it,
        // we need to use an environment variable instead, but we'll only do
        // that if the user doesn't have it set yet to avoid clobberage.
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        if (!enableHighDpiScaling && !qEnvironmentVariableIsSet("QT_ENABLE_HIGHDPI_SCALING")) {
            qputenv("QT_ENABLE_HIGHDPI_SCALING", "0");
        }
#else
        if (enableHighDpiScaling) {
            QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
        }
#endif
#if defined(Q_OS_WIN) && defined(HAVE_HIGH_DPI_SCALE_FACTOR_ROUNDING_POLICY)
        if (kritarc.value("EnableHiDPIFractionalScaling", false).toBool()) {
            QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        }
#endif

#ifdef HAVE_X11
    if (!qEnvironmentVariableIsSet("QT_XCB_GL_INTEGRATION")) {
        if (KisConfig::preferXcbEglProvider(&kritarc)) {
            qputenv("QT_XCB_GL_INTEGRATION", "xcb_egl");
        }
    }
#endif

if (!qEnvironmentVariableIsEmpty("KRITA_OPENGL_DEBUG")) {
            enableOpenGLDebug = true;
        } else {
            enableOpenGLDebug = kritarc.value("EnableOpenGLDebug", false).toBool();
        }
        if (enableOpenGLDebug && (qgetenv("KRITA_OPENGL_DEBUG") == "sync" || kritarc.value("OpenGLDebugSynchronous", false).toBool())) {
            openGLDebugSynchronous = true;
        }

        KisConfig::RootSurfaceFormat rootSurfaceFormat = KisConfig::rootSurfaceFormat(&kritarc);
        KisOpenGL::OpenGLRenderer preferredRenderer = KisOpenGL::RendererAuto;

        logUsage = kritarc.value("LogUsage", true).toBool();

#ifdef Q_OS_WIN
        const QString preferredRendererString =
            kritarc.value("OpenGLRenderer", KisOpenGL::defaultRendererConfig()).toString();
#else
        const QString preferredRendererString = kritarc.value("OpenGLRenderer", "auto").toString();
#endif
        preferredRenderer = KisOpenGL::convertConfigToOpenGLRenderer(preferredRendererString);

        // H7 (no ANGLE): run the same build with the desktop OpenGL path.
        // LIBREPAINT_L1_OPENGL_RENDERER is for the L1 measurements only;
        // KisL1Switches.h owns the removal condition.
        const QString l1Renderer = KisL1Switches::openGLRenderer();
        if (l1Renderer == QStringLiteral("desktop")) {
            preferredRenderer = KisOpenGL::RendererDesktopGL;
        } else if (l1Renderer == QStringLiteral("angle")) {
            preferredRenderer = KisOpenGL::RendererOpenGLES;
        } else if (l1Renderer == QStringLiteral("auto")) {
            preferredRenderer = KisOpenGL::RendererAuto;
        }

        // An explicit renderer (desktop, angle, software or none, from
        // librepaintdisplayrc or the L1 switch) ignores the failure marks of the
        // first frame check, so the user can always return to a renderer that
        // was skipped automatically. "auto" and an absent setting follow the
        // marks, so the automatic return also works where librepaintdisplayrc
        // stores "auto" (as the Surface does).
        const bool userForcedRenderer =
            KisOpenGLStartupCheck::isUserForcedRenderer(preferredRendererString,
                                                        kritarc.contains(QStringLiteral("OpenGLRenderer")),
                                                        l1Renderer);

        const KisConfig::CanvasSurfaceBitDepthMode bitDepthMode =
            KisConfig::canvasSurfaceBitDepthMode(&kritarc);

        KisOpenGL::RendererConfig config =
            KisOpenGL::selectSurfaceConfig(preferredRenderer, rootSurfaceFormat, bitDepthMode, enableOpenGLDebug, userForcedRenderer);

        // H3 (vertical sync): LIBREPAINT_L1_SWAP_INTERVAL=0 or 1 overrides the
        // surface setting. -1 (unset) keeps the normal value. This switch is
        // for the L1 measurements only; KisL1Switches.h owns the removal
        // condition.
        const int l1SwapInterval = KisL1Switches::swapInterval();
        if (l1SwapInterval >= 0) {
            config.format.setSwapInterval(l1SwapInterval);
        }

        KisOpenGL::setDefaultSurfaceConfig(config);
        KisOpenGL::setDebugSynchronous(openGLDebugSynchronous);

#if defined Q_OS_WIN || defined Q_OS_MACOS
    qputenv("QT_WIDGETS_RHI", "1");
    qputenv("QT_WIDGETS_RHI_BACKEND", "opengl");
    qputenv("QSG_RHI_BACKEND", "opengl");
#endif

#if defined Q_OS_WIN
    /**
     * Official Qt 6.11.3 does not read QT_DISABLE_ACCESSIBILITY (the switch
     * came from the fork patch 9dc7c77358). Keep the setting at startup only:
     * it still applies to fork builds, and the environment value is left for
     * the user. Do not add a runtime toggle, because changing accessibility
     * after QApplication exists has no public Qt API.
     */
    if (!qEnvironmentVariableIsSet("QT_DISABLE_ACCESSIBILITY")) {
        if (kritarc.value("DisableAccessibilityInQt", false).toBool()) {
            qInfo() << "INFO: activating QT_DISABLE_ACCESSIBILITY via librepaintdisplayrc...";
            qputenv("QT_DISABLE_ACCESSIBILITY", "1");
        }
    } else {
        if (qEnvironmentVariableIntValue("QT_DISABLE_ACCESSIBILITY")) {
            qInfo() << "INFO: QT_DISABLE_ACCESSIBILITY is activated via environment...";
        }
    }
#endif

#ifdef Q_OS_WIN
        // HACK: https://bugs.kde.org/show_bug.cgi?id=390651
        resetRotation();
#endif
    }

    if (logUsage) {
        KisUsageLogger::initialize();
    }


#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    {
        QByteArray originalXdgDataDirs = qgetenv("XDG_DATA_DIRS");
        if (originalXdgDataDirs.isEmpty()) {
            // We don't want to completely override the default
            originalXdgDataDirs = "/usr/local/share/:/usr/share/";
        }

        // NOTE: This line helps also fontconfig have a user-accessible location on Android (see the commit).
        qputenv("XDG_DATA_DIRS", QString(QFile::encodeName(root + "share") + ":" + originalXdgDataDirs).toUtf8());
    }
#elif defined(Q_OS_HAIKU)
	qputenv("KRITA_PLUGIN_PATH", QString(QFile::encodeName(root + "lib")).toUtf8());
    qputenv("XDG_DATA_DIRS", QString(QFile::encodeName(root + "share") + ":" + qgetenv("XDG_DATA_DIRS")).toUtf8());
#else
    qputenv("XDG_DATA_DIRS", QFile::encodeName(QDir(root + "share").absolutePath()));
#endif

    dbgKrita << "Setting XDG_DATA_DIRS" << qgetenv("XDG_DATA_DIRS");

#ifdef Q_OS_IOS
    // iPadOS has no Fontconfig configuration. The text tool finds the system
    // fonts through the one in the application and keeps their index in the
    // cache directory of the application.
    qputenv("FONTCONFIG_PATH", QFile::encodeName(root + "share/etc/fonts"));
    qputenv("XDG_CACHE_HOME", QFile::encodeName(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)));
#endif

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0) || defined Q_OS_WIN || defined Q_OS_MACOS || defined Q_OS_ANDROID || defined Q_OS_IOS
    /**
     * In Qt5 version of Krita we used to patch ki18n to look for translations
     * in QStandardPaths::AppLocalDataLocation and then manually move them
     * into this location in the AppImage creation script. It meant that
     * translations wouldn't work for undeployed builds, e.g. the one in
     * the docker, where the translations were automatically installed
     * into the default location, i.e. krita.appdir/usr/share/locale.
     *
     * In Qt6 we dropped this patch over ki18n and it now searches
     * translations in the correct location, i.e.
     * in QStandardPaths::GenericDataLocation.
     *
     * On MacOS and Windows we should still be able to fetch translations
     * without deploying the entire package
     *
     * On Android ki18n looks in assets:/share/locale, while the package
     * extracts its catalogs to share/locale in the files directory. On iOS
     * they are in the application bundle.
     *
     * ki18n looks the directory up once, at the first translated string, so
     * register it before anything can ask for one.
     */
    KLocalizedString::addDomainLocaleDir("krita", QDir(root + "share/locale").absolutePath());
#endif

    // Now that the paths are set, set the language. First check the override from the language
    // selection dialog.

    dbgLocale << "Override language:" << language;
    bool rightToLeft = false;
    if (!language.isEmpty()) {
        QStringList languageList = language.split(QStringLiteral(":"));
        const QString &firstLanguage = languageList.constFirst();
        if (ALLOW_FALLBACK_LANGUAGES) {
            KLocalizedString::setLanguages(languageList);
        } else {
            KLocalizedString::setLanguages(QStringList() << firstLanguage);
        }

        // And override Qt's locale, too
        QLocale locale(firstLanguage);
        QLocale::setDefault(locale);
#ifdef Q_OS_MAC
        // prevents python >=3.7 nl_langinfo(CODESET) fail bug 417312.
        qputenv("LANG", (locale.name() + ".UTF-8").toLocal8Bit());
#else
        qputenv("LANG", locale.name().toLocal8Bit());
#endif

        const QStringList rtlLanguages = QStringList()
                << "ar" << "dv" << "he" << "ha" << "ku" << "fa" << "ps" << "ur" << "yi";

        if (rtlLanguages.contains(firstLanguage)) {
            rightToLeft = true;
        }
    }
    else {
        dbgLocale << "Qt UI languages:" << QLocale::system().uiLanguages() << qgetenv("LANG");

        // And if there isn't one, check the one set by the system.
        QLocale locale = QLocale::system();

#ifdef Q_OS_ANDROID
        // QLocale::uiLanguages() fails on Android, so if the fallback locale is being
        // used we, try to fetch the device's default locale.
        if (locale.name() == QLocale::c().name()) {
            QJniObject localeJniObj = QJniObject::callStaticObjectMethod(
                "java/util/Locale", "getDefault", "()Ljava/util/Locale;");

            if (localeJniObj.isValid()) {
                QJniObject tag = localeJniObj.callObjectMethod("toLanguageTag", "()Ljava/lang/String;");
                if (tag.isValid()) {
                    locale = QLocale(tag.toString());
                }
            }
        }
#endif
        if (locale.name() != QStringLiteral("en")) {
            QStringList uiLanguages = locale.uiLanguages();
            for (QString &uiLanguage : uiLanguages) {

                // This list of language codes that can have a specifier should
                // be extended whenever we have translations that need it; right
                // now, only en, pt, zh are in this situation.

                if (uiLanguage.startsWith("en") || uiLanguage.startsWith("pt")) {
                    uiLanguage.replace(QChar('-'), QChar('_'));
                }
                else if (uiLanguage.startsWith("zh-Hant") || uiLanguage.startsWith("zh-TW")) {
                    uiLanguage = "zh_TW";
                }
                else if (uiLanguage.startsWith("zh-Hans") || uiLanguage.startsWith("zh-CN")) {
                    uiLanguage = "zh_CN";
                }
            }

            if (!uiLanguages.empty()) {
                QString envLanguage = uiLanguages.first();
                envLanguage.replace(QChar('-'), QChar('_'));

                for (int i = 0; i < uiLanguages.size(); i++) {
                    QString uiLanguage = uiLanguages[i];
                    // Strip the country code
                    int idx = uiLanguage.indexOf(QChar('-'));

                    if (idx != -1) {
                        uiLanguage = uiLanguage.left(idx);
                        uiLanguages.replace(i, uiLanguage);
                    }
                }
                dbgLocale << "Converted ui languages:" << uiLanguages;
#ifdef Q_OS_MAC
                // See https://bugs.kde.org/show_bug.cgi?id=396370
                KLocalizedString::setLanguages(QStringList() << uiLanguages.first());
                qputenv("LANG", (envLanguage + ".UTF-8").toLocal8Bit());
                qputenv("LANGUAGE", (envLanguage + ".UTF-8").toLocal8Bit());
#else
                if (ALLOW_FALLBACK_LANGUAGES) {
                    KLocalizedString::setLanguages(QStringList() << uiLanguages.first());
                } else {
                    KLocalizedString::setLanguages(QStringList() << uiLanguages);
                }
                qputenv("LANG", envLanguage.toLocal8Bit());
                qputenv("LANGUAGE", envLanguage.toLocal8Bit());
#endif
            }
        }
    }

    KisUsageLogger::writeLocaleSysInfo();

#ifdef Q_OS_WIN
    // Q4 stage 4 (fork commit 051139ed72): the Qt 6 startup path has to read
    // wintabResolutionMode from librepaintdisplayrc before the first tablet event.
    // The settings page calls the same function when the user accepts it.
    {
        QRect customTabletRect;
        const KisDlgCustomTabletResolution::Mode tabletMode =
            KisDlgCustomTabletResolution::getTabletMode(&customTabletRect);
        KisDlgCustomTabletResolution::applyConfiguration(tabletMode,
                                                        customTabletRect);
    }
#endif

    // first create the application so we can create a pixmap
    // The main configuration file follows the build channel, so a development
    // build keeps its own librepaintrc beside the release's.
    if (KisBuildChannel::isDevelopment()) {
        KConfig::setMainConfigName(KisBuildChannel::configFile(QStringLiteral("librepaintrc")));
    }
    KisApplication app(key, argc, argv);

    if (!QImageReader::supportedImageFormats().contains("svg")) {
        qWarning() << "Icon SVG support missing";
    }

#ifdef Q_OS_WIN
    // Identify the GUI thread in the latency log so thread_cpu.csv can name
    // the thread that spends the application's CPU. The value is the Win32
    // thread ID that ProcessThread.Id reports.
    KisLatencyProbe::mark("main_thread", static_cast<qint64>(GetCurrentThreadId()));
#endif

#ifdef Q_OS_IOS
    // Keep user documents outside Library/Application Support so they survive
    // normal cache maintenance and are exposed by iOS File Sharing.
    const QString documentsPath = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (documentsPath.isEmpty() || !QDir().mkpath(documentsPath)) {
        qWarning() << "Could not initialize the iOS Documents directory:" << documentsPath;
    }

    // Recovery files are private app state, not user documents. Do not place
    // them in Documents, Caches, tmp, or the system-managed Inbox directory.
    const QString autosavePath = KisBuildChannel::appLocalDataLocation()
        + QStringLiteral("/librepaint-autosave");
    if (autosavePath.isEmpty() || !QDir().mkpath(autosavePath)) {
        qWarning() << "Could not initialize the iOS autosave directory:" << autosavePath;
    }

    // Persist the safe iPad ceiling if an older build stored a larger value.
    KisImageConfig memoryConfig(false);
    memoryConfig.setMemoryHardLimitPercent(memoryConfig.memoryHardLimitPercent());

    // Observe UIKit before Krita creates its main window. AltStore may launch
    // the process while it is still inactive, and lifecycle delivery must not
    // depend on app.start() having completed already.
    installKisIOSLifecycleHandler(handleKisIOSLifecycleTransition);
    installKisIOSMemoryWarningHandler();

    // Installation through AltStore can briefly launch the process while it
    // is still suspended. Retry the deferred OpenGL probe after UIKit and Qt
    // have completed the foreground transition, then use Krita's normal
    // configuration path to replace any temporary QPainter canvas.
    QObject::connect(&app,
                     &QGuiApplication::applicationStateChanged,
                     &app,
                     [](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive) {
            return;
        }

        QTimer::singleShot(0, qApp, [] {
            static bool initialized = false;
            if (initialized || !KisOpenGL::hasOpenGL()) {
                return;
            }

            initialized = true;
            KisConfigNotifier::instance()->notifyConfigChanged();
            qInfo() << "iPadOS OpenGL canvas initialized after foreground activation";
        });
    });
#endif

#if defined Q_OS_WIN && QT_VERSION > QT_VERSION_CHECK(6, 0, 0)
    const bool forceWinTab = !KisConfig::useWin8PointerInputNoApp(&kritarc);
    using QWindowsApplication = QNativeInterface::Private::QWindowsApplication;
    if (auto nativeWindowsApp = dynamic_cast<QWindowsApplication *>(QGuiApplicationPrivate::platformIntegration())) {
        nativeWindowsApp->setWinTabEnabled(forceWinTab);
    }
#endif


    installTranslators(app);

    KisUsageLogger::writeHeader();
    KisOpenGL::initialize();

#ifdef HAVE_SET_HAS_BORDER_IN_FULL_SCREEN_DEFAULT
    if (QCoreApplication::testAttribute(Qt::AA_UseDesktopOpenGL)) {
        QWindowsWindowFunctions::setHasBorderInFullScreenDefault(true);
    }
#endif


    if (!language.isEmpty()) {
        if (rightToLeft) {
            KisApplication::setLayoutDirection(Qt::RightToLeft);
        }
        else {
            KisApplication::setLayoutDirection(Qt::LeftToRight);
        }
    }
#ifdef Q_OS_ANDROID
    KisApplication::setAttribute(Qt::AA_DontUseNativeMenuBar);
#endif

    KLocalizedString::setApplicationDomain("krita");

    dbgLocale << "Available translations" << KLocalizedString::availableApplicationTranslations();
    dbgLocale << "Available domain translations" << KLocalizedString::availableDomainTranslations("krita");

    /// Initialize application info, it will be used by both, Qt and
    /// DrKonqi of the host system
    KAboutData aboutData(KisBuildChannel::applicationName(),
                            i18n("LibrePaint"),
                            QStringLiteral(LIBREPAINT_VERSION_STRING),
                            i18n("LibrePaint is the free paint app"),
                            KAboutLicense::GPL_V3,
                            // LIBREPAINT-BRAND-AUDIT: upstream-attribution
                            i18nc("@info:credit", "© 1999–2026 The Krita Developers\n© 2026 LibrePaint contributors"));
    aboutData.setHomepage(QStringLiteral("https://github.com/serika12345/librepaint"));

    // this call sets corresponding fields of QApplication as well
    KAboutData::setApplicationData(aboutData);

    // Note: Qt docs suggest we set organization name, but if we do, we get resource
    // paths of the form of krita/krita, which is weird.
    KIS_SAFE_ASSERT_RECOVER(app.organizationName().isEmpty()) {
        app.setOrganizationName("");
    }

#ifdef Q_OS_WIN
    QDir appdir(KoResourcePaths::getApplicationRoot());
    QString path = qgetenv("PATH");
    qputenv("PATH",
            QFile::encodeName(
                QDir::toNativeSeparators(appdir.absolutePath() + "/bin") + ";" +
                QDir::toNativeSeparators(appdir.absolutePath() + "/lib") + ";" +
                QDir::toNativeSeparators(appdir.absolutePath()) + ";" +
                path)
            );

    const auto portablePath = [&appdir](const QString &relativePath) {
        return QFile::encodeName(QDir::toNativeSeparators(appdir.absoluteFilePath(relativePath)));
    };
    qputenv("MLT_ROOT_DIR", portablePath(QStringLiteral(".")));
    qputenv("MLT_REPOSITORY", portablePath(QStringLiteral("lib/mlt-7")));
    qputenv("MLT_DATA", portablePath(QStringLiteral("share/mlt-7")));
    qputenv("MLT_PROFILES_PATH", portablePath(QStringLiteral("share/mlt-7/profiles")));
    qputenv("MLT_PRESETS_PATH", portablePath(QStringLiteral("share/mlt-7/presets")));

    dbgKrita << "PATH" << qgetenv("PATH");
#endif

    if (runsFromBuildTree(KisApplication::applicationDirPath())) {
        qFatal("FATAL: You're trying to run LibrePaint from the build location. You can only run LibrePaint from the installation location.");
    }

#if defined HAVE_KCRASH
    KCrash::initialize();
#elif defined USE_DRMINGW
    tryInitDrMingw();
#endif
#if defined Q_OS_ANDROID
    // because we need qApp
    qputenv("MLT_REPOSITORY", QFile::encodeName(qApp->applicationDirPath()));

    QString loc;
    if (QStandardPaths::standardLocations(QStandardPaths::HomeLocation).size() > 1) {
        loc = QStandardPaths::standardLocations(QStandardPaths::HomeLocation)[1];
    } else {
        loc = QStandardPaths::standardLocations(QStandardPaths::HomeLocation)[0];
    }
    qputenv("MLT_DATA", QFile::encodeName(loc + "/share/mlt-7/"));
    qputenv("MLT_ROOT_DIR", QFile::encodeName(loc));
    qputenv("MLT_PROFILES_PATH", QFile::encodeName(loc + "/share/mlt-7/profiles/"));
    qputenv("MLT_PRESETS_PATH", QFile::encodeName(loc + "/share/mlt-7/presets/"));
    qputenv("MLT_PLUGIN_FILTER_STRING", "lib_mltplugin_");
#endif
    KisApplicationArguments args(app);

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (args.addThumbnails() || args.removeThumbnails()) {
        KisAppimageThumbnails thumbnails;
        // Outside an AppImage the package brings the thumbnailer.
        const bool success = args.removeThumbnails() ? thumbnails.remove()
                                                     : KisAppimageThumbnails::isAppimage() && thumbnails.install();
        if (!success) {
            qWarning("LibrePaint could not change the thumbnails of the file manager.");
        }
        return success ? 0 : 1;
    }
#endif

    if (app.isRunning()) {
        // only pass arguments to main instance if they are not for batch processing
        // any batch processing would be done in this separate instance
        const bool batchRun = args.exportAs() || args.exportSequence();

        if (!batchRun) {
            if (app.sendMessage(args.serialize().toBase64())) {
                return 0;
            }
        }
    }
#ifdef Q_OS_MACOS
    // HACK: Sandboxed macOS cannot use QSharedMemory on Qt<6
    else if (KisMacosEntitlements().sandbox()) {
        if(iskritaRunningActivate()) {
            return 0;
        }
    }
#endif

    if (!runningInKDE) {
        // Icons in menus are ugly and distracting
        KisApplication::setAttribute(Qt::AA_DontShowIconsInMenus);
    }
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    KisApplication::setAttribute(Qt::AA_DisableWindowContextHelpButton);
#endif
    app.installEventFilter(KisQtWidgetsTweaker::instance());
    app.setDesktopFileName(KisBuildChannel::isDevelopment()
                               ? QStringLiteral("io.github.serika12345.librepaint.dev")
                               : QStringLiteral("io.github.serika12345.librepaint"));

    if (!args.noSplash()) {
        QWidget *splash = new KisSplashScreen();
        app.setSplashScreen(splash);
    }

#if defined Q_OS_WIN
    KisConfig cfg(false);
    QOperatingSystemVersion osVersion = QOperatingSystemVersion::current();
    if (osVersion.type() == QOperatingSystemVersion::Windows) {
        // TODO QT6: update minimum requirement
        if (osVersion.majorVersion() < QOperatingSystemVersion::Windows7.majorVersion()) {
            if (cfg.readEntry("WarnedAboutUnsupportedWindows", false)) {
                QMessageBox::information(nullptr,
                                         i18nc("@title:window", "LibrePaint: Warning"),
                                         i18n("You are running an unsupported version of Windows: %1.\n"
                                              "This is not recommended. Do not report any bugs.\n"
                                              "Please update to a supported version of Windows: Windows 7, 8, 8.1 or 10.", osVersion.name()));
                cfg.writeEntry("WarnedAboutUnsupportedWindows", true);

            }
        }
    }
#endif

    KisApplication::setAttribute(Qt::AA_CompressHighFrequencyEvents, false);

    // Set up remote arguments.
    QObject::connect(&app, &KisApplication::messageReceived,
                     &app, &KisApplication::remoteArguments);

    // Hardware information
    KisUsageLogger::writeSysInfo("\nHardware Information\n");
    KisUsageLogger::writeSysInfo(QString("  GPU Acceleration: %1").arg(kritarc.value("OpenGLRenderer", "auto").toString()));
    KisUsageLogger::writeSysInfo(QString("  Memory: %1 Mb").arg(KisImageConfig::totalRAM()));
    KisUsageLogger::writeSysInfo(QString("  Number of Cores: %1").arg(QThread::idealThreadCount()));
    KisUsageLogger::writeSysInfo(QString("  Swap Location: %1").arg(KisImageConfig(true).swapDir()));
    KisUsageLogger::writeSysInfo(
        QString("  Built for: %1")
            .arg(KisSupportedArchitectures::baseArchName()));
    KisUsageLogger::writeSysInfo(
        QString("  Base instruction set: %1")
            .arg(KisSupportedArchitectures::bestArchName()));
    KisUsageLogger::writeSysInfo(
        QString("  Supported instruction sets: %1")
            .arg(KisSupportedArchitectures::supportedInstructionSets()));
    KisUsageLogger::writeSysInfo("");

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    if (isNewInstallation) {
        KisConfig(false).setCurrentInputProfile(KisInputProfileManager::defaultProfileName());
    }
#endif

    KisConfig(true).logImportantSettings();

    KisApplication::setFont(KisUiFont::normalFont());

    if (!app.start(args)) {
        KisUsageLogger::log("Could not start LibrePaint");
        return 1;
    }

#ifdef Q_OS_IOS
    KisMainWindow *mainWindow = KisPart::instance()->currentMainwindow();
    QWindow *window = mainWindow ? mainWindow->windowHandle() : nullptr;
    void *nativeView = window ? reinterpret_cast<void *>(window->winId()) : nullptr;
    installKisIOSPencilInteraction(nativeView, handleKisIOSPencilAction);
    installKisIOSPredictedTouches(nativeView);
    disableKisIOSEditingGestures(nativeView);
    installKisIOSCaptureHeartbeat(nativeView);
#endif

    KisLatencyProbe::installNativeFilter(&app);

#ifdef Q_OS_WIN
    // msg.time only moves with the system timer, so Qt gives several samples
    // of a fast pen the same time. The pointer samples keep the per-sample
    // performance count for the tablet events.
    {
        LARGE_INTEGER frequency;
        if (::QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0) {
            auto *pointerTimes = new KisWindowsPointerTimes;
            pointerTimes->setFrequency(quint64(frequency.QuadPart));
            KisWindowsPointerTimes::install(pointerTimes);
        }
    }

    // The window frame and the Windows Ink press-and-hold gesture never reach
    // Qt as events. Q4 stage 3 (c41d66281e and 33a49f25d1) keeps the canvas
    // Enter/Leave, the cursor and the long press working with official Qt.
    app.installNativeEventFilter(new KisWindowsPointerEventFilter);

    // Q4 stage 4 (051139ed72) reads the Wintab packet queue before Qt does
    // and keeps the corrected position for the tablet events.
    app.installNativeEventFilter(new KisWintabPacketPeeker);
#endif

    startOverlayDiagnostics();

    int state = KisApplication::exec();

    {
        QSettings kritarc(configPath.absoluteFilePath("librepaintdisplayrc"), QSettings::IniFormat);
        kritarc.setValue("canvasState", "OPENGL_SUCCESS");
    }

    if (logUsage) {
        KisUsageLogger::close();
    }

    KisPart::instance()->unloadPlaybackEngine();

#ifdef Q_OS_HAIKU
	kill(::getpid(), SIGKILL);
#endif

    return state;
}

namespace
{

void removeInstalledTranslators(KisApplication &app)
{
    // HACK: We try to remove all the translators installed by ECMQmLoader.
    // The reason is that it always load translations for the system locale
    // which interferes with our effort to handle override languages. Since
    // `en_US` (or `en`) strings are defined in code, the QTranslator doesn't
    // actually handle translations for them, so even if we try to install
    // a QTranslator loaded from `en`, the strings always get translated by
    // the system language QTranslator that ECMQmLoader installed instead
    // of the English one.

    // ECMQmLoader creates all QTranslator's parented to the active QApp.
    QList<QTranslator *> translators = app.findChildren<QTranslator *>(QString(), Qt::FindDirectChildrenOnly);
    Q_FOREACH(const auto &translator, translators) {
        KisApplication::removeTranslator(translator);
    }
    dbgLocale << "Removed" << translators.size() << "QTranslator's";
}

void installPythonPluginUITranslator(KisApplication &app)
{
    // Install a KLocalizedTranslator, so that when the bundled Python plugins
    // load their UI files using uic.loadUi() it can be translated.
    // These UI files must specify "pykrita_plugin_ui" as their class names.
    KLocalizedTranslator *translator = new KLocalizedTranslator(&app);
    translator->setObjectName(QStringLiteral("KLocalizedTranslator.pykrita_plugin_ui"));
    translator->setTranslationDomain(QStringLiteral("krita"));
    translator->addContextToMonitor(QStringLiteral("pykrita_plugin_ui"));
    KisApplication::installTranslator(translator);
}

void installQtTranslations(KisApplication &app)
{
    const QStringList qtCatalogs = {
        QStringLiteral("qt_"),
        QStringLiteral("qtbase_"),
        QStringLiteral("qtdeclarative_"),
    };
    // A list of locale to add, note that the last added one has the
    // highest precedence.
    QList<QLocale> localeList;
    // We always use English as the final fallback.
    localeList.append(QLocale(QLocale::English));
    QLocale defaultLocale;
    if (defaultLocale.language() != QLocale::English) {
        localeList.append(defaultLocale);
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QString translationsPath = QLibraryInfo::location(QLibraryInfo::TranslationsPath);
#else
    QString translationsPath = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
#endif
    dbgLocale << "Qt translations path:" << translationsPath;

    Q_FOREACH(const auto &localeToLoad, localeList) {
        Q_FOREACH(const auto &catalog, qtCatalogs) {
            QTranslator *translator = new QTranslator(&app);
            // The macOS, iPadOS and Android packages contain no Qt catalogs.
            if (translator->load(localeToLoad, catalog, QString(), translationsPath)
                || translator->load(localeToLoad, catalog, QString(), QStringLiteral(":/bundled-translations"))) {
                dbgLocale << "Loaded Qt translations for" << localeToLoad << catalog;
                translator->setObjectName(QStringLiteral("QTranslator.%1.%2").arg(localeToLoad.name(), catalog));
                KisApplication::installTranslator(translator);
            } else {
                delete translator;
            }
        }
    }
}

void installEcmTranslations(KisApplication &app)
{
    // Load translations created using the ECMPoQmTools module.
    // This function is based on the code in:
    // https://invent.kde.org/frameworks/extra-cmake-modules/-/blob/master/modules/ECMQmLoader.cpp.in
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    const QString catalogVersion = "5";
#else
    const QString catalogVersion = "6";
#endif
    QStringList ecmCatalogs = {
        QStringLiteral("kcompletion%1_qt").arg(catalogVersion),
        QStringLiteral("kconfig%1_qt").arg(catalogVersion),
        QStringLiteral("kcoreaddons%1_qt").arg(catalogVersion),
        QStringLiteral("kitemviews%1_qt").arg(catalogVersion),
        QStringLiteral("kwidgetsaddons%1_qt").arg(catalogVersion),
        QStringLiteral("kwindowsystem%1_qt").arg(catalogVersion),
        QStringLiteral("seexpr2_qt"),
    };

    QStringList ki18nLangs = KLocalizedString::languages();
    const QString langEn = QStringLiteral("en");
    // Replace "en_US" with "en" because that's what we have in the locale dir.
    int indexOfEnUs = ki18nLangs.indexOf(QStringLiteral("en_US"));
    if (indexOfEnUs != -1) {
        ki18nLangs[indexOfEnUs] = langEn;
    }
    // We need to have "en" to the end of the list, because we explicitly
    // removed the "en" translators added by ECMQmLoader.
    // If "en" is already on the list, we truncate the ones after, because
    // "en" is the catch-all fallback that has the strings in code.
    int indexOfEn = ki18nLangs.indexOf(langEn);
    if (indexOfEn != -1) {
        for (int i = ki18nLangs.size() - indexOfEn - 1; i > 0; i--) {
            ki18nLangs.removeLast();
        }
    } else {
        ki18nLangs.append(langEn);
    }

    // The last added one has the highest precedence, so we iterate the
    // list backwards.
    QStringListIterator langIter(ki18nLangs);
    langIter.toBack();

    while (langIter.hasPrevious()) {
        const QString &localeDirName = langIter.previous();
        Q_FOREACH(const auto &catalog, ecmCatalogs) {
            QString subPath = QStringLiteral("locale/") % localeDirName % QStringLiteral("/LC_MESSAGES/") % catalog % QStringLiteral(".qm");
#if defined(Q_OS_ANDROID)
            const QString fullPath = QStringLiteral("assets:/") + subPath;
#else
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
            const QString root = QLibraryInfo::location(QLibraryInfo::PrefixPath);
#else
            const QString root = QLibraryInfo::path(QLibraryInfo::PrefixPath);
#endif

            // Our patched k18n uses AppDataLocation (for AppImage). Not using
            // KoResourcePaths::getAppDataLocation is correct here, because we
            // need to look into the installation folder, not the configured appdata
            // folder.
            QString fullPath = KisBuildChannel::locate(QStandardPaths::AppDataLocation, subPath);

            if (fullPath.isEmpty()) {
                // ... but distro builds probably still use GenericDataLocation,
                // so check that too.
                fullPath = KisBuildChannel::locate(QStandardPaths::GenericDataLocation, subPath);
            }

            if (fullPath.isEmpty()) {
                // And, failing all, use the deps install folder
                fullPath = root + "/share/" + subPath;
            }
#endif
            QString catalogPath = fullPath;
            if (!QFile::exists(catalogPath)) {
                catalogPath = QStringLiteral(":/bundled-translations/") % catalog % QLatin1Char('_') % localeDirName % QStringLiteral(".qm");
            }
            if (!QFile::exists(catalogPath)) {
                continue;
            }

            QTranslator *translator = new QTranslator(&app);
            if (translator->load(catalogPath)) {
                dbgLocale << "Loaded ECM translations for" << localeDirName << catalog;
                translator->setObjectName(QStringLiteral("QTranslator.%1.%2").arg(localeDirName, catalog));
                KisApplication::installTranslator(translator);
            } else {
                delete translator;
            }
        }
    }
}

void installTranslators(KisApplication &app)
{
    removeInstalledTranslators(app);
    installPythonPluginUITranslator(app);
    installQtTranslations(app);
    installEcmTranslations(app);
}

} // namespace
