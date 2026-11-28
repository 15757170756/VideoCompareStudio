#pragma once

#include "media/decoded_frame.h"
#include "media/media_types.h"
#include "render/view_transform.h"

#include <QWidget>
#include <QVector>
#include <array>

namespace vcs {

class D3D11Context;
class VideoTile;

class VideoGrid : public QWidget {
    Q_OBJECT

public:
    explicit VideoGrid(D3D11Context* context, QWidget* parent = nullptr);
    void setMediaItems(const QVector<MediaMetadata>& items);
    void setFrame(int slotIndex, const DecodedFramePtr& frame);
    void setPlaybackStatus(int slotIndex, const QString& status);
    void setComparisonImage(int slotIndex, const QImage& image);
    void clearComparisonImages();
    void setABComparePair(int referenceSlot, int candidateSlot);
    void setABSwapActive(bool active);
    bool abSwapActive() const;
    void setLinkedViews(bool linked);
    bool linkedViews() const;
    void resetAllViews();
    void setViewTransform(int slotIndex, const ViewTransform& transform);
    ViewTransform viewTransform(int slotIndex) const;
    void clear();

private:
    void onTileViewTransformChanged(int slotIndex, const ViewTransform& transform);
    void refreshTileDisplay(int slotIndex);

    QVector<VideoTile*> tiles_;
    bool linkedViews_ = true;
    ViewTransform lastLinkedTransform_;
    std::array<DecodedFramePtr, 8> sourceFrames_{};
    std::array<QImage, 8> comparisonImages_{};
    int abReferenceSlot_ = 0;
    int abCandidateSlot_ = 1;
    bool abSwapActive_ = false;
    bool abSavedReferenceViewValid_ = false;
    ViewTransform abSavedReferenceView_;
};

} // namespace vcs
