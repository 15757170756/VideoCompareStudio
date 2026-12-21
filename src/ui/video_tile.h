#pragma once

#include "media/decoded_frame.h"
#include "media/media_types.h"
#include "render/view_transform.h"
#include "render/video_hud.h"
#include <functional>

#include <QFrame>

class QLabel;
class QPointF;
class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;

namespace vcs {

class D3D11Context;
class D3D11VideoWidget;

class VideoTile : public QFrame {
public:
    explicit VideoTile(int slotIndex, D3D11Context* context, QWidget* parent = nullptr);
    void clear();
    void setMedia(const MediaMetadata& metadata);
    void setDisplayName(const QString& name);
    void setFrame(const DecodedFramePtr& frame);
    void presentImmediately();
    void releasePresentation();
    void setPlaybackStatus(const QString& status);
    void setComparisonImage(const QImage& image);
    void setComparisonPair(const QImage& reference, const QImage& candidate,
                           int mode, double wipePosition, double overlayOpacity,
                           bool blinkShowCandidate,
                           ViewTransform referenceView = {}, ViewTransform candidateView = {});
    void clearComparisonPair();
    void clearComparisonImage();
    void setViewTransform(const ViewTransform& transform);
    ViewTransform viewTransform() const;
    void setFillMode(bool fill);
    void setBorderless(bool borderless);
    void setOverlayEnabled(bool enabled);
    void setPlaybackActive(bool active);
    void setHdrOutputPreference(int mode);
    bool hdrOutputActive() const;
    bool hdrOutputRejected() const;
    qint64 frameCount() const;
    QSize previewContentSize() const;
    VideoHudText hudText() const;
    QString scaleReadout() const;
    void setViewTransformCallback(std::function<void(int, const ViewTransform&)> callback);
    // Called with the slot index and a local file path when a video is dropped
    // onto this tile. Empty tiles show a drop hint and accept drag & drop.
    void setFileDropCallback(std::function<void(int, const QString&)> callback);
    void setClickCallback(std::function<void()> callback);
    void setPointerHoverCallback(std::function<void(const QPointF&, bool)> callback);
    bool sourcePixelAt(const QPointF& position, int* sourceX, int* sourceY) const;
    void setCompareSelected(bool selected);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void updateHudPrefix();
    void updateNativePreviewStatus();
    bool nativePreviewShown_ = false;
    bool overlayEnabled_ = true;
    bool vividStatisticsShown_ = false;
    bool nativeDoviRpuShown_ = false;
    int slotIndex_ = 0;
    QLabel* titleLabel_ = nullptr;
    D3D11VideoWidget* previewWidget_ = nullptr;
    QLabel* infoLabel_ = nullptr;
    QLabel* decoderStatusLabel_ = nullptr;
    int hdrPreference_ = 0; // 0=SDR, 2=scRGB, 3=HDR10
    int sourceWidth_ = 0;
    int sourceHeight_ = 0;
    QString displayName_;
    QString hudFileName_;
    QString lastPlaybackStatus_;
    std::function<void(int, const ViewTransform&)> viewTransformCallback_;
    std::function<void(int, const QString&)> fileDropCallback_;
};

} // namespace vcs
