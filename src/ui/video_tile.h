#pragma once

#include "media/decoded_frame.h"
#include "media/media_types.h"
#include "render/view_transform.h"
#include <functional>

#include <QFrame>

class QLabel;

namespace vcs {

class D3D11Context;
class D3D11VideoWidget;

class VideoTile : public QFrame {
public:
    explicit VideoTile(int slotIndex, D3D11Context* context, QWidget* parent = nullptr);
    void clear();
    void setMedia(const MediaMetadata& metadata);
    void setFrame(const DecodedFramePtr& frame);
    void setPlaybackStatus(const QString& status);
    void setComparisonImage(const QImage& image);
    void clearComparisonImage();
    void setViewTransform(const ViewTransform& transform);
    ViewTransform viewTransform() const;
    void setViewTransformCallback(std::function<void(int, const ViewTransform&)> callback);

private:
    int slotIndex_ = 0;
    QLabel* titleLabel_ = nullptr;
    D3D11VideoWidget* previewWidget_ = nullptr;
    QLabel* infoLabel_ = nullptr;
    QLabel* decoderStatusLabel_ = nullptr;
    QString lastPlaybackStatus_;
    std::function<void(int, const ViewTransform&)> viewTransformCallback_;
};

} // namespace vcs
