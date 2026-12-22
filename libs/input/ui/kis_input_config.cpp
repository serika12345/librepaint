/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_input_config.h"

#include <KSharedConfig>
#include <KoPointerEvent.h>
#include <KoToolFactoryBase.h>

KisInputConfig::KisInputConfig(bool readOnly)
    : m_config(KSharedConfig::openConfig()->group(QString()))
    , m_readOnly(readOnly)
{
}

KisInputConfig::~KisInputConfig()
{
    if (!m_readOnly) {
        m_config.sync();
    }
}

bool KisInputConfig::toolDrawsWithTouch(const KoToolFactoryBase *toolFactory)
{
    if (!toolFactory) {
        return true;
    }

    const QString section = toolFactory->section();
    return section == ToolBoxSection::Shape || section == ToolBoxSection::Fill
        || section == ToolBoxSection::Select
        || toolFactory->id() == QLatin1String("KarbonCalligraphyTool");
}

bool KisInputConfig::disableTouchOnCanvas(const KoToolFactoryBase *activeToolFactory) const
{
    // The stored values of KisConfig::TouchPainting.
    enum TouchPainting {
        TouchPaintingAuto,
        TouchPaintingEnabled,
        TouchPaintingDisabled,
        TouchPaintingAutoAllTools,
    };

    switch (m_config.readEntry("touchPainting", int(TouchPaintingAuto))) {
    case TouchPaintingEnabled:
        return false;
    case TouchPaintingDisabled:
        return true;
    case TouchPaintingAutoAllTools:
        return KoPointerEvent::tabletInputReceived();
    default:
        return KoPointerEvent::tabletInputReceived() && toolDrawsWithTouch(activeToolFactory);
    }
}

bool KisInputConfig::useRightMiddleTabletButtonWorkaround() const
{
    return m_config.readEntry("useRightMiddleTabletButtonWorkaround", false);
}

int KisInputConfig::tabletEventsDelay() const
{
    return m_config.readEntry("tabletEventsDelay", 10);
}

bool KisInputConfig::trackTabletEventLatency() const
{
    return m_config.readEntry("trackTabletEventLatency", false);
}

bool KisInputConfig::ignoreHighFunctionKeys() const
{
    return m_config.readEntry("ignoreHighFunctionKeys", true);
}

bool KisInputConfig::testingAcceptCompressedTabletEvents() const
{
    return m_config.readEntry("testingAcceptCompressedTabletEvents", false);
}

bool KisInputConfig::testingCompressBrushEvents() const
{
    return m_config.readEntry("testingCompressBrushEvents", false);
}

bool KisInputConfig::shouldEatDriverShortcuts() const
{
    return m_config.readEntry("shouldEatDriverShortcuts", false);
}

bool KisInputConfig::useTimestampsForBrushSpeed() const
{
    return m_config.readEntry("useTimestampsForBrushSpeed", false);
}

int KisInputConfig::speedValueSmoothing() const
{
    return m_config.readEntry("speedValueSmoothing", 3);
}

QString KisInputConfig::currentInputProfile() const
{
    return m_config.readEntry("currentInputProfile", QString());
}

void KisInputConfig::setCurrentInputProfile(const QString &name)
{
    m_config.writeEntry("currentInputProfile", name);
}
