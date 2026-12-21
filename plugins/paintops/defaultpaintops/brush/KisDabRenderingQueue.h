/*
 *  SPDX-FileCopyrightText: 2017 Dmitry Kazakov <dimula73@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISDABRENDERINGQUEUE_H
#define KISDABRENDERINGQUEUE_H

#include <QScopedPointer>
#include <QtGlobal>

#include "kritadefaultpaintops_export.h"
#include "kis_types.h"

#include <QList>
class KoColorSpace;
class KisDabRenderingJob;
struct KisRenderedDab;

#include "KisDabCacheUtils.h"

class KRITADEFAULTPAINTOPS_EXPORT KisDabRenderingQueue
{
public:
    struct CacheInterface {
        virtual ~CacheInterface() {}
        virtual void getDabType(bool hasDabInCache,
                                KisDabCacheUtils::DabRenderingResources *resources,
                                const KisDabCacheUtils::DabRequestInfo &request,
                                /* out */
                                KisDabCacheUtils::DabGenerationInfo *di,
                                bool *shouldUseCache) = 0;

        virtual bool hasSeparateOriginal(KisDabCacheUtils::DabRenderingResources *resources) const = 0;
    };


public:
    KisDabRenderingQueue(const KoColorSpace *cs, KisDabCacheUtils::ResourcesFactory resourcesFactory);
    ~KisDabRenderingQueue();

    KisDabRenderingJobSP addDab(const KisDabCacheUtils::DabRequestInfo &request,
                               qreal opacity, qreal flow);

    QList<KisDabRenderingJobSP> notifyJobFinished(int seqNo, int usecsTime = -1);

    /// Returns the number of jobs that completed since the previous call,
    /// and writes the seqNo of the most recently completed job to
    /// @p lastCompletedSeqNo (-1 when no job has completed). The latency
    /// probe uses it to tie a completion to the update attempt after it.
    int takeCompletedJobs(int *lastCompletedSeqNo);

    QList<KisRenderedDab> takeReadyDabs(bool returnMutableDabs = false, int oneTimeLimit = -1, bool *someDabsLeft = 0);

    /// Copies of the jobs that takeReadyDabs() has not returned yet, in order.
    /// Devices are not copied. lastTakenSeqNo receives the seqNo of the last
    /// job takeReadyDabs() returned, or -1.
    QList<KisDabRenderingJob> pendingJobsSnapshot(int *lastTakenSeqNo) const;

    bool hasPreparedDabs() const;

    void setCacheInterface(CacheInterface *interface);

    KisFixedPaintDeviceSP fetchCachedPaintDevice();

    void putResourcesToCache(KisDabCacheUtils::DabRenderingResources *resources);
    KisDabCacheUtils::DabRenderingResources* fetchResourcesFromCache();

    qreal averageExecutionTime() const;
    int averageDabSize() const;

    int testingGetQueueSize() const;

private:
    struct Private;
    const QScopedPointer<Private> m_d;
};

#endif // KISDABRENDERINGQUEUE_H
