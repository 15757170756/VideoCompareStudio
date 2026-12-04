#include "render/unified_grid_view.h"

extern "C" {
#include <libavutil/frame.h>
}

#include "render/d3d11_context.h"

#include <QColor>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFont>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>

#include <cmath>
#include <cstring>

namespace vcs {

UnifiedGridView::UnifiedGridView(D3D11Context* context, QWidget* parent)
    : QWidget(parent)
    , context_(context)
{
    setAttribute(Qt::WA_NativeWindow, true);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);
}

UnifiedGridView::~UnifiedGridView() = default;

void UnifiedGridView::layoutForCount(int count, int& columns, int& rows)
{
    switch (qBound(1, count, 8)) {
    case 1: columns = 1; rows = 1; break;
    case 2: columns = 2; rows = 1; break;
    case 3: columns = 3; rows = 1; break;
    case 4: columns = 2; rows = 2; break;
    case 5:
    case 6: columns = 3; rows = 2; break;
    default: columns = 4; rows = 2; break;
    }
}

void UnifiedGridView::setSoloTile(int slot)
{
    soloTile_ = slot >= 0 && slot < tileCount_ ? slot : -1;
    update();
}

QRect UnifiedGridView::tileRect(int slot) const
{
    if (slot < 0 || slot >= tileCount_) return {};
    if (soloTile_ >= 0) return slot == soloTile_ ? rect() : QRect();
    int columns, rows;
    layoutForCount(tileCount_, columns, rows);
    const int column = slot % columns;
    const int row = slot / columns;
    return QRect(column * width() / columns, row * height() / rows,
                 (column + 1) * width() / columns - column * width() / columns,
                 (row + 1) * height() / rows - row * height() / rows);
}

void UnifiedGridView::setTileCount(int count)
{
    const int nextCount = qBound(1, count, 8);
    for (int slot = nextCount; slot < tileCount_; ++slot) {
        clearTile(slot);
    }
    if (comparisonSlot_ >= nextCount) clearComparison();
    tileCount_ = nextCount;
    if (soloTile_ >= tileCount_) soloTile_ = -1;
    update();
}

void UnifiedGridView::setTileHardwareFrame(int slot, std::shared_ptr<const AVFrame> frame)
{
    if (slot < 0 || slot >= static_cast<int>(hardwareFrames_.size())) {
        return;
    }
    gpuPreviews_[slot].reset();
    if (hardwareFrames_[slot] != frame) convertedHardwareViews_[slot] = nullptr;
    if (!frame || frame->format != AV_PIX_FMT_D3D11 || !frame->data[0]) {
        hardwareFrames_[slot].reset();
        update();
        return;
    }
    hardwareFrames_[slot] = std::move(frame);
    images_[slot] = {};
    update();
}

void UnifiedGridView::setTileGpuPreview(int slot, DecodedFramePtr frame)
{
    if (slot < 0 || slot >= static_cast<int>(gpuPreviews_.size())) return;
    if (frame && !frame->nativeSdrPreview) return;
    images_[slot] = {};
    hardwareFrames_[slot].reset();
    convertedHardwareViews_[slot] = nullptr;
    gpuPreviews_[slot] = std::move(frame);
    update();
}

QSize UnifiedGridView::previewContentSize(int slot, const QSize& sourceSize) const
{
    if (sourceSize.isEmpty() || (soloTile_ >= 0 && soloTile_ != slot)) return {};
    int columns = 1, rows = 1;
    if (soloTile_ < 0) layoutForCount(tileCount_, columns, rows);
    const qreal dpr = devicePixelRatioF();
    const QSize cell(qRound(width() * dpr) / columns, qRound(height() * dpr) / rows);
    const auto aspectMode = fillMode_ ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
    return sourceSize.scaled(cell, aspectMode).boundedTo(sourceSize);
}

void UnifiedGridView::setTileImage(int slot, const QImage& image)
{
    if (slot < 0 || slot >= static_cast<int>(images_.size())) {
        return;
    }
    hardwareFrames_[slot].reset();
    convertedHardwareViews_[slot] = nullptr;
    gpuPreviews_[slot].reset();
    images_[slot] = image.format() == QImage::Format_ARGB32
        ? image : image.convertToFormat(QImage::Format_ARGB32);
    if (images_[slot].isNull()) {
        clearTile(slot);
        return;
    }
    update();
}

