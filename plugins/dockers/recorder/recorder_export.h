/*
 *  SPDX-FileCopyrightText: 2020 Dmitrii Utkin <loentar@gmail.com>
 *
 *  SPDX-License-Identifier: LGPL-2.1-only
 */

#ifndef RECORDER_EXPORT_H
#define RECORDER_EXPORT_H

#include <KisMediaEncoderPlatform.h>
#include "recorder_format.h"

#include <QDialog>

struct RecorderExportSettings;

class RecorderExport : public QDialog
{
    Q_OBJECT

public:
    explicit RecorderExport(RecorderExportSettings *s, QWidget *parent = nullptr);
    ~RecorderExport();

    void setup();

protected:
    void closeEvent(QCloseEvent *event) override;

private Q_SLOTS:
    void reject() override;

    // first page
    void onButtonBrowseDirectoryClicked();
    void onSpinInputFpsValueChanged(int value);
    void onSpinFpsValueChanged(int value);
    void onCheckResultPreviewToggled(bool checked);
    void onFirstFrameSecValueChanged(int value);
    void onCheckExtendResultToggled(bool checked);
    void onLastFrameSecValueChanged(int value);
    void onCheckResizeToggled(bool checked);
    void onSpinScaleWidthValueChanged(int value);
    void onSpinScaleHeightValueChanged(int value);
    void onButtonLockRatioToggled(bool checked);
    void onButtonLockFpsToggled(bool checked);
#ifndef KIS_ENCODES_VIDEO_IN_PROCESS
    void onButtonBrowseFfmpegClicked();
#endif
    void onComboProfileIndexChanged(int index);
    void onButtonEditProfileClicked();
#ifndef KIS_ENCODES_VIDEO_IN_PROCESS
    void onEditVideoPathChanged(const QString &videoFilePath);
    void onButtonBrowseExportClicked();
#endif
    void onButtonExportClicked();
    // second page
    void onButtonCancelClicked();
    // exporter
    void onExporterStarted();
    void onExporterFinished();
    void onExporterFinishedWithError(QString error);
    void onExporterProgressUpdated(int frameNo);
    // third page
    void onButtonWatchItClicked();
#ifndef KIS_ENCODES_VIDEO_IN_PROCESS
    void onButtonShowInFolderClicked();
#endif
    void onButtonRemoveSnapshotsClicked();
    void onButtonRestartClicked();
    void onCleanUpFinished();

#ifndef KIS_ENCODES_VIDEO_IN_PROCESS
private:
     bool eventFilter(QObject *obj, QEvent *event) override;
#endif

private:
    Q_DISABLE_COPY(RecorderExport)
    class Private;
    RecorderExportSettings *settings;
    QScopedPointer<Private> d;
};

#endif // RECORDER_EXPORT_H
