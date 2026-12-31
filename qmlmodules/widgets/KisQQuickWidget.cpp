/*
 * SPDX-FileCopyrightText: 2025 Wolthera van Hovell tot Westerflier <griffinvalley@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "KisQQuickWidget.h"


#include <QApplication>
#include <QKeyEvent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickItem>
#include <QQmlFileSelector>
#include <QFileSelector>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QColorSpace>
#endif

#include <KLocalizedContext>

#include <KoResourcePaths.h>
#include <kis_config_notifier.h>

KisQQuickWidget::KisQQuickWidget(QWidget *parent): QQuickWidget(parent)
{
#if !defined(Q_OS_MACOS) || QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QSurfaceFormat format;

    {
        /**
         * Our version of Qt has a special handling of the color
         * space passed to the surface of the QQuickWidget. It will
         * allow it to render correctly on a Rec2020PQ window.
         */
        format.setRedBufferSize(8);
        format.setGreenBufferSize(8);
        format.setBlueBufferSize(8);
        format.setAlphaBufferSize(8);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        format.setColorSpace(QSurfaceFormat::sRGBColorSpace);
#else
        format.setColorSpace(QColorSpace::SRgb);
#endif
    }

    setFormat(format);
#endif

    engine()->rootContext()->setContextProperty("mainWindow", parent);
    engine()->rootContext()->setContextObject(new KLocalizedContext(this));

    // Clear color is the 'default background color', which, in qwidget context is the window bg.
    setClearColor(palette().window().color());
    connect(KisConfigNotifier::instance(), SIGNAL(signalColorThemeChanged(QString)), this, SLOT(updatePaletteFromConfig()));

    // Default to fusion style unless the user forces another style
    const QString fusion = "Fusion";
    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE") && QQuickStyle::name() != fusion) {
         QQuickStyle::setStyle(fusion);
    }

    engine()->addImportPath(KoResourcePaths::getApplicationRoot() + "/lib/qml/");
    engine()->addImportPath(KoResourcePaths::getApplicationRoot() + "/lib64/qml/");

    engine()->addPluginPath(KoResourcePaths::getApplicationRoot() + "/lib/qml/");
    engine()->addPluginPath(KoResourcePaths::getApplicationRoot() + "/lib64/qml/");

    // Where the build installed the QML modules of LibrePaint.
    const QString installedQmlDir =
        KoResourcePaths::getApplicationRoot() + QLatin1Char('/') + QStringLiteral(KRITA_QML_INSTALL_DIR) + QLatin1Char('/');
    engine()->addImportPath(installedQmlDir);
    engine()->addPluginPath(installedQmlDir);

    QQmlFileSelector* selector = new QQmlFileSelector(engine());
    QStringList extraSelectors;
    /*
     * This allows for Style specific components, which it'll load from
     * a "+StyleName" folder.
     */
    extraSelectors << QQuickStyle::name();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    extraSelectors << "qt6";
#elif QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    extraSelectors << "qt5";
#endif
    /**
     * WARNING: The following selector is *only* for KisQQuickWidget. Do not
     * copy it to other engines.
     */
    extraSelectors << "qquickwidget";

    selector->setExtraSelectors(extraSelectors);


    setResizeMode(QQuickWidget::SizeRootObjectToView);

    // QML popups are items of the offscreen window, so they never receive a
    // press outside this widget, and Escape reaches the root item instead of
    // the popup. Watch the overlay that Qt Quick Controls creates on the
    // first popup and handle those two close requests here while a popup is
    // open. The overlay joins the content item from inside its own
    // constructor, where it does not yet report its class, so the scan runs
    // from the event loop.
    connect(quickWindow()->contentItem(),
            &QQuickItem::childrenChanged,
            this,
            &KisQQuickWidget::trackPopupOverlay,
            Qt::QueuedConnection);
}