void UnifiedGridView::clearTile(int slot)
{
    if (slot < 0 || slot >= static_cast<int>(images_.size())) {
        return;
    }
    images_[slot] = {};
    hardwareFrames_[slot].reset();
    convertedHardwareViews_[slot] = nullptr;
    hardwareConverters_[slot].reset();
    convertedHardwareSizes_[slot] = {};
    gpuPreviews_[slot].reset();
    textures_[slot].Reset();
    views_[slot].Reset();
    textureWidths_[slot] = 0;
    textureHeights_[slot] = 0;
    tileHud_[slot] = {};
    setTileLabel(slot, {});
    update();
}

void UnifiedGridView::setTileHud(int slot, QString prefix, QSize source, bool playing, qint64 pts)
{
    if (slot < 0 || slot >= tileCount_) return;
    auto& hud = tileHud_[slot];
    const bool textChanged = hud.prefix != prefix || hud.source != source || hud.playing != playing;
    if (hud.playing != playing) {
        hud.samples = 0;
        hud.fps = 0;
        hud.rate.invalidate();
    }
    hud.prefix = std::move(prefix);
    hud.source = source;
    hud.playing = playing;
    hud.pts = pts;
    if (textChanged) update();
}

void UnifiedGridView::setOverlayEnabled(bool enabled)
{
    if (overlayEnabled_ == enabled) return;
    overlayEnabled_ = enabled;
    update();
}

void UnifiedGridView::setFillMode(bool fill)
{
    if (fillMode_ == fill) return;
    fillMode_ = fill;
    update();
}

void UnifiedGridView::setFullResolutionRoi(bool enabled)
{
    if (fullResolutionRoi_ == enabled) return;
    fullResolutionRoi_ = enabled;
    update();
}

void UnifiedGridView::setTileLabel(int slot, const QString& text)
{
    if (slot < 0 || slot >= static_cast<int>(labels_.size())) {
        return;
    }
    if (labels_[slot] == text) return;
    labels_[slot] = text;
    labelImages_[slot] = {};
    labelTextures_[slot].Reset();
    labelViews_[slot].Reset();
    labelWidths_[slot] = 0;
    labelHeights_[slot] = 0;
    update();
}

void UnifiedGridView::setComparisonPair(
    int slot, const QImage& reference, const QImage& candidate,
    int mode, double wipePosition, double overlayOpacity, bool blinkShowCandidate,
    ViewTransform referenceView, ViewTransform candidateView)
{
    comparisonReferenceTransform_ = referenceView;
    comparisonCandidateTransform_ = candidateView;
    if (slot < 0 || reference.isNull() || candidate.isNull()) {
        clearComparison();
        return;
    }
    comparisonSlot_ = slot;
    const bool highDepth = D3D11Compositor::fromCompareMode(mode) == D3D11Compositor::Mode::Difference
        && reference.format() == QImage::Format_RGBA64 && candidate.format() == QImage::Format_RGBA64
        && reference.size() == candidate.size();
    const auto format = highDepth ? QImage::Format_RGBA64 : QImage::Format_ARGB32;
    comparisonReference_ = reference.convertToFormat(format);
    comparisonCandidate_ = candidate.convertToFormat(format);
    if (comparisonCandidate_.size() != comparisonReference_.size()) {
        comparisonCandidate_ = comparisonCandidate_.scaled(
            comparisonReference_.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    comparisonMode_ = qBound(0, mode, 5);
    comparisonWipe_ = qBound(0.0, wipePosition, 1.0);
    comparisonOpacity_ = qBound(0.0, overlayOpacity, 1.0);
    comparisonBlink_ = blinkShowCandidate;
    update();
}

void UnifiedGridView::clearComparison()
{
    comparisonSlot_ = -1;
    comparisonReference_ = {};
    comparisonCandidate_ = {};
    comparisonReferenceView_.Reset();
    comparisonCandidateView_.Reset();
    comparisonReferenceTexture_.Reset();
    comparisonCandidateTexture_.Reset();
    comparisonTextureWidth_ = comparisonTextureHeight_ = 0;
    update();
}

void UnifiedGridView::setLinkedViews(bool linked)
{
    linkedViews_ = linked;
}

void UnifiedGridView::setViewTransform(int slot, const ViewTransform& transform)
{
    if (slot >= 0 && slot < static_cast<int>(viewTransforms_.size())) viewTransforms_[slot] = transform;
    update();
}

void UnifiedGridView::releasePresentation()
{
    for (int slot = 0; slot < static_cast<int>(images_.size()); ++slot) clearTile(slot);
    clearComparison();
    comparisonReferenceTexture_.Reset();
    comparisonReferenceView_.Reset();
    comparisonCandidateTexture_.Reset();
    comparisonCandidateView_.Reset();
    releaseSwapChain();
}

void UnifiedGridView::setDropHandler(std::function<void(int, const QStringList&)> handler)
{
    dropHandler_ = std::move(handler);
    setAcceptDrops(static_cast<bool>(dropHandler_));
}

void UnifiedGridView::dragEnterEvent(QDragEnterEvent* event)
{
    if (dropHandler_ && event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
        return;
    }
    QWidget::dragEnterEvent(event);
}

void UnifiedGridView::dropEvent(QDropEvent* event)
{
    if (!dropHandler_ || !event->mimeData()->hasUrls()) {
        QWidget::dropEvent(event);
        return;
    }
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            files.append(url.toLocalFile());
        }
    }
    if (!files.isEmpty()) {
        dropHandler_(tileAt(event->position().toPoint()), files);
        event->acceptProposedAction();
    }
}

