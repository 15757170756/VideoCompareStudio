#include "ui/ui_text.h"
#include "ui/video_tile.h"

#include "render/d3d11_context.h"
#include "render/d3d11_video_widget.h"

#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QLabel>
#include <QMimeData>
#include <QRegularExpression>
#include <QUrl>
#include <QVBoxLayout>
#include <utility>

namespace vcs {

VideoTile::VideoTile(int slotIndex, D3D11Context* context, QWidget* parent)
    : QFrame(parent), slotIndex_(slotIndex)
{
    setFrameShape(QFrame::NoFrame);
    setAcceptDrops(true);
    setBorderless(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->setSpacing(4);

    const QChar slot = QChar(static_cast<ushort>('A' + slotIndex_));
    titleLabel_ = new QLabel(QStringLiteral("%1  Empty slot").arg(slot), this);
    titleLabel_->setStyleSheet("font-weight: 600; color: #8fb8ff;");
    // Keep a visible 1x1 title label for accessibility/UI Automation only: the
    // real title is drawn inside the video HUD, and the label must not take
    // layout space or cover the picture.
    titleLabel_->setParent(this);
    titleLabel_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    titleLabel_->setStyleSheet("background: transparent; color: transparent;");
    titleLabel_->setGeometry(0, 0, 1, 1);
    titleLabel_->show();

    previewWidget_ = new D3D11VideoWidget(context, this);
    previewWidget_->setViewTransformCallback([this](const ViewTransform& transform) {
        if (viewTransformCallback_) {
            viewTransformCallback_(slotIndex_, transform);
        }
    });
    previewWidget_->setToolTip(QString());
    layout->addWidget(previewWidget_, 1);

    infoLabel_ = new QLabel(uiText("Drop a video file here"), this);
    infoLabel_->setStyleSheet("color: #929cac; font-size: 10px;");
    infoLabel_->setParent(this);
    infoLabel_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    infoLabel_->setStyleSheet("background: transparent; color: transparent;");
    infoLabel_->setGeometry(0, 0, 1, 1);
    infoLabel_->show();

    decoderStatusLabel_ = new QLabel("Decoder: idle", this);
    decoderStatusLabel_->setStyleSheet("color: #929cac; font-size: 10px;");
    decoderStatusLabel_->setToolTip("Drop a video file on this tile, or use Add videos.");
    decoderStatusLabel_->setParent(this);
    decoderStatusLabel_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    decoderStatusLabel_->setStyleSheet("background: transparent; color: transparent;");
    decoderStatusLabel_->setGeometry(1, 0, 1, 1);
    decoderStatusLabel_->show();
}

void VideoTile::setFileDropCallback(std::function<void(int, const QString&)> callback)
{
    fileDropCallback_ = std::move(callback);
}

void VideoTile::setClickCallback(std::function<void()> callback)
{
    previewWidget_->setClickCallback(std::move(callback));
}

void VideoTile::setPointerHoverCallback(std::function<void(const QPointF&, bool)> callback)
{
    previewWidget_->setPointerHoverCallback(std::move(callback));
}

bool VideoTile::sourcePixelAt(const QPointF& position, int* sourceX, int* sourceY) const
{
    return previewWidget_->sourcePixelAt(position, sourceX, sourceY);
}

void VideoTile::setCompareSelected(bool selected)
{
    previewWidget_->setCompareSelected(selected);
}

void VideoTile::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
        return;
    }
    event->ignore();
}

void VideoTile::dragMoveEvent(QDragMoveEvent* event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
        return;
    }
    event->ignore();
}

void VideoTile::dropEvent(QDropEvent* event)
{
    if (!event->mimeData() || !event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    for (const QUrl& url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) {
            continue;
        }
        const QString path = url.toLocalFile();
        if (QFileInfo(path).isFile() && fileDropCallback_) {
            fileDropCallback_(slotIndex_, path);
            event->acceptProposedAction();
            return;
        }
    }
    event->ignore();
}

void VideoTile::updateHudPrefix()
{
    const QChar slot(static_cast<ushort>('A' + slotIndex_));
    previewWidget_->setHudText(slot, hudText());
}

