#include "ui/video_tile.h"

#include "render/d3d11_context.h"
#include "render/d3d11_video_widget.h"

#include <QLabel>
#include <QSizePolicy>
#include <QVBoxLayout>
#include <utility>

namespace vcs {

VideoTile::VideoTile(int slotIndex, D3D11Context* context, QWidget* parent)
    : QFrame(parent), slotIndex_(slotIndex)
{
    setFrameShape(QFrame::StyledPanel);
    setStyleSheet(
        "QFrame { background: #171b22; border: 1px solid #343b46; border-radius: 5px; }"
        "QLabel { color: #d8dee9; border: none; }");

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(4);

    const QChar slot = QChar(static_cast<ushort>('A' + slotIndex_));
    titleLabel_ = new QLabel(QStringLiteral("%1  Empty slot").arg(slot), this);
    titleLabel_->setStyleSheet("font-weight: 600; color: #8fb8ff;");
    // Long file names and metadata must not force the tile (and therefore the
    // whole 2x4 grid) wider than the available window on high-DPI desktops.
    titleLabel_->setWordWrap(true);
    titleLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    titleLabel_->setMinimumWidth(0);
    layout->addWidget(titleLabel_);

    previewWidget_ = new D3D11VideoWidget(context, this);
    previewWidget_->setViewTransformCallback([this](const ViewTransform& transform) {
        if (viewTransformCallback_) {
            viewTransformCallback_(slotIndex_, transform);
        }
    });
    previewWidget_->setToolTip(
        "Mouse wheel: zoom · Drag: pan when zoomed · Right click: reset view");
    layout->addWidget(previewWidget_, 1);

    infoLabel_ = new QLabel("—", this);
    infoLabel_->setStyleSheet("color: #929cac; font-size: 10px;");
    infoLabel_->setWordWrap(true);
    infoLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    infoLabel_->setMinimumWidth(0);
    layout->addWidget(infoLabel_);
}

void VideoTile::clear()
{
    const QChar slot = QChar(static_cast<ushort>('A' + slotIndex_));
    titleLabel_->setText(QStringLiteral("%1  Empty slot").arg(slot));
    previewWidget_->setFrame({});
    infoLabel_->setText("—");
}

void VideoTile::setMedia(const MediaMetadata& metadata)
{
    const QChar slot = QChar(static_cast<ushort>('A' + slotIndex_));
    titleLabel_->setText(QStringLiteral("%1  %2").arg(slot, metadata.fileName));
    QString details = QStringLiteral("%1×%2 · %3 fps · %4 · %5 · %6-bit")
        .arg(metadata.width)
        .arg(metadata.height)
        .arg(metadata.frameRate, 0, 'f', 3)
        .arg(metadata.codecName)
        .arg(metadata.pixelFormat)
        .arg(metadata.bitDepth);
    if (metadata.variableFrameRate) {
        details += QStringLiteral(" · VFR");
    }
    if (metadata.isHdr) {
        details += QStringLiteral(" · HDR");
    }
    infoLabel_->setText(details);
    previewWidget_->setFrame({});
}

void VideoTile::setFrame(const DecodedFramePtr& frame)
{
    previewWidget_->setFrame(frame);
}

void VideoTile::setPlaybackStatus(const QString& status)
{
    if (!status.isEmpty()) {
        infoLabel_->setToolTip(status);
    }
}

void VideoTile::setComparisonImage(const QImage& image)
{
    previewWidget_->setComparisonImage(image);
}

void VideoTile::clearComparisonImage()
{
    previewWidget_->setComparisonImage({});
}

void VideoTile::setViewTransform(const ViewTransform& transform)
{
    previewWidget_->setViewTransform(transform, false);
}

ViewTransform VideoTile::viewTransform() const
{
    return previewWidget_->viewTransform();
}

void VideoTile::setViewTransformCallback(
    std::function<void(int, const ViewTransform&)> callback)
{
    viewTransformCallback_ = std::move(callback);
}

} // namespace vcs