void UnifiedGridView::releaseSwapChain()
{
    renderTargetView_.Reset();
    swapChain_.Reset();
}

ViewTransform UnifiedGridView::viewTransform(int slot) const
{
    if (slot < 0 || slot >= static_cast<int>(views_.size())) {
        return {};
    }
    return viewTransforms_[slot];
}

void UnifiedGridView::resetView(int slot)
{
    if (slot < 0 || slot >= static_cast<int>(views_.size())) {
        return;
    }
    viewTransforms_[slot] = {};
    if (linkedViews_) {
        for (int i = 0; i < tileCount_; ++i) {
            viewTransforms_[i] = {};
        }
    }
    update();
}

int UnifiedGridView::tileAt(const QPoint& position) const
{
    if (!rect().contains(position)) return -1;
    if (soloTile_ >= 0) return soloTile_;
    int columns, rows;
    layoutForCount(tileCount_, columns, rows);
    const int column = position.x() * columns / width();
    const int row = position.y() * rows / height();
    const int index = row * columns + column;
    return index < tileCount_ ? index : -1;
}

void UnifiedGridView::clampPan(ViewTransform& view) const
{
    const double limit = qMax(0.0, 0.5 - 0.5 / qMax(1.0, view.scale));
    view.panX = qBound(-limit, view.panX, limit);
    view.panY = qBound(-limit, view.panY, limit);
}

void UnifiedGridView::wheelEvent(QWheelEvent* event)
{
    const int slot = tileAt(event->position().toPoint());
    if (slot < 0) {
        event->ignore();
        return;
    }
    const double steps = event->angleDelta().y() / 120.0;
    if (steps == 0.0) {
        return;
    }
    ViewTransform& view = viewTransforms_[slot];
    view.scale = qBound(1.0, view.scale * std::pow(1.2, steps), 20.0);
    clampPan(view);
    if (linkedViews_) {
        for (int i = 0; i < tileCount_; ++i) {
            if (i != slot) {
                viewTransforms_[i] = view;
            }
        }
    }
    update();
    event->accept();
}