KisQQuickWidget::~KisQQuickWidget()
{
    /// Prevent accessing destroyed objects in QML engine
    /// See:
    ///   * https://invent.kde.org/graphics/krita/-/commit/d8676f4e9cac1a8728e73fec3ff1df1763c713b7
    ///   * https://bugreports.qt.io/browse/QTBUG-81247
    setParent(nullptr);
}

void KisQQuickWidget::connectMinimumHeightToRootObject()
{
    if (rootObject()) {
        connect(rootObject(), SIGNAL(implicitHeightChanged()), this, SLOT(setMinimumHeightFromRoot()));
        setMinimumHeightFromRoot();
    }
}

void KisQQuickWidget::connectMinimumWidthToRootObject()
{
    if (rootObject()) {
        connect(rootObject(), SIGNAL(implicitWidthChanged()), this, SLOT(setMinimumWidthFromRoot()));
        setMinimumWidthFromRoot();
    }
}

void KisQQuickWidget::updatePaletteFromConfig()
{
    setClearColor(palette().window().color());
}

void KisQQuickWidget::setMinimumHeightFromRoot()
{
    if (rootObject()) {
        setMinimumHeight(rootObject()->implicitHeight());
    }
}

void KisQQuickWidget::setMinimumWidthFromRoot()
{
    if (rootObject()) {
        setMinimumWidth(rootObject()->implicitWidth());
    }
}

void KisQQuickWidget::trackPopupOverlay()
{
    if (m_popupOverlay) {
        return;
    }
    const QList<QQuickItem *> children = quickWindow()->contentItem()->childItems();
    for (QQuickItem *child : children) {
        if (child->inherits("QQuickOverlay")) {
            m_popupOverlay = child;
            connect(child, &QQuickItem::visibleChanged, this, &KisQQuickWidget::updatePopupEventFilter);
            updatePopupEventFilter();
            return;
        }
    }
}

void KisQQuickWidget::updatePopupEventFilter()
{
    // The overlay of Qt Quick Controls is visible exactly while it holds a
    // popup, so the application-wide filter only runs while a popup is open.
    const bool popupOpen = m_popupOverlay && m_popupOverlay->isVisible();
    if (popupOpen == m_popupEventFilterInstalled) {
        return;
    }
    if (popupOpen) {
        qApp->installEventFilter(this);
    } else {
        qApp->removeEventFilter(this);
    }
    m_popupEventFilterInstalled = popupOpen;
}

bool KisQQuickWidget::closeOpenPopups(int closePolicyMask)
{
    if (!rootObject()) {
        return false;
    }
    bool closed = false;
    const QList<QObject *> objects = rootObject()->findChildren<QObject *>();
    for (QObject *object : objects) {
        if (!object->inherits("QQuickPopup") || !object->property("opened").toBool()) {
            continue;
        }
        if (object->property("closePolicy").toInt() & closePolicyMask) {
            QMetaObject::invokeMethod(object, "close");
            closed = true;
        }
    }
    return closed;
}

bool KisQQuickWidget::eventFilter(QObject *watched, QEvent *event)
{
    const QEvent::Type type = event->type();
    if ((type == QEvent::MouseButtonPress || type == QEvent::TouchBegin || type == QEvent::TabletPress)
        && watched->isWidgetType()) {
        QWidget *target = static_cast<QWidget *>(watched);
        if (target != this && !isAncestorOf(target) && target->window() == window()) {
            // Popup.CloseOnPressOutside | Popup.CloseOnPressOutsideParent
            // | Popup.CloseOnReleaseOutside | Popup.CloseOnReleaseOutsideParent
            closeOpenPopups(0x1 | 0x2 | 0x4 | 0x8);
        }
    }
    return QQuickWidget::eventFilter(watched, event);
}

void KisQQuickWidget::keyPressEvent(QKeyEvent *event)
{
    const bool cancel = event->matches(QKeySequence::Cancel) || event->key() == Qt::Key_Back;
    // Popup.CloseOnEscape
    if (cancel && m_popupOverlay && m_popupOverlay->isVisible() && closeOpenPopups(0x10)) {
        event->accept();
        return;
    }
    QQuickWidget::keyPressEvent(event);
}
