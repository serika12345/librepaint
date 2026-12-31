/*
 * SPDX-FileCopyrightText: 2025 Wolthera van Hovell tot Westerflier <griffinvalley@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef KISQQUICKWIDGET_H
#define KISQQUICKWIDGET_H

#include <QPointer>
#include <QQuickWidget>
#include <kritaqmlwidgets_export.h>

/**
 * @brief The KisQQuickWidget class
 *
 * The purpose of KisQQuickWidget is to tackle a number of configuration steps
 * that need to be taken when using the QQuickWidget, amongst which the setup
 * of the engine.
 */

class KRITAQMLWIDGETS_EXPORT KisQQuickWidget : public QQuickWidget
{
    Q_OBJECT
public:
    KisQQuickWidget(QWidget *parent = nullptr);

    ~KisQQuickWidget();

    /**
     * @brief connectMinimumHeightToRootObject
     * By default we scale rootObject to widget, but in some situations we need
     * the widget to have the minimum required height of the root object. This
     * sets up a connection that links the minimum height to the root object
     * implicitHeight.
     */
    void connectMinimumHeightToRootObject();
    /**
     * @brief connectMinimumWidthToRootObject
     * Same as for connectMinimumHeightToRootObject,
     * but then for width.
     */
    void connectMinimumWidthToRootObject();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private Q_SLOTS:
    void updatePaletteFromConfig();
    void trackPopupOverlay();
    void updatePopupEventFilter();

    void setMinimumHeightFromRoot();
    void setMinimumWidthFromRoot();

private:
    bool closeOpenPopups(int closePolicyMask);

    QPointer<QQuickItem> m_popupOverlay;
    bool m_popupEventFilterInstalled {false};
};

#endif // KISQQUICKWIDGET_H