void UnifiedGridView::mousePressEvent(QMouseEvent* event)
{
    const int slot = tileAt(event->position().toPoint());
    if (slot < 0) {
        event->ignore();
        return;
    }
    if (event->button() == Qt::RightButton) {
        resetView(slot);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        lastDragPosition_ = event->position().toPoint();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void UnifiedGridView::mouseMoveEvent(QMouseEvent* event)
{
    if (!dragging_) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    const int slot = tileAt(event->position().toPoint());
    if (slot >= 0 && viewTransforms_[slot].scale > 1.0) {
        const QPoint delta = event->position().toPoint() - lastDragPosition_;
        ViewTransform& view = viewTransforms_[slot];
        view.panX -= static_cast<double>(delta.x()) / qMax(1, width());
        view.panY -= static_cast<double>(delta.y()) / qMax(1, height());
        clampPan(view);
        if (linkedViews_) {
            for (int i = 0; i < tileCount_; ++i) {
                if (i != slot) {
                    viewTransforms_[i] = view;
                }
            }
        }
        update();
    }
    lastDragPosition_ = event->position().toPoint();
    event->accept();
}

void UnifiedGridView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        dragging_ = false;
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

bool UnifiedGridView::ensureSwapChain()
{
    RECT client{};
    if (!context_ || !context_->device() || !GetClientRect(reinterpret_cast<HWND>(winId()), &client)) return false;
    const QSize physical(client.right - client.left, client.bottom - client.top);
    if (physical.isEmpty()) return false;
    if (swapChain_) {
        if (swapChainClientSize_ == physical) return true;
        context_->immediateContext()->OMSetRenderTargets(0, nullptr, nullptr);
        renderTargetView_.Reset();
        if (FAILED(swapChain_->ResizeBuffers(0, physical.width(), physical.height(), DXGI_FORMAT_UNKNOWN, 0))) {
            status_ = QStringLiteral("Unified grid: swap-chain resize failed");
            return false;
        }
        swapChainClientSize_ = physical;
        return true;
    }
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(context_->device()->QueryInterface(
            IID_PPV_ARGS(dxgiDevice.GetAddressOf())))
        || FAILED(dxgiDevice->GetAdapter(adapter.GetAddressOf()))
        || FAILED(adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf())))) {
        status_ = QStringLiteral("Unified grid: DXGI factory unavailable");
        return false;
    }
    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = static_cast<UINT>(physical.width());
    description.Height = static_cast<UINT>(physical.height());
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(factory->CreateSwapChainForHwnd(
            context_->device(), reinterpret_cast<HWND>(winId()), &description,
            nullptr, nullptr, swapChain_.GetAddressOf()))) {
        status_ = QStringLiteral("Unified grid: swap-chain creation failed");
        return false;
    }
    swapChainClientSize_ = physical;
    return true;
}

bool UnifiedGridView::createRenderTarget()
{
    if (renderTargetView_) {
        return true;
    }
    if (!swapChain_) {
        return false;
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(backBuffer.GetAddressOf())))
        || FAILED(context_->device()->CreateRenderTargetView(
            backBuffer.Get(), nullptr, renderTargetView_.GetAddressOf()))) {
        status_ = QStringLiteral("Unified grid: render target creation failed");
        return false;
    }
    return true;
}

bool UnifiedGridView::ensureTexture(int slot, const QImage& image)
{
    if (image.isNull() || !context_ || !context_->device()) {
        return false;
    }
    if (views_[slot] && textureWidths_[slot] == image.width()
        && textureHeights_[slot] == image.height()) {
        return true;
    }
    textures_[slot].Reset();
    views_[slot].Reset();
    D3D11_TEXTURE2D_DESC description{};
    description.Width = static_cast<UINT>(image.width());
    description.Height = static_cast<UINT>(image.height());
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(context_->device()->CreateTexture2D(
            &description, nullptr, textures_[slot].GetAddressOf()))
        || FAILED(context_->device()->CreateShaderResourceView(
            textures_[slot].Get(), nullptr, views_[slot].GetAddressOf()))) {
        status_ = QStringLiteral("Unified grid: tile texture creation failed");
        return false;
    }
    uploadedImageKeys_[slot] = 0;
    textureWidths_[slot] = image.width();
    textureHeights_[slot] = image.height();
    return true;
}

void UnifiedGridView::schedulePresentRetry()
{
    if (presentRetryPending_) return;
    presentRetryPending_ = true;
    QTimer::singleShot(2, Qt::PreciseTimer, this, [this] {
        presentRetryPending_ = false;
        if (isVisible()) update();
    });
}

