/*
 *  SPDX-FileCopyrightText: 2011 Dmitry Kazakov <dimula73@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef __KIS_TOOL_PROXY_H
#define __KIS_TOOL_PROXY_H

#include <kritainputui_export.h>
#include <KoToolProxy.h>
#include <kis_tool.h>


class KRITAINPUTUI_EXPORT KisToolProxy : public KoToolProxy
{
    Q_OBJECT
public:
    enum ActionState {
        BEGIN,  /**< Beginning an action */
        CONTINUE, /**< Continuing an action */
        END /**< Ending an action */
    };

public:
    KisToolProxy(KoCanvasBase *canvas, QObject *parent = 0);
    void initializeImage(KisImageSP image);

    void forwardHoverEvent(QEvent *event);

    /// Show or hide the hover brush outline of the active tool.
    void setHoverOutlineVisible(bool visible);

    /**
     * Forwards the event to the active tool and returns true if the
     * event was not ignored.  That is by default the event is
     * considered accepted, but the tool can explicitly ignore it.
     * @param state beginning, continuing, or ending the action.
     * @param action alternate tool action requested.
     * @param event the event being sent to the tool by the AbstractInputAction.
     * @param originalEvent the original event received by the AbstractInputAction.
     */
    bool forwardEvent(ActionState state, KisTool::ToolAction action, QEvent *event, QEvent *originalEvent);
    bool primaryActionSupportsHiResEvents() const;
    bool alternateActionSupportsHiResEvents(KisTool::AlternateAction action) const;

    /// Mode of the active tool (KisTool::ToolMode), or -1 without a tool.
    int activeToolMode() const;

    /**
     * Whether the active tool draws, so that the automatic touch painting
     * mode keeps one finger from it after the first pen input. Without an
     * active tool the result is true.
     */
    bool activeToolDrawsWithTouch() const;

    /**
     * The tools that draw: the Shape, Fill and Select toolbox sections and
     * the calligraphy tool, which draws vector strokes from the Main section.
     * A tool without a factory counts as drawing.
     */
    static bool toolDrawsWithTouch(const KoToolFactoryBase *toolFactory);

    /**
     * Reports a finger that changes while the primary action is running.
     * Returns true when the active tool uses it.
     */
    bool touchDuringStroke(const KisTouchContact &contact);

    void setActiveTool(KoToolBase *tool) override;

    void activateToolAction(KisTool::ToolAction action);
    void deactivateToolAction(KisTool::ToolAction action);

    bool supportsPaintingAssistants() const;
Q_SIGNALS:
    void toolPrimaryActionActivated(bool activated);

private:
    KoPointerEvent convertEventToPointerEvent(QEvent *event, const QPointF &docPoint, bool *result);
    QPointF tabletToDocument(const QPointF &globalPos);
    void forwardToTool(ActionState state, KisTool::ToolAction action, QEvent *event, const QPointF &docPoint);

protected:
    QPointF widgetToDocument(const QPointF &widgetPoint) const override;
    QPointF documentToWidget(const QPointF &documentPoint) const override;

private:
    bool m_isActionActivated;
    KisTool::ToolAction m_lastAction;
};

#endif /* __KIS_TOOL_PROXY_H */
