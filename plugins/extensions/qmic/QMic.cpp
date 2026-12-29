/*
 * SPDX-FileCopyrightText: 2017 Boudewijn Rempt <boud@valdyas.org>
 * SPDX-FileCopyrightText: 2020 L. E. Segovia <amy@amyspark.me>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "QMic.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <memory>

#include <application/ui/workspace/KisViewManager.h>
#include <KoJsonTrader.h>
#include <KoResourcePaths.h>
#include <application/ui/orchestration/kis_action.h>
#include <kis_debug.h>
#include <klocalizedstring.h>
#include <kpluginfactory.h>
#include <qcontainerfwd.h>
#include <qlist.h>
#include <qobject.h>
#include <qobjectdefs.h>

#include "kis_qmic_interface.h"
#include "kis_qmic_plugin_interface.h"
#include "ui/orchestration/KisActionPlugin.h"
#include <kis_image.h>

K_PLUGIN_FACTORY_WITH_JSON(QMicFactory, "kritaqmic.json", registerPlugin<QMic>();)

#ifndef Q_OS_WIN
/**
 * G'MIC looks for its color tables and networks in the user's folders, in
 * /usr/share/gmic and in GMIC_SYSTEM_PATH, and downloads them otherwise. Name
 * the copies installed next to the plugin. On Windows the plugin does this.
 * Android extracts the packaged data below the installation prefix, and
 * iPadOS links the plugin into the executable of the bundle that holds the
 * data.
 */
static void registerGmicDataDirectory(const QString &pluginFileName)
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    Q_UNUSED(pluginFileName);
    const QDir dataDir(KoResourcePaths::getApplicationRoot() + QStringLiteral("share/gmic"));
#else
    const QDir dataDir(QFileInfo(pluginFileName).absoluteDir().absoluteFilePath(QStringLiteral("../../share/gmic")));
#endif
    if (!qEnvironmentVariableIsSet("GMIC_SYSTEM_PATH") && dataDir.exists()) {
        qputenv("GMIC_SYSTEM_PATH", QFile::encodeName(QDir::cleanPath(dataDir.path())));
    }
}
#endif

QMic::QMic(QObject *parent, const QVariantList &)
    : KisActionPlugin(parent)
    , m_qmicAction(createAction("QMic"))
    , m_againAction(createAction("QMicAgain"))
{
    m_qmicAction->setActivationFlags(KisAction::ACTIVE_DEVICE);
    connect(m_qmicAction, SIGNAL(triggered()), this, SLOT(slotQMic()));

    m_againAction->setActivationFlags(KisAction::ACTIVE_DEVICE);
    m_againAction->setEnabled(false);
    connect(m_againAction, SIGNAL(triggered()), this, SLOT(slotQMicAgain()));
}

void QMic::slotQMicAgain()
{
    slotQMic(true);
}

void QMic::slotQMic(bool again)
{
    m_qmicAction->setEnabled(false);
    m_againAction->setEnabled(false);

    std::unique_ptr<KisQmicPluginInterface> plugin;

    // find the krita-gmic-qt plugin
    const QList<KoJsonTrader::Plugin> offers = KoJsonTrader::instance()->query("Krita/GMic", QString());
    if (offers.isEmpty()) {
        QMessageBox::warning(qApp->activeWindow(), i18nc("@title:window", "LibrePaint"), i18n("The GMic plugin is not installed or could not be loaded."));
        return;
    }

    for (const auto &loader : offers) {
        auto *factory = qobject_cast<KPluginFactory *>(loader.instance());
        if (!factory) {
            warnPlugins << "(GMic) This is not a compatible plugin for LibrePaint: " << loader.fileName() << loader.errorString();

            continue;
        }

#ifndef Q_OS_WIN
        registerGmicDataDirectory(loader.fileName());
#endif
        auto *pluginBase = factory->create<QObject>();

        plugin.reset(qobject_cast<KisQmicPluginInterface *>(pluginBase));

        if (!plugin) {
            warnPlugins << "(GMic) This is not a valid GMic-Qt plugin: " << loader.fileName();
            continue;
        }

        break;
    }

    if (!plugin) {
        QMessageBox::warning(qApp->activeWindow(), i18nc("@title:window", "LibrePaint"), i18n("LibrePaint cannot launch the gmic-qt plugin. No bundled library found."));
        return;
    }

    if (this->viewManager()->blockUntilOperationsFinished(this->viewManager()->image())) {
        auto image = std::make_shared<KisImageInterface>(this->viewManager().data());
        int status = plugin->launch(image, again);

        dbgPlugins << "pluginFinished" << status;
    }

    plugin.reset();

    m_qmicAction->setEnabled(true);
    m_againAction->setEnabled(true);
}

#include "QMic.moc"