void UnifiedGridView::paintEvent(QPaintEvent*)
{
    if (!context_ || !context_->isInitialized()) {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(14, 17, 22));
        painter.setPen(QColor(150, 160, 175));
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("Unified grid: no D3D11"));
        return;
    }
    std::unique_lock<std::recursive_mutex> lock(context_->immediateContextMutex(), std::try_to_lock);
    if (!lock.owns_lock()) {
        schedulePresentRetry();
        return;
    }
    if (!ensureSwapChain() || !createRenderTarget()) {
        return;
    }
    if (!compositorTried_) {
        compositorTried_ = true;
        QString error;
        if (!compositor_.initialize(context_->device(), &error)) {
            status_ = error;
            return;
        }
    }

    std::vector<D3D11Compositor::TileInput> tiles;
    tiles.reserve(static_cast<std::size_t>(tileCount_));
    for (int slot = 0; slot < tileCount_; ++slot) {
        if (soloTile_ >= 0 && slot != soloTile_) continue;
        if (gpuPreviews_[slot]) {
            const auto& preview = gpuPreviews_[slot];
            tiles.push_back({preview->nativeSdrPreview.get(), nullptr, false, preview->width, preview->height,
                             static_cast<float>(viewTransforms_[slot].scale),
                             static_cast<float>(viewTransforms_[slot].panX),
                             static_cast<float>(viewTransforms_[slot].panY)});
            continue;
        }
        if (const auto& frame = hardwareFrames_[slot]) {
            const QSize sourceSize(frame->width, frame->height);
            const auto fit = previewContentSize(slot, sourceSize);
            // Preserve sampling detail when zoomed while avoiding four full
            // RGB conversions for a downscaled, unzoomed grid.
            const double zoom = viewTransforms_[slot].scale;
            const QSize targetSize = fullResolutionRoi_ && zoom > 1.0001
                ? sourceSize : (fit * zoom).boundedTo(sourceSize);
            auto*& converted = convertedHardwareViews_[slot];
            if (!converted || convertedHardwareSizes_[slot] != targetSize) {
                converted = nullptr;
                QString error;
                if (hardwareConverters_[slot].convert(
                        context_->device(), context_->immediateContext(), frame.get(),
                        &converted, nullptr, nullptr, &error, targetSize)) {
                    convertedHardwareSizes_[slot] = targetSize;
                } else {
                    status_ = QStringLiteral("Unified grid: hardware frame conversion failed: %1").arg(error);
                }
            }
            if (converted) {
                tiles.push_back({converted, nullptr, false, sourceSize.width(), sourceSize.height(),
                                 static_cast<float>(viewTransforms_[slot].scale),
                                 static_cast<float>(viewTransforms_[slot].panX),
                                 static_cast<float>(viewTransforms_[slot].panY)});
                continue;
            }
        }
        const QImage& image = images_[slot];
        if (image.isNull() || !ensureTexture(slot, image)) {
            tiles.push_back({});
            continue;
        }
        if (uploadedImageKeys_[slot] != image.cacheKey()) {
            context_->immediateContext()->UpdateSubresource(
                textures_[slot].Get(), 0, nullptr, image.constBits(),
                static_cast<UINT>(image.bytesPerLine()), 0);
            uploadedImageKeys_[slot] = image.cacheKey();
        }
        tiles.push_back({views_[slot].Get(), nullptr, false, image.width(), image.height(),
                         static_cast<float>(viewTransforms_[slot].scale),
                         static_cast<float>(viewTransforms_[slot].panX),
                         static_cast<float>(viewTransforms_[slot].panY)});
    }

    int columns = 1;
    int rows = 1;
    if (soloTile_ < 0) layoutForCount(tileCount_, columns, rows);
    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(), clear);
    compositor_.composeGrid(context_->immediateContext(), tiles, columns, rows,
                            renderTargetView_.Get(), swapChainClientSize_.width(), swapChainClientSize_.height(), fillMode_);

    // Optional comparison override for one cell (Wipe/Overlay/Difference/...).
    if (soloTile_ < 0 && comparisonSlot_ >= 0 && comparisonSlot_ < tileCount_
        && !comparisonReference_.isNull() && !comparisonCandidate_.isNull()) {
        const int refWidth = comparisonReference_.width();
        const int refHeight = comparisonReference_.height();
        const bool highDepth = comparisonReference_.format() == QImage::Format_RGBA64;
        if (!comparisonReferenceView_ || !comparisonCandidateView_ || comparisonTextureWidth_ != refWidth
            || comparisonTextureHeight_ != refHeight || comparisonTextureHighDepth_ != highDepth) {
            comparisonReferenceTexture_.Reset();
            comparisonReferenceView_.Reset();
            comparisonCandidateTexture_.Reset();
            comparisonCandidateView_.Reset();
            D3D11_TEXTURE2D_DESC description{};
            description.Width = static_cast<UINT>(refWidth);
            description.Height = static_cast<UINT>(refHeight);
            description.MipLevels = 1;
            description.ArraySize = 1;
            description.Format = highDepth ? DXGI_FORMAT_R16G16B16A16_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
            description.SampleDesc.Count = 1;
            description.Usage = D3D11_USAGE_DEFAULT;
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(context_->device()->CreateTexture2D(
                    &description, nullptr, comparisonReferenceTexture_.GetAddressOf()))
                && SUCCEEDED(context_->device()->CreateShaderResourceView(
                    comparisonReferenceTexture_.Get(), nullptr,
                    comparisonReferenceView_.GetAddressOf()))
                && SUCCEEDED(context_->device()->CreateTexture2D(
                    &description, nullptr, comparisonCandidateTexture_.GetAddressOf()))
                && SUCCEEDED(context_->device()->CreateShaderResourceView(
                    comparisonCandidateTexture_.Get(), nullptr,
                    comparisonCandidateView_.GetAddressOf()))) {
                comparisonTextureWidth_ = refWidth;
                comparisonTextureHeight_ = refHeight;
                comparisonTextureHighDepth_ = highDepth;
                comparisonReferenceUploadKey_ = comparisonCandidateUploadKey_ = 0;
            }
        }
        if (comparisonReferenceView_ && comparisonCandidateView_) {
            const auto uploadIfChanged = [this](ID3D11Texture2D* texture, const QImage& image, qint64& key) {
                if (key == image.cacheKey()) return;
                context_->immediateContext()->UpdateSubresource(
                    texture, 0, nullptr, image.constBits(), static_cast<UINT>(image.bytesPerLine()), 0);
                key = image.cacheKey();
            };
            uploadIfChanged(comparisonReferenceTexture_.Get(), comparisonReference_, comparisonReferenceUploadKey_);
            uploadIfChanged(comparisonCandidateTexture_.Get(), comparisonCandidate_, comparisonCandidateUploadKey_);
            const int cellWidth = qMax(1, swapChainClientSize_.width() / columns);
            const int cellHeight = qMax(1, swapChainClientSize_.height() / rows);
            const int column = comparisonSlot_ % columns;
            const int row = comparisonSlot_ / columns;
            int viewX = column * cellWidth;
            int viewY = row * cellHeight;
            int viewWidth = cellWidth;
            int viewHeight = cellHeight;
            const double aspect = static_cast<double>(refWidth) / qMax(1, refHeight);
            const double cellAspect = static_cast<double>(cellWidth) / qMax(1, cellHeight);
            if (cellAspect > aspect) {
                viewWidth = qRound(cellHeight * aspect);
                viewX += (cellWidth - viewWidth) / 2;
            } else {
                viewHeight = qRound(cellWidth / aspect);
                viewY += (cellHeight - viewHeight) / 2;
            }
            D3D11Compositor::Params params;
            params.mode = D3D11Compositor::fromCompareMode(comparisonMode_);
            params.wipePosition = static_cast<float>(comparisonWipe_);
            params.overlayOpacity = static_cast<float>(comparisonOpacity_);
            params.blinkShowCandidate = comparisonBlink_;
            params.referenceCrop = comparisonReferenceTransform_.normalizedCrop();
            params.candidateCrop = comparisonCandidateTransform_.normalizedCrop();
            compositor_.compose(context_->immediateContext(), comparisonReferenceView_.Get(),
                                comparisonCandidateView_.Get(), renderTargetView_.Get(),
                                params, viewX, viewY, viewWidth, viewHeight);
        }
    }

    // HUD labels: rendered with QPainter into an RGBA image, uploaded and drawn
    // as an alpha-blended quad at the top of each cell.
    const int cellWidth = qMax(1, swapChainClientSize_.width() / columns);
    const int cellHeight = qMax(1, swapChainClientSize_.height() / rows);
    for (int slot = 0; overlayEnabled_ && slot < tileCount_; ++slot) {
        if (soloTile_ >= 0 && slot != soloTile_) continue;
        const auto& hud = tileHud_[slot];
        const qreal dpr = devicePixelRatioF();
        const int lineHeight = qMax(1, qRound(24 * dpr));
        const bool detailed = !hud.source.isEmpty();
        if (detailed) {
            QString title = hud.prefix;
            if (!hud.playing) title += QStringLiteral(" · paused");
            else if (hud.fps > 0) title += QStringLiteral(" · %1 fps").arg(hud.fps, 0, 'f', 1);
            const QSize area = hud.source.scaled(QSize(cellWidth, cellHeight), Qt::KeepAspectRatio);
            const double zoom = viewTransforms_[slot].scale;
            QString detail = QStringLiteral("%1×%2 → %3×%4 · %5% · %6×")
                .arg(hud.source.width()).arg(hud.source.height())
                .arg(area.width()).arg(area.height())
                .arg(100.0 * area.width() / hud.source.width(), 0, 'f', 0).arg(zoom, 0, 'f', 2);
            if (zoom > 1.0001) {
                detail += QStringLiteral(" · visible %1×%2")
                    .arg(qRound(hud.source.width() / zoom)).arg(qRound(hud.source.height() / zoom));
            }
            setTileLabel(slot, title + QLatin1Char('\n') + detail);
        }
        if (labels_[slot].isEmpty()) {
            continue;
        }
        const QSize labelSize(cellWidth, qMin(cellHeight, 2 * lineHeight));
        if (labelImages_[slot].size() != labelSize) {
            labelImages_[slot] = {};
            labelTextures_[slot].Reset();
            labelViews_[slot].Reset();
        }
        if (labelImages_[slot].isNull()) {
            QImage label(labelSize, QImage::Format_ARGB32);
            label.fill(Qt::transparent);
            QPainter painter(&label);
            painter.setPen(QColor(240, 245, 252));
            QFont font(QStringLiteral("Segoe UI"));
            font.setPixelSize(qMax(1, qRound(15 * dpr)));
            font.setWeight(QFont::DemiBold);
            painter.setFont(font);
            const int padding = qRound(8 * dpr);
            const int textWidth = qMax(1, cellWidth - padding * 2);
            painter.drawText(QRect(padding, 0, textWidth, lineHeight), Qt::AlignVCenter | Qt::AlignLeft,
                             painter.fontMetrics().elidedText(labels_[slot].section(QLatin1Char('\n'), 0, 0),
                                                              Qt::ElideRight, textWidth));
            if (detailed && labelSize.height() > lineHeight) {
                painter.setPen(QColor(176, 188, 204));
                font.setPixelSize(qMax(1, qRound(12 * dpr)));
                font.setWeight(QFont::Normal);
                painter.setFont(font);
                painter.drawText(QRect(padding, lineHeight, textWidth, lineHeight),
                                 Qt::AlignVCenter | Qt::AlignLeft,
                                 painter.fontMetrics().elidedText(labels_[slot].section(QLatin1Char('\n'), 1),
                                                                  Qt::ElideRight, textWidth));
            }
            painter.end();
            labelImages_[slot] = label;
        }
        if (!labelTextures_[slot]) {
            D3D11_TEXTURE2D_DESC description{};
            description.Width = static_cast<UINT>(labelImages_[slot].width());
            description.Height = static_cast<UINT>(labelImages_[slot].height());
            description.MipLevels = 1;
            description.ArraySize = 1;
            description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            description.SampleDesc.Count = 1;
            description.Usage = D3D11_USAGE_IMMUTABLE;
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA initial{};
            initial.pSysMem = labelImages_[slot].constBits();
            initial.SysMemPitch = static_cast<UINT>(labelImages_[slot].bytesPerLine());
            if (SUCCEEDED(context_->device()->CreateTexture2D(
                    &description, &initial, labelTextures_[slot].GetAddressOf()))
                && SUCCEEDED(context_->device()->CreateShaderResourceView(
                    labelTextures_[slot].Get(), nullptr,
                    labelViews_[slot].GetAddressOf()))) {
                labelWidths_[slot] = labelImages_[slot].width();
                labelHeights_[slot] = labelImages_[slot].height();
            } else {
                labelTextures_[slot].Reset();
                labelViews_[slot].Reset();
                continue;
            }
        }
        const int column = soloTile_ >= 0 ? 0 : slot % columns;
        const int row = soloTile_ >= 0 ? 0 : slot / columns;
        const int labelX = column * cellWidth;
        const int labelY = row * cellHeight;
        compositor_.drawOverlay(context_->immediateContext(), labelViews_[slot].Get(),
                                renderTargetView_.Get(), labelX, labelY,
                                labelWidths_[slot], labelHeights_[slot]);
    }

    {
        static const bool trace = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") != 0;
        QElapsedTimer timer;
        if (trace) timer.start();
        const HRESULT presentResult = swapChain_->Present(1, DXGI_PRESENT_DO_NOT_WAIT);
        const auto presentUs = trace ? timer.nsecsElapsed() / 1000 : 0;
        lock.unlock();
        if (presentResult == DXGI_ERROR_WAS_STILL_DRAWING) {
            // Let decoder workers use the immediate context while DXGI drains.
            schedulePresentRetry();
            return;
        }
        if (trace && presentResult == S_OK) {
            QString samples;
            for (int slot = 0; slot < tileCount_; ++slot) {
                if (soloTile_ >= 0 && soloTile_ != slot) continue;
                if (const auto& preview = gpuPreviews_[slot]) {
                    samples += QStringLiteral(" %1:%2:native").arg(slot).arg(preview->timelinePtsUs);
                } else if (tileHud_[slot].pts >= 0 && tiles[soloTile_ >= 0 ? 0 : slot].view) {
                    const auto route = convertedHardwareViews_[slot] ? QStringLiteral("d3d11")
                                                                      : QStringLiteral("fallback");
                    samples += QStringLiteral(" %1:%2:%3").arg(slot).arg(tileHud_[slot].pts).arg(route);
                }
            }
            qInfo("VCS_UNIFIED_PRESENT %lld%s", static_cast<long long>(presentUs), qPrintable(samples));
        }
        if (presentResult == S_OK) {
            ++frameCount_;
            for (int slot = 0; slot < tileCount_; ++slot) {
                if (soloTile_ >= 0 && slot != soloTile_) continue;
                auto& hud = tileHud_[slot];
                if (!hud.playing || hud.pts < 0 || hud.pts == hud.presentedPts) continue;
                hud.presentedPts = hud.pts;
                if (!hud.rate.isValid()) {
                    hud.rate.start();
                    continue;
                }
                ++hud.samples;
                const auto elapsed = hud.rate.elapsed();
                if (elapsed >= 500) {
                    hud.fps = 1000.0 * hud.samples / elapsed;
                    hud.samples = 0;
                    hud.rate.restart();
                }
            }
        }
        if (FAILED(presentResult)) {
            status_ = QStringLiteral("Unified grid: present failed");
            return;
        }
    }
    status_ = QStringLiteral("Unified grid: %1 tiles, %2x%3").arg(tileCount_).arg(columns).arg(rows);
}

void UnifiedGridView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    // Flip-model swap chains resize by recreation; keep it simple for now.
    releaseSwapChain();
    update();
}

bool UnifiedGridView::readBackBuffer(QImage& image)
{
    image = {};
    if (!context_ || !swapChain_) {
        return false;
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(backBuffer.GetAddressOf())))) {
        return false;
    }
    D3D11_TEXTURE2D_DESC description{};
    backBuffer->GetDesc(&description);
    description.Usage = D3D11_USAGE_STAGING;
    description.BindFlags = 0;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(context_->device()->CreateTexture2D(
            &description, nullptr, staging.GetAddressOf()))) {
        return false;
    }
    context_->immediateContext()->CopyResource(staging.Get(), backBuffer.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->immediateContext()->Map(
            staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }
    QImage result(static_cast<int>(description.Width), static_cast<int>(description.Height),
                  QImage::Format_ARGB32);
    for (UINT y = 0; y < description.Height; ++y) {
        std::memcpy(result.scanLine(static_cast<int>(y)),
                    static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch,
                    static_cast<size_t>(description.Width) * 4);
    }
    context_->immediateContext()->Unmap(staging.Get(), 0);
    image = result;
    return true;
}

} // namespace vcs
