/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_INPUT_CONFIG_H
#define KIS_INPUT_CONFIG_H

#include <QString>

#include <KConfigGroup>

#include <kritainputui_export.h>

class KoToolFactoryBase;

class KRITAINPUTUI_EXPORT KisInputConfig
{
public:
    explicit KisInputConfig(bool readOnly);
    ~KisInputConfig();

    /**
     * Whether one-finger touch on the canvas is kept from the active tool.
     * The automatic mode keeps it, after the first pen input of the session,
     * only from the tools that draw, so a resting palm does not paint while
     * a finger still moves, crops and transforms content.
     */
    bool disableTouchOnCanvas(const KoToolFactoryBase *activeToolFactory) const;

    /**
     * The tools that draw: the Shape, Fill and Select toolbox sections and
     * the calligraphy tool, which draws vector strokes from the Main section.
     * A tool without a factory counts as drawing.
     */
    static bool toolDrawsWithTouch(const KoToolFactoryBase *toolFactory);
    bool useRightMiddleTabletButtonWorkaround() const;
    int tabletEventsDelay() const;
    bool trackTabletEventLatency() const;
    bool ignoreHighFunctionKeys() const;
    bool testingAcceptCompressedTabletEvents() const;
    bool testingCompressBrushEvents() const;
    bool shouldEatDriverShortcuts() const;
    bool useTimestampsForBrushSpeed() const;
    int speedValueSmoothing() const;

    QString currentInputProfile() const;
    void setCurrentInputProfile(const QString &name);

private:
    KConfigGroup m_config;
    bool m_readOnly;
};

#endif
