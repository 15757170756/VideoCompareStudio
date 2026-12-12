#pragma once

#include "media/media_types.h"

#include <QWidget>
#include <QVector>
#include <array>

class QComboBox;
class QLabel;
class QSpinBox;
class QSlider;
class QCheckBox;
class QTableWidget;

namespace vcs {

class InspectorPanel : public QWidget {
    Q_OBJECT

public:
    explicit InspectorPanel(QWidget* parent = nullptr);
    void setSourceCount(int count);
    // Per-slot metadata; empty slots keep their spin box disabled and their
    // color-table row blank.
    void setSlotMedia(const std::array<MediaMetadata, 8>& media,
                      const std::array<bool, 8>& loaded);
    void setLinkViews(bool linked);
    void setDisplayHdrInfo(const QString& text, bool hdrAvailable);
    QVector<qint64> startFrameValues() const;
    void resetStartFrameValues();
    void setCompareSlots(int reference, int target);

signals:
    void startFramesApplyRequested(const QVector<qint64>& frameNumbers);
    void compareSettingsChanged(int mode, int referenceSlot, int targetSlot,
                                 double wipePosition, double overlayOpacity);
    void linkViewsChanged(bool linked);
    void resetViewsRequested();
    void fullResolutionRoiChanged(bool enabled);
    void abFlickerEnabledChanged(bool enabled);
    void abPreviewChanged(bool enabled);
    void hdrSettingsChanged(int outputMode, int targetPeakNits, int toneMapMode);

private:
    void emitCompareSettings();
    void emitHdrSettings();

    QComboBox* compareMode_ = nullptr;
    QComboBox* referenceSource_ = nullptr;
    QComboBox* targetSource_ = nullptr;
    QCheckBox* abFlickerCheck_ = nullptr;
    QCheckBox* abPreviewCheck_ = nullptr;
    QLabel* sourceCountLabel_ = nullptr;
    QSlider* wipeSlider_ = nullptr;
    QSlider* opacitySlider_ = nullptr;
    QVector<QSpinBox*> startFrameSpins_;
    QCheckBox* linkViewsCheck_ = nullptr;
    QLabel* displayHdrLabel_ = nullptr;
    QComboBox* hdrOutput_ = nullptr;
    QComboBox* toneMap_ = nullptr;
    QSpinBox* targetPeak_ = nullptr;
    QLabel* hdrStatusLabel_ = nullptr;
    QTableWidget* colorSourceTable_ = nullptr;
};

} // namespace vcs
