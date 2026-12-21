#pragma once

#include "media/decoded_frame.h"
#include "media/media_types.h"
#include "render/view_transform.h"
#include "render/video_hud.h"

#include <QWidget>
#include <QPointF>
#include <QVector>
#include <array>

namespace vcs {

class D3D11Context;
class VideoTile;

class VideoGrid : public QWidget {
    Q_OBJECT

public:
    explicit VideoGrid(D3D11Context* context, QWidget* parent = nullptr);
    // Shows the first count tiles with a layout that expands with the source
    // count (1: 1x1, 2: 1x2, 3: 1x3, 4: 2x2, 5-6: 2x3, 7-8: 2x4).
    void setActiveTileCount(int count);
    void setSoloTile(int slot);
    void setFullscreen(bool fullscreen);
    void releasePresentation();
    QRect tileRect(int slot) const;
    int activeTileCount() const;
    void setTileMedia(int slotIndex, const MediaMetadata& metadata);
    void setTileDisplayName(int slotIndex, const QString& name);
    void clearTile(int slotIndex);
    void setFrame(int slotIndex, const DecodedFramePtr& frame);
    void presentImmediately(int slotIndex);
    void setPlaybackStatus(int slotIndex, const QString& status);
    void setComparisonImage(int slotIndex, const QImage& image);
    void setComparisonPair(int slotIndex, const QImage& reference,
                           const QImage& candidate, int mode, double wipePosition,
                           double overlayOpacity, bool blinkShowCandidate,
                           ViewTransform referenceView = {}, ViewTransform candidateView = {});
    void clearComparisonImages();
    void setABComparePair(int referenceSlot, int candidateSlot);
    void setCompareSelection(int first, int second);
    void setABSwapActive(bool active);
    bool abSwapActive() const;
    void setLinkedViews(bool linked);
    bool linkedViews() const;
    void resetAllViews();
    void setViewTransform(int slotIndex, const ViewTransform& transform);
    void setFillMode(bool fill);
    void setOverlayEnabled(bool enabled);
    void setPlaybackActive(int slotIndex, bool active);
    void setPointerHoverCallback(std::function<void(int, const QPointF&, bool)> callback);
    bool sourcePixelAt(int slotIndex, const QPointF& position, int* sourceX, int* sourceY) const;
    void setTileHdrOutputPreference(int slotIndex, int mode);
    int hdrActiveCount() const;
    bool anyHdrOutputRejected() const;
    qint64 frameCount() const;
    QSize previewContentSize(int slotIndex) const;
    VideoHudText tileHudText(int slotIndex) const;
    ViewTransform viewTransform(int slotIndex) const;
    void clear();

signals:
    // Emitted when a local video file is dropped onto a tile.
    void fileDropped(int slotIndex, const QString& path);
    void viewTransformReadout(const QString& text);
    void tileClicked(int slot);

private:
    int soloTile_ = -1;
    ViewTransform comparisonReferenceTransform_;
    ViewTransform comparisonCandidateTransform_;
    void onTileViewTransformChanged(int slotIndex, const ViewTransform& transform);
    void refreshTileDisplay(int slotIndex);

    QVector<VideoTile*> tiles_;
    int activeTileCount_ = 2;
    bool linkedViews_ = true;
    bool fullscreen_ = false;
    bool fillMode_ = false;
    bool overlayEnabled_ = true;
    bool gpuComparisonActive_ = false;
    int gpuComparisonSlot_ = -1;
    QImage gpuComparisonReference_;
    QImage gpuComparisonCandidate_;
    double gpuComparisonWipe_ = 0.5;
    int gpuComparisonMode_ = 2;
    double gpuComparisonOpacity_ = 0.5;
    bool gpuComparisonBlink_ = false;
    ViewTransform lastLinkedTransform_;
    std::array<DecodedFramePtr, 8> sourceFrames_{};
    std::array<QImage, 8> comparisonImages_{};
    int abReferenceSlot_ = 0;
    int abCandidateSlot_ = 1;
    bool abSwapActive_ = false;
    std::function<void(int, const QPointF&, bool)> pointerHoverCallback_;
    bool abSavedReferenceViewValid_ = false;
    ViewTransform abSavedReferenceView_;
};

} // namespace vcs