void VideoTile::setDisplayName(const QString& name)
{
    if (displayName_ == name) return;
    displayName_ = name;
    updateHudPrefix();
}

void VideoTile::releasePresentation()
{
    previewWidget_->releasePresentation();
}

void VideoTile::setBorderless(bool borderless)
{
    const QString frame = borderless
        ? QStringLiteral("QFrame { background: #171b22; border: none; }")
        : QStringLiteral("QFrame { background: #171b22; border: 1px solid #343b46; border-radius: 5px; }");
    setStyleSheet(frame + QStringLiteral("QLabel { color: #d8dee9; border: none; }"));
}

VideoHudText VideoTile::hudText() const
{
    const QChar slot(static_cast<ushort>('A' + slotIndex_));
    QString status = decoderStatusLabel_ ? decoderStatusLabel_->text().trimmed() : QString();
    if (status == QStringLiteral("Decoder: idle") || status == QStringLiteral("Decoder: waiting")) {
        status.clear();
    }
    if (status.size() > 34) {
        status = status.left(31) + QChar(0x2026);
    }
    return {hudFileName_.isEmpty() ? QString(slot) : hudFileName_,
        hudFileName_.isEmpty() ? QString() : displayName_, status};
}

void VideoTile::clear()
{
    hudFileName_.clear();
    const QChar slot = QChar(static_cast<ushort>('A' + slotIndex_));
    titleLabel_->setText(QStringLiteral("%1  Empty slot").arg(slot));
    sourceWidth_ = 0;
    sourceHeight_ = 0;
    previewWidget_->setFrame({});
    infoLabel_->setText(uiText("Drop a video file here"));
    infoLabel_->setToolTip(QString());
    decoderStatusLabel_->setText("Decoder: idle");
    decoderStatusLabel_->setStyleSheet("color: #929cac; font-size: 10px;");
    decoderStatusLabel_->setToolTip(QString());
    lastPlaybackStatus_.clear();
    nativePreviewShown_ = vividStatisticsShown_ = nativeDoviRpuShown_ = false;
    setAccessibleName(titleLabel_->text());
    updateHudPrefix();
}

void VideoTile::setMedia(const MediaMetadata& metadata)
{
    hudFileName_ = metadata.fileName;
    const QChar slot = QChar(static_cast<ushort>('A' + slotIndex_));
    sourceWidth_ = metadata.width;
    sourceHeight_ = metadata.height;
    if (previewWidget_) {
        previewWidget_->setMediaFrameRate(metadata.frameRate, metadata.variableFrameRate);
    }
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
    decoderStatusLabel_->setText("Decoder: waiting");
    decoderStatusLabel_->setStyleSheet("color: #929cac; font-size: 10px;");
    decoderStatusLabel_->setToolTip("Waiting for decoder initialization and first-frame validation.");
    lastPlaybackStatus_.clear();
    nativePreviewShown_ = vividStatisticsShown_ = nativeDoviRpuShown_ = false;
    previewWidget_->setFrame({});
    setAccessibleName(titleLabel_->text());
    updateHudPrefix();
}

void VideoTile::setFrame(const DecodedFramePtr& frame)
{
    if (previewWidget_) {
        auto mode = D3D11VideoWidget::DisplayOutput::Sdr;
        if (frame && frame->toneMappedHdr10 && hdrPreference_ >= 2) {
            mode = hdrPreference_ == 2 ? D3D11VideoWidget::DisplayOutput::ScRgb
                                       : D3D11VideoWidget::DisplayOutput::Hdr10;
        }
        previewWidget_->setOutputMode(mode);
    }
    previewWidget_->setFrame(frame);
    const bool native = frame && frame->nativeSdrPreview;
    const bool vivid = native && frame->vividStatisticsUsed;
    const bool dovi = native && frame->nativeDoviRpuUsed;
    if (native != nativePreviewShown_ || vivid != vividStatisticsShown_ || dovi != nativeDoviRpuShown_) {
        nativePreviewShown_ = native;
        vividStatisticsShown_ = vivid;
        nativeDoviRpuShown_ = dovi;
        updateNativePreviewStatus();
        updateHudPrefix();
    }
}

