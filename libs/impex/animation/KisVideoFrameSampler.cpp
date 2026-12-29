/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisVideoFrameSampler.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

KisVideoImporter::~KisVideoImporter() = default;

KisVideoFrameSampler::KisVideoFrameSampler(const KisVideoImportSettings &settings, Sink sink)
    : m_settings(settings)
    , m_sink(std::move(sink))
{
    // A tolerance keeps 3 s at 24 FPS at 72 frames despite rounding.
    if (m_settings.fps > 0 && m_settings.duration > 0) {
        m_count = int(std::ceil(m_settings.duration * m_settings.fps - 1e-6));
    }
}

int KisVideoFrameSampler::frameCount() const
{
    return m_count;
}

bool KisVideoFrameSampler::emitUntil(double seconds)
{
    while (!m_stopped && m_next < m_count) {
        const double slot = m_settings.start + m_next / m_settings.fps;
        if (slot >= seconds) break;
        if (!m_sink(m_next, m_previous)) m_stopped = true;
        ++m_next;
    }
    return !m_stopped && m_next < m_count;
}

bool KisVideoFrameSampler::push(double seconds, const QImage &frame)
{
    if (m_stopped || m_next >= m_count) return false;

    bool more = true;
    if (m_hasPrevious) {
        // Each slot shows the frame whose time is nearest to it, so the
        // previous frame fills the slots before the midpoint of the two.
        more = emitUntil((m_previousSeconds + seconds) / 2.0);
        if (seconds > m_previousSeconds) m_previousDuration = seconds - m_previousSeconds;
    }
    m_previous = frame;
    m_previousSeconds = seconds;
    m_hasPrevious = true;
    return more;
}

void KisVideoFrameSampler::finish()
{
    if (!m_hasPrevious) return;
    const double duration = m_previousDuration > 0 ? m_previousDuration : 1.0 / m_settings.fps;
    emitUntil(m_previousSeconds + duration);
}

KisVideoSceneFilter::KisVideoSceneFilter(double threshold)
    : m_threshold(threshold)
{
}

bool KisVideoSceneFilter::keep(const QImage &frame)
{
    const QImage rgb = frame.convertToFormat(QImage::Format_RGB888);
    if (m_first || m_previous.size() != rgb.size()) {
        m_first = false;
        m_previous = rgb;
        m_previousDifference = 0.0;
        return true;
    }

    quint64 sum = 0;
    const int rowBytes = rgb.width() * 3;
    for (int y = 0; y < rgb.height(); ++y) {
        const uchar *a = rgb.constScanLine(y);
        const uchar *b = m_previous.constScanLine(y);
        for (int x = 0; x < rowBytes; ++x) {
            sum += quint64(std::abs(int(a[x]) - int(b[x])));
        }
    }
    const double difference = double(sum) / (double(rowBytes) * rgb.height());
    const double change = std::fabs(difference - m_previousDifference);
    const double score = std::clamp(std::min(difference, change) / 100.0, 0.0, 1.0);

    m_previous = rgb;
    m_previousDifference = difference;
    return score > m_threshold;
}
