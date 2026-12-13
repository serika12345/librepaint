/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisPredictionHorizonEstimator.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
constexpr qint64 kMaxDelayNs = 1000000000LL;
}

KisPredictionHorizonEstimator::KisPredictionHorizonEstimator(qreal quantile)
    : m_quantile(qBound(0.0, quantile, 1.0))
{
}

void KisPredictionHorizonEstimator::addSample(qint64 inputNs, qint64 displayNs, Kind kind)
{
    const qint64 delayNs = displayNs - inputNs;
    if (delayNs <= 0 || delayNs > kMaxDelayNs) return;

    m_window.push_back(Sample{delayNs, kind});
    while (int(m_window.size()) > windowSize) {
        m_window.pop_front();
    }
}

bool KisPredictionHorizonEstimator::horizonMs(qreal *horizonMs, Kind *kind) const
{
    int measuredCount = 0;
    for (const Sample &sample : m_window) {
        if (sample.kind == Kind::Measured) ++measuredCount;
    }

    const Kind chosen = measuredCount >= minimumSamples ? Kind::Measured : Kind::Estimated;
    if (chosen == Kind::Estimated && int(m_window.size()) - measuredCount < minimumSamples) {
        return false;
    }

    std::vector<qint64> delays;
    delays.reserve(m_window.size());
    for (const Sample &sample : m_window) {
        if (sample.kind == chosen) delays.push_back(sample.delayNs);
    }
    std::sort(delays.begin(), delays.end());

    const qreal position = m_quantile * qreal(delays.size() - 1);
    const int lower = int(std::floor(position));
    const int upper = qMin(lower + 1, int(delays.size()) - 1);
    const qreal fraction = position - lower;
    const qreal delayNs = qreal(delays[std::size_t(lower)])
        + qreal(delays[std::size_t(upper)] - delays[std::size_t(lower)]) * fraction;

    if (horizonMs) {
        *horizonMs = qBound(minHorizonMs, delayNs / 1000000.0, maxHorizonMs);
    }
    if (kind) *kind = chosen;
    return true;
}

void KisPredictionHorizonEstimator::recordInputNs(qint64 inputNs)
{
    m_latestInputNs = inputNs;
}

qint64 KisPredictionHorizonEstimator::latestInputNs() const
{
    return m_latestInputNs;
}

void KisPredictionHorizonEstimator::reset()
{
    m_window.clear();
    m_latestInputNs = -1;
}

qreal KisPredictionHorizonEstimator::quantile() const
{
    return m_quantile;
}

int KisPredictionHorizonEstimator::sampleCount() const
{
    return int(m_window.size());
}