void VideoTile::updateNativePreviewStatus()
{
    const QString nativeMarker = QStringLiteral(" · native libplacebo");
    const QString vividMarker = QStringLiteral(" · CUVA stats applied");
    QString text = decoderStatusLabel_->text();
    const QString doviMarker = QStringLiteral(" · DV RPU applied on GPU");
    text.remove(nativeMarker).remove(vividMarker).remove(doviMarker);
    if (nativePreviewShown_) text += nativeMarker;
    if (vividStatisticsShown_) text += vividMarker;
    if (nativeDoviRpuShown_) text += doviMarker;
    decoderStatusLabel_->setText(text);
}

void VideoTile::setOverlayEnabled(bool enabled)
{
    overlayEnabled_ = enabled;
    if (previewWidget_) previewWidget_->setOverlayEnabled(enabled);
}

void VideoTile::setPlaybackActive(bool active)
{
    if (previewWidget_) previewWidget_->setPlaybackActive(active);
}

QSize VideoTile::previewContentSize() const
{
    if (!previewWidget_) return {};
    const QSize hint = previewWidget_->contentSizeHint();
    if (!hint.isEmpty() || sourceWidth_ <= 0 || sourceHeight_ <= 0) return hint;
    // The first decode precedes swap-chain creation. Size the HDR preview
    // from the probed raster and physical widget size until a frame exists.
    const QSize viewport = previewWidget_->size() * previewWidget_->devicePixelRatioF();
    const QSize source(sourceWidth_, sourceHeight_);
    const auto fit = previewWidget_->fillMode() ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
    const QSize scaled = source.scaled(viewport, fit);
    return {scaled.width() & ~1, scaled.height() & ~1};
}

void VideoTile::presentImmediately()
{
    if (previewWidget_) previewWidget_->presentImmediately();
}

void VideoTile::setPlaybackStatus(const QString& status)
{
    if (status.isEmpty() || status == lastPlaybackStatus_) {
        return;
    }
    lastPlaybackStatus_ = status;
    infoLabel_->setToolTip(status);

    const auto has = [&status](const char* text) {
        return status.contains(QString::fromLatin1(text), Qt::CaseInsensitive);
    };

    if (has("D3D11VA decode active")) {
        decoderStatusLabel_->setText(uiText("GPU decode · D3D11VA"));
    } else if (has("Software decode active")) {
        decoderStatusLabel_->setText(uiText("CPU decode · software"));
    } else if (has("Proxy decode active")) {
        decoderStatusLabel_->setText(uiText("Proxy preview"));
    } else if (has("failed") || has("error")) {
        decoderStatusLabel_->setText(uiText("Decoder error · see details"));
    } else if (has("End of file") || has("Decoder stopped")) {
        // Keep the last known decode path visible.
    } else {
        decoderStatusLabel_->setText(status.left(72));
    }

    // The decode status doubles as the only always-visible HDR state. Keep the
    // compact marker here; the tooltip carries the full detail line.
    if (status.contains(QStringLiteral("HDR→SDR"))) {
        decoderStatusLabel_->setText(
            decoderStatusLabel_->text() + QStringLiteral(" · HDR→SDR"));
    } else if (status.contains(QStringLiteral("HDR tone map unavailable"))) {
        decoderStatusLabel_->setText(
            decoderStatusLabel_->text() + QStringLiteral(" · HDR unmapped"));
    }
    const auto dvProfile = QRegularExpression(QStringLiteral(R"(\bDV P\d+(?:\.\d+)?\b)")).match(status);
    if (dvProfile.hasMatch() && !decoderStatusLabel_->text().contains(dvProfile.captured())) {
        decoderStatusLabel_->setText(decoderStatusLabel_->text() + QStringLiteral(" · ") + dvProfile.captured());
    }
    if (status.contains(QStringLiteral("CUVA"))
        && !decoderStatusLabel_->text().contains(QStringLiteral("CUVA"))) {
        decoderStatusLabel_->setText(
            decoderStatusLabel_->text() + QStringLiteral(" · CUVA"));
    } else if (status.contains(QStringLiteral("HDR10+"))
               && !decoderStatusLabel_->text().contains(QStringLiteral("HDR10+"))) {
        decoderStatusLabel_->setText(
            decoderStatusLabel_->text() + QStringLiteral(" · HDR10+"));
    }
    updateNativePreviewStatus();
    updateHudPrefix();
}

void VideoTile::setComparisonImage(const QImage& image)
{
    previewWidget_->setComparisonImage(image);
}

void VideoTile::clearComparisonImage()
{
    previewWidget_->setComparisonImage({});
    previewWidget_->clearComparisonPair();
}

void VideoTile::setComparisonPair(
    const QImage& reference, const QImage& candidate,
    int mode, double wipePosition, double overlayOpacity, bool blinkShowCandidate,
    ViewTransform referenceView, ViewTransform candidateView)
{
    if (previewWidget_) {
        previewWidget_->setComparisonPair(
            reference, candidate, mode, wipePosition, overlayOpacity, blinkShowCandidate, referenceView, candidateView);
    }
}

void VideoTile::clearComparisonPair()
{
    if (previewWidget_) {
        previewWidget_->clearComparisonPair();
    }
}

void VideoTile::setViewTransform(const ViewTransform& transform)
{
    previewWidget_->setViewTransform(transform, false);
}

void VideoTile::setFillMode(bool fill)
{
    if (previewWidget_) {
        previewWidget_->setFillMode(fill);
    }
}

void VideoTile::setHdrOutputPreference(int mode)
{
    if (hdrPreference_ != mode && previewWidget_) previewWidget_->clearHdrOutputRejection();
    hdrPreference_ = mode;
    if (mode < 2 && previewWidget_) {
        previewWidget_->setOutputMode(D3D11VideoWidget::DisplayOutput::Sdr);
    }
}

qint64 VideoTile::frameCount() const
{
    return previewWidget_ ? previewWidget_->frameCount() : 0;
}

bool VideoTile::hdrOutputActive() const
{
    return previewWidget_ && (previewWidget_->hdr10Active() || previewWidget_->scrgbActive());
}

bool VideoTile::hdrOutputRejected() const
{
    return previewWidget_ && previewWidget_->hdrOutputRejected();
}

QString VideoTile::scaleReadout() const
{
    if (sourceWidth_ <= 0 || sourceHeight_ <= 0 || !previewWidget_) {
        return QStringLiteral("%1  no source").arg(QChar(static_cast<ushort>('A' + slotIndex_)));
    }
    const int boxWidth = previewWidget_->width();
    const int boxHeight = previewWidget_->height();
    if (boxWidth <= 0 || boxHeight <= 0) {
        return QString();
    }
    const double sourceAspect = static_cast<double>(sourceWidth_) / sourceHeight_;
    const double boxAspect = static_cast<double>(boxWidth) / boxHeight;
    int contentWidth = boxWidth;
    int contentHeight = boxHeight;
    if (boxAspect > sourceAspect) {
        contentWidth = qRound(boxHeight * sourceAspect);
    } else {
        contentHeight = qRound(boxWidth / sourceAspect);
    }
    const double percent = 100.0 * contentWidth / sourceWidth_;
    const double zoom = previewWidget_->viewTransform().scale;
    QString text = QStringLiteral("%1  %2×%3 → %4×%5 · %6% · %7×")
        .arg(QChar(static_cast<ushort>('A' + slotIndex_)))
        .arg(sourceWidth_)
        .arg(sourceHeight_)
        .arg(contentWidth)
        .arg(contentHeight)
        .arg(percent, 0, 'f', 1)
        .arg(zoom, 0, 'f', 2);
    if (zoom > 1.0001) {
        text += QStringLiteral(" · visible %1×%2")
            .arg(qMax(1, qRound(sourceWidth_ / zoom)))
            .arg(qMax(1, qRound(sourceHeight_ / zoom)));
    }
    return text;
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
