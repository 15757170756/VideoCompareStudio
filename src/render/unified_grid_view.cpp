#include "render/unified_grid_view.h"
#include "render/comparison_border.h"
#include <QApplication>
#include "ui/ui_text.h"

extern "C" {
#include <libavutil/frame.h>
}

#include "render/d3d11_context.h"
#include "render/playback_trace.h"
#include "render/view_geometry.h"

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
#include <QtConcurrent/QtConcurrentRun>

#include <cmath>
#include <cstring>
#include <cstdint>

namespace vcs {

UnifiedGridView::UnifiedGridView(D3D11Context* context, QWidget* parent)
    : QWidget(parent)
    , context_(context)
{
    setAttribute(Qt::WA_NativeWindow, true);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);
    presentRetryTimer_.setSingleShot(true);
    presentRetryTimer_.setTimerType(Qt::PreciseTimer);
    presentRetryTimer_.setInterval(2);
    connect(&presentRetryTimer_, &QTimer::timeout, this, &UnifiedGridView::presentVideoFrames);
}

UnifiedGridView::~UnifiedGridView()
{
    if (!bufferedPresentTrace_.isEmpty()) {
        qInfo("%s", bufferedPresentTrace_.constData());
    }
}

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

QRect UnifiedGridView::gridContentRect(
    const QSize& target, int columns, int rows, const QSize& fallbackSource) const
{
    const QRect full(QPoint(0, 0), target);
    if (fillMode_ || soloTile_ >= 0 || columns <= 0 || rows <= 0 || target.isEmpty()) return full;
    QSize anchor;
    for (int slot = 0; slot < tileCount_; ++slot) {
        if (!tileHud_[slot].source.isEmpty()) {
            anchor = tileHud_[slot].source;
            break;
        }
    }
    if (anchor.isEmpty()) anchor = fallbackSource;
    if (anchor.isEmpty() || anchor.height() <= 0) return full;
    const double aspect = static_cast<double>(anchor.width()) / anchor.height();
    const int maxCellW = qMax(1, target.width() / columns);
    const int maxCellH = qMax(1, target.height() / rows);
    int cellW = maxCellW;
    int cellH = qRound(cellW / aspect);
    if (cellH > maxCellH) {
        cellH = maxCellH;
        cellW = qRound(cellH * aspect);
    }
    cellW = qMax(1, cellW);
    cellH = qMax(1, cellH);
    // Use exact multiples so the per-cell rounding in gridCellRect cannot
    // leave a hairline between adjacent pictures.
    const int contentW = qMin(target.width(), cellW * columns);
    const int contentH = qMin(target.height(), cellH * rows);
    return QRect((target.width() - contentW) / 2, (target.height() - contentH) / 2,
                 contentW, contentH);
}

QRect UnifiedGridView::tileRect(int slot) const
{
    if (slot < 0 || slot >= tileCount_) return {};
    if (soloTile_ >= 0) return slot == soloTile_ ? rect() : QRect();
    int columns, rows;
    layoutForCount(tileCount_, columns, rows);
    const QRect content = gridContentRect(size(), columns, rows);
    QRect cell = D3D11Compositor::gridCellRect(content.size(), columns, rows, slot);
    cell.translate(content.topLeft());
    return cell;
}

bool UnifiedGridView::sourcePixelAt(const QPointF& position, int* slot, int* sourceX, int* sourceY) const
{
    if (!slot || !sourceX || !sourceY || swapChainClientSize_.isEmpty()) return false;
    const int hit = tileAt(position.toPoint());
    if (hit < 0) return false;
    const QSize source = tileHud_[hit].source;
    if (source.isEmpty()) return false;
    const double scaleX = double(swapChainClientSize_.width()) / qMax(1, width());
    const double scaleY = double(swapChainClientSize_.height()) / qMax(1, height());
    const QPointF physical(position.x() * scaleX, position.y() * scaleY);
    if (soloTile_ >= 0 && hit != soloTile_) return false;
    int columns = 1, rows = 1;
    if (soloTile_ < 0) layoutForCount(tileCount_, columns, rows);
    const QRect content = gridContentRect(swapChainClientSize_, columns, rows);
    const QRect cellRect = D3D11Compositor::gridCellRect(
        content.size(), columns, rows, soloTile_ >= 0 ? 0 : hit).translated(content.topLeft());
    const QPointF origin(cellRect.topLeft());
    const QSizeF cell(cellRect.size());
    int x = 0, y = 0;
    if (!mapViewPointToSourcePixel(physical - origin, cell, source, viewTransforms_[hit],
                                   fillMode_, &x, &y)) {
        return false;
    }
    *slot = hit;
    *sourceX = x;
    *sourceY = y;
    return true;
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

void UnifiedGridView::setTileHardwareFrame(int slot, std::shared_ptr<const AVFrame> frame, bool requestPaint)
{
    if (slot < 0 || slot >= static_cast<int>(hardwareFrames_.size())) {
        return;
    }
    gpuPreviews_[slot].reset();
    if (hardwareFrames_[slot] != frame) convertedHardwareViews_[slot] = nullptr;
    if (!frame || frame->format != AV_PIX_FMT_D3D11 || !frame->data[0]) {
        hardwareFrames_[slot].reset();
        p010Sources_[slot] = {};
        if (requestPaint) update();
        return;
    }
    hardwareFrames_[slot] = std::move(frame);
    images_[slot] = {};
    if (requestPaint) update();
}

void UnifiedGridView::setTileGpuPreview(int slot, DecodedFramePtr frame, bool requestPaint)
{
    if (slot < 0 || slot >= static_cast<int>(gpuPreviews_.size())) return;
    if (frame && !frame->nativeSdrPreview) return;
    images_[slot] = {};
    hardwareFrames_[slot].reset();
    if (p010Sources_[slot].texture) p010Sources_[slot] = {};
    convertedHardwareViews_[slot] = nullptr;
    gpuPreviews_[slot] = std::move(frame);
    if (requestPaint) update();
}

QSize UnifiedGridView::previewContentSize(int slot, const QSize& sourceSize) const
{
    if (sourceSize.isEmpty() || (soloTile_ >= 0 && soloTile_ != slot)) return {};
    int columns = 1, rows = 1;
    if (soloTile_ < 0) layoutForCount(tileCount_, columns, rows);
    const qreal dpr = devicePixelRatioF();
    const QSize target(qRound(width() * dpr), qRound(height() * dpr));
    const QRect content = gridContentRect(target, columns, rows, sourceSize);
    const QRect cellRect = D3D11Compositor::gridCellRect(
        content.size(), columns, rows, soloTile_ >= 0 ? 0 : slot);
    const QSize cell = cellRect.size();
    const auto aspectMode = fillMode_ ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
    return sourceSize.scaled(cell, aspectMode);
}

void UnifiedGridView::setTileImage(int slot, const QImage& image, bool requestPaint)
{
    if (slot < 0 || slot >= static_cast<int>(images_.size())) {
        return;
    }
    hardwareFrames_[slot].reset();
    if (p010Sources_[slot].texture) p010Sources_[slot] = {};
    convertedHardwareViews_[slot] = nullptr;
    gpuPreviews_[slot].reset();
    images_[slot] = image.format() == QImage::Format_ARGB32
        ? image : image.convertToFormat(QImage::Format_ARGB32);
    if (images_[slot].isNull()) {
        clearTile(slot);
        return;
    }
    if (requestPaint) update();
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
    p010Sources_[slot] = {};
    convertedHardwareSizes_[slot] = {};
    gpuPreviews_[slot].reset();
    textures_[slot].Reset();
    views_[slot].Reset();
    textureWidths_[slot] = 0;
    textureHeights_[slot] = 0;
    tileHud_[slot] = {};
    labelTextures_[slot].Reset();
    labelViews_[slot].Reset();
    labelTextureSizes_[slot] = {};
    labelImages_[slot] = {};
    rasterizedLabels_[slot] = {};
    hudImageSizes_[slot] = {};
    uploadedLabelKeys_[slot] = 0;
    labels_[slot] = {};
    update();
}

void UnifiedGridView::setTileHud(int slot, VideoHudText text, QSize source, bool playing, qint64 pts)
{
    if (slot < 0 || slot >= tileCount_) return;
    auto& hud = tileHud_[slot];
    const bool textChanged = hud.text != text || hud.source != source || hud.playing != playing;
    if (hud.playing != playing) {
        hud.samples = 0;
        hud.fps = 0;
        hud.rate.invalidate();
    }
    hud.text = std::move(text);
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
    presentRetryTimer_.stop();
    contextRetryTimer_.invalidate();
    if (context_) context_->gridHandoff().finish();
    frameReady_.reset();
    frameReserved_ = false;
    frameWait_.invalidate();
    chainFlags_ = 0;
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
    if (qEnvironmentVariableIntValue("VCS_TRACE_VIEW") == 1) {
        for (int i = 0; i < tileCount_; ++i) {
            const auto& shown = viewTransforms_[i];
            qInfo("VCS_VIEW %c %.6f %.6f %.6f", static_cast<char>('A' + i),
                  shown.scale, shown.panX, shown.panY);
        }
    }
}

int UnifiedGridView::tileAt(const QPoint& position) const
{
    if (!rect().contains(position)) return -1;
    if (soloTile_ >= 0) return soloTile_;
    for (int slot = 0; slot < tileCount_; ++slot) {
        if (tileRect(slot).contains(position)) return slot;
    }
    return -1;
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
    if (qEnvironmentVariableIntValue("VCS_TRACE_VIEW") == 1) {
        for (int i = 0; i < tileCount_; ++i) {
            const auto& shown = viewTransforms_[i];
            qInfo("VCS_VIEW %c %.6f %.6f %.6f", static_cast<char>('A' + i),
                  shown.scale, shown.panX, shown.panY);
        }
    }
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
        clickSlot_ = slot;
        clickPosition_ = event->position();
        if (viewTransforms_[slot].scale > 1.0) {
            dragSlot_ = slot;
            lastDragPosition_ = event->position();
            setCursor(Qt::ClosedHandCursor);
        }
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void UnifiedGridView::mouseMoveEvent(QMouseEvent* event)
{
    if (pointerHoverCallback_) {
        pointerHoverCallback_(tileAt(event->position().toPoint()), event->position());
    }
    if ((event->position() - clickPosition_).manhattanLength() >= QApplication::startDragDistance()) {
        clickSlot_ = -1;
    }
    if (dragSlot_ < 0) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    const int slot = dragSlot_;
    const QRect cell = tileRect(slot);
    if (!cell.isEmpty() && viewTransforms_[slot].scale > 1.0) {
        const QPointF delta = event->position() - lastDragPosition_;
        ViewTransform& view = viewTransforms_[slot];
        view.panX -= delta.x() / (cell.width() * view.scale);
        view.panY -= delta.y() / (cell.height() * view.scale);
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
    lastDragPosition_ = event->position();
    event->accept();
}

void UnifiedGridView::leaveEvent(QEvent* event)
{
    if (pointerHoverCallback_) pointerHoverCallback_(-1, QPointF());
    QWidget::leaveEvent(event);
}

void UnifiedGridView::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const int clicked = clickSlot_;
        clickSlot_ = -1;
        dragSlot_ = -1;
        unsetCursor();
        event->accept();
        if (clicked >= 0 && clicked == tileAt(event->position().toPoint()) && clickHandler_) {
            clickHandler_(clicked);
        }
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void UnifiedGridView::setCompareSelection(int first, int second)
{
    const std::array selection{first, second};
    if (compareSelection_ == selection) return;
    compareSelection_ = selection;
    update();
}

void UnifiedGridView::setABPreview(int reference, int candidate)
{
    if (abPreviewReference_ == reference && abPreviewCandidate_ == candidate) return;
    abPreviewReference_ = reference;
    abPreviewCandidate_ = candidate;
    update();
}

bool UnifiedGridView::ensureSwapChain(const QSize& physical)
{
    if (swapChain_) {
        if (swapChainClientSize_ == physical) return true;
        context_->immediateContext()->OMSetRenderTargets(0, nullptr, nullptr);
        renderTargetView_.Reset();
        if (FAILED(swapChain_->ResizeBuffers(0, physical.width(), physical.height(), DXGI_FORMAT_UNKNOWN, chainFlags_))) {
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
    // On the measured 4060 Ti a single outstanding flip intermittently
    // starved 60 Hz presentation even when all four PTS queues were ready.
    // Pair the extra back buffer with a second submission permit below.
    auto buffers = qgetenv("VCS_GRID_BUFFERS");
    if (profile::enabled && buffers.isEmpty()) buffers = qgetenv("VCS_PROFILE_BUFFERS");
    const bool testedAdapter = context_->adapterVendorId() == 0x10de
        && context_->adapterDeviceId() == 0x2803;
    description.BufferCount = buffers == "3" || (buffers.isEmpty() && testedAdapter) ? 3 : 2;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    static const bool paced = qgetenv("VCS_GRID_WAITABLE") != "0";
    if (paced) description.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    auto create = [&] {
        return factory->CreateSwapChainForHwnd(context_->device(), reinterpret_cast<HWND>(winId()),
            &description, nullptr, nullptr, swapChain_.ReleaseAndGetAddressOf());
    };
    HRESULT created = create();
    if (FAILED(created) && description.BufferCount == 3) {
        description.BufferCount = 2;
        created = create();
    }
    if (FAILED(created) && description.Flags) {
        description.Flags = 0;
        created = create();
    }
    if (FAILED(created)) {
        status_ = QStringLiteral("Unified grid: swap-chain creation failed");
        return false;
    }
    chainFlags_ = description.Flags;
    Microsoft::WRL::ComPtr<IDXGISwapChain2> chain;
    if (chainFlags_ && SUCCEEDED(swapChain_.As(&chain))) {
        chain->SetMaximumFrameLatency(description.BufferCount - 1);
        frameReady_.reset(chain->GetFrameLatencyWaitableObject());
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
    if (!presentRetryTimer_.isActive()) presentRetryTimer_.start();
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
    presentGrid();
}

void UnifiedGridView::presentVideoFrames()
{
    if (isVisible() && !window()->isMinimized() && context_ && context_->isInitialized()) presentGrid();
}

bool UnifiedGridView::canSubmitFrame()
{
    if (!frameReady_ || frameReserved_) return true;
    // Poll once, before taking the shared mutex. Keep this permit across
    // context contention and WAS_STILL_DRAWING until a flip is submitted.
    const DWORD state = WaitForSingleObject(frameReady_.get(), 0);
    if (state == WAIT_OBJECT_0) {
        frameReserved_ = true;
        frameWait_.invalidate();
        return true;
    }
    if (!frameWait_.isValid()) frameWait_.start();
    // A healthy waitable signals once per display frame. Observed on the
    // 4060 Ti with native Dolby Vision previews: it signaled only once per
    // ~52 ms while the SDR direct path still got one signal per frame, which
    // capped DV playback at 19 fps (VCS_GRID_WAITABLE=0 reached 57.8 fps).
    // Because each isolated success restarted frameWait_, the old 250 ms
    // fallback never fired. Give up on a silent waitable well within one
    // frame: fall back to the unpaced Present path (DO_NOT_WAIT still
    // reports WAS_STILL_DRAWING when the queue is actually full).
    if (state != WAIT_TIMEOUT || frameWait_.hasExpired(25)) {
        // A lost signal (e.g. display transition) must not freeze the grid.
        frameReady_.reset();
        profile::count(profile::pacingFallback);
        return true;
    }
    profile::count(profile::gridDeferred);
    schedulePresentRetry();
    return false;
}

void UnifiedGridView::presentGrid()
{
    const GuiPlaybackStage guiStage("unified_draw");
    RECT client{};
    if (!GetClientRect(reinterpret_cast<HWND>(winId()), &client)) return;
    const QSize physical(client.right - client.left, client.bottom - client.top);
    if (physical.isEmpty()) return;
    bool playing = false;
    for (int i = 0; i < tileCount_; ++i) playing |= tileHud_[i].playing;
    if (playing && !canSubmitFrame()) return;
    int columns = 1;
    int rows = 1;
    if (soloTile_ < 0) layoutForCount(tileCount_, columns, rows);
    const QRect gridContent = gridContentRect(physical, columns, rows);
    prepareHudLabels(physical, columns, rows);

    std::unique_lock<std::recursive_mutex> lock(context_->immediateContextMutex(), std::try_to_lock);
    if (!lock.owns_lock()) {
        profile::count(profile::gridRetries);
        if (!contextRetryTimer_.isValid()) contextRetryTimer_.start();
        static const bool handoff = qgetenv("VCS_GRID_HANDOFF") != "0";
        if (handoff && context_->gridHandoff().request())
            profile::count(profile::gridRequests);
        schedulePresentRetry();
        return;
    }
    const auto acquired = profile::start();
    if (context_->gridHandoff().finish()) profile::count(profile::gridClaims);
    profile::Owner owner{profile::gridHold, profile::global};
    if (profile::enabled && contextRetryTimer_.isValid())
        profile::record(profile::gridRetryDelay, profile::global, contextRetryTimer_.nsecsElapsed());
    QElapsedTimer composeTimer;
    const auto contextUs = contextRetryTimer_.isValid() ? contextRetryTimer_.nsecsElapsed() / 1000 : 0;
    contextRetryTimer_.invalidate();
    if (tracePlaybackStages()) composeTimer.start();
    if (!ensureSwapChain(physical)) return;
    // Consume a permit even for the first paused frame. Otherwise a stale
    // signal can send the next Present into the driver one frame too soon.
    const bool submit = canSubmitFrame();
    if ((!submit && playing) || !createRenderTarget()) return;
    if (!compositorTried_) {
        compositorTried_ = true;
        QString error;
        if (!compositor_.initialize(context_->device(), &error)) {
            status_ = error;
            return;
        }
    }

    profile::dimensions(profile::global, physical.width(), physical.height(), false);
    context_->queries().begin(context_->immediateContext(), profile::gridGpu, profile::global);
    std::vector<D3D11Compositor::TileInput> tiles;
    tiles.reserve(static_cast<std::size_t>(tileCount_));
    for (int slot = 0; slot < tileCount_; ++slot) {
        if (soloTile_ >= 0 && slot != soloTile_) continue;
        const auto& view = viewTransforms_[slot == abPreviewReference_ ? abPreviewCandidate_ : slot];
        if (gpuPreviews_[slot]) {
            const auto& preview = gpuPreviews_[slot];
            // A zoomed Vivid preview already contains only the source ROI;
            // showing the whole texture must not crop it a second time.
            const bool alreadyCropped = preview->nativeSdrPreviewCropped;
            tiles.push_back({preview->nativeSdrPreview.get(), nullptr, false, preview->width, preview->height,
                             alreadyCropped ? 1.0f : static_cast<float>(view.scale),
                             alreadyCropped ? 0.0f : static_cast<float>(view.panX),
                             alreadyCropped ? 0.0f : static_cast<float>(view.panY)});
            continue;
        }
        if (const auto& frame = hardwareFrames_[slot]) {
            const QSize sourceSize(frame->width, frame->height);
            D3D11Compositor::TileInput tile{nullptr, nullptr, false, frame->width, frame->height,
                                          static_cast<float>(view.scale),
                                          static_cast<float>(view.panX),
                                          static_cast<float>(view.panY)};
            if (setP010Planes(slot, *frame, tile)) {
                profile::count(profile::directP010, slot);
                tiles.push_back(tile);
                continue;
            }
            const auto fit = previewContentSize(slot, sourceSize);
            // Preserve sampling detail when zoomed while avoiding four full
            // RGB conversions for a downscaled, unzoomed grid.
            const double zoom = view.scale;
            const QSize targetSize = fullResolutionRoi_ && zoom > 1.0001
                ? sourceSize : (fit * zoom).boundedTo(sourceSize);
            auto*& converted = convertedHardwareViews_[slot];
            if (!converted || convertedHardwareSizes_[slot] != targetSize) {
                converted = nullptr;
                QString error;
                if (hardwareConverters_[slot].convert(
                        context_->device(), context_->immediateContext(), frame.get(),
                        &converted, nullptr, nullptr, &error, targetSize)) {
                    profile::count(profile::processor, slot);
                    convertedHardwareSizes_[slot] = targetSize;
                } else {
                    status_ = QStringLiteral("Unified grid: hardware frame conversion failed: %1").arg(error);
                }
            }
            if (converted) {
                tiles.push_back({converted, nullptr, false, sourceSize.width(), sourceSize.height(),
                                 static_cast<float>(view.scale),
                                 static_cast<float>(view.panX),
                                 static_cast<float>(view.panY)});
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
                         static_cast<float>(view.scale),
                         static_cast<float>(view.panX),
                         static_cast<float>(view.panY)});
    }

    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(), clear);
    compositor_.composeGrid(context_->immediateContext(), tiles, columns, rows,
                            renderTargetView_.Get(), gridContent.width(), gridContent.height(),
                            fillMode_, gridContent.x(), gridContent.y());

    // Optional comparison override for one cell (Wipe/Overlay/Difference/...).
    if (soloTile_ < 0 && comparisonSlot_ >= 0 && comparisonSlot_ < tileCount_
        && comparisonSlot_ != abPreviewReference_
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
            const QRect cell = D3D11Compositor::gridCellRect(
                gridContent.size(), columns, rows, comparisonSlot_).translated(gridContent.topLeft());
            const int cellWidth = qMax(1, cell.width());
            const int cellHeight = qMax(1, cell.height());
            int viewX = cell.x();
            int viewY = cell.y();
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

    if (overlayEnabled_) {
        profile::Timer hudTimer{profile::hudCpu};
        profile::count(profile::hudDraw);
        drawHudLabels(columns, rows);
    }
    std::array<QRect, 2> borderAreas{};
    std::size_t borderCount = 0;
    for (const int slot : compareSelection_) {
        if (slot < 0 || slot >= tileCount_ || (soloTile_ >= 0 && soloTile_ != slot)) continue;
        borderAreas[borderCount++] = D3D11Compositor::gridCellRect(
            gridContent.size(), columns, rows, soloTile_ >= 0 ? 0 : slot).translated(gridContent.topLeft());
    }
    if (borderCount != 0) {
        const auto edges = comparisonBorderEdges(std::span(borderAreas).first(borderCount),
                                                  qMax(1, qRound(devicePixelRatioF())));
        if (edges.count && !compositor_.drawBorders(context_->immediateContext(), renderTargetView_.Get(),
                                                   swapChainClientSize_, edges.rects.data(), edges.count)) {
            drawComparisonBorders(context_->immediateContext(), renderTargetView_.Get(),
                                  std::span(borderAreas).first(borderCount),
                                  qMax(1, qRound(devicePixelRatioF())), SdrComparisonBorder);
        }
    }

    {
        static const int trace = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT");
        const auto composeUs = tracePlaybackStages() ? composeTimer.nsecsElapsed() / 1000 : 0;
        QElapsedTimer timer;

        context_->queries().end(context_->immediateContext());
        profile::elapsed(profile::gridCpu, acquired);
        // Paused steps and interactive comparisons still update the back
        // buffer synchronously. A scheduled retry presents the latest edit.
        if (!submit) {
            profile::elapsed(profile::gridHold, acquired);
            return;
        }
        const auto presentStart = profile::start();
        if (trace || tracePlaybackStages()) timer.start();
        const auto presentResult = [&] {
            const GuiPlaybackStage stage("unified_present");
            return swapChain_->Present(1, DXGI_PRESENT_DO_NOT_WAIT);
        }();
        if (presentResult != DXGI_ERROR_WAS_STILL_DRAWING) frameReserved_ = false;
        profile::presentResult(presentResult, true, presentStart);
        const auto presentUs = timer.isValid() ? timer.nsecsElapsed() / 1000 : 0;
        profile::elapsed(profile::gridHold, acquired);
        owner.finish();
        lock.unlock();
        if (tracePlaybackStages()) {
            if (presentUs >= 5000 || (FAILED(presentResult) && presentResult != DXGI_ERROR_WAS_STILL_DRAWING)) {
                qInfo("VCS_STAGE dxgi_present %lld 0x%08lx", static_cast<long long>(presentUs), presentResult);
            }
            if (presentResult == DXGI_ERROR_WAS_STILL_DRAWING) ++dxgiBusyPresents_;
            if (contextUs >= 3000 || composeUs >= 5000 || dxgiBusyPresents_ >= 3) {
                qInfo("VCS_STAGE compose %lld %lld %u",
                      static_cast<long long>(contextUs), static_cast<long long>(composeUs), dxgiBusyPresents_);
            }
            if (presentResult == S_OK) dxgiBusyPresents_ = 0;
        }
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
                    const auto& tile = tiles[soloTile_ >= 0 ? 0 : slot];
                    const auto route = convertedHardwareViews_[slot] || !tile.textureSize.isEmpty() ? QStringLiteral("d3d11")
                                                                      : QStringLiteral("fallback");
                    samples += QStringLiteral(" %1:%2:%3").arg(slot).arg(tileHud_[slot].pts).arg(route);
                }
            }
            if (trace == 2 && !tracePlaybackStages()) {
                // Keep benchmark disk writes off the playback thread.
                if (!presentTraceClock_.isValid()) presentTraceClock_.start();
                constexpr qsizetype maximumTraceSize = 32 * 1024 * 1024;
                if (bufferedPresentTrace_.size() < maximumTraceSize) {
                    bufferedPresentTrace_.append("VCS_BUFFERED_PRESENT ")
                        .append(QByteArray::number(presentTraceClock_.nsecsElapsed() / 1000)).append(' ')
                        .append(QByteArray::number(presentUs)).append(samples.toLatin1()).append('\n');
                }
            } else {
                qInfo("VCS_UNIFIED_PRESENT %lld%s", static_cast<long long>(presentUs), qPrintable(samples));
            }
        }
        if (presentResult == S_OK) {
            presentRetryTimer_.stop();
            ++frameCount_;
            for (int slot = 0; slot < tileCount_; ++slot) {
                if (soloTile_ >= 0 && slot != soloTile_) continue;
                if (profile::enabled && profilePts_[slot].pts >= 0 && tiles[soloTile_ >= 0 ? 0 : slot].view)
                    profile::accepted(slot, profilePts_[slot].pts, profilePts_[slot].synthetic);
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

bool UnifiedGridView::setP010Planes(int slot, const AVFrame& frame, D3D11Compositor::TileInput& tile)
{
    static const bool directP010 = qEnvironmentVariable("VCS_DIRECT_P010") != QStringLiteral("0");
    auto* texture = reinterpret_cast<ID3D11Texture2D*>(frame.data[0]);
    auto& source = p010Sources_[slot];
    if (source.texture && source.texture.Get() != texture) source = {};
    if (!directP010 || !compositor_.supportsP010Grid()
        || frame.colorspace != AVCOL_SPC_BT709 || frame.color_range != AVCOL_RANGE_MPEG
        || frame.color_trc != AVCOL_TRC_BT709 || frame.chroma_location != AVCHROMA_LOC_LEFT) return false;
    if (!source.texture) {
        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);
        if (description.Format != DXGI_FORMAT_P010 || !(description.BindFlags & D3D11_BIND_SHADER_RESOURCE)) return false;
        source.texture = texture;
        source.size = QSize(description.Width, description.Height);
        source.slices.resize(description.ArraySize);
        hardwareConverters_[slot].reset();
        if (tracePlaybackStages()) qInfo("VCS_P010_GRID slot=%d", slot);
    }
    const auto index = reinterpret_cast<std::uintptr_t>(frame.data[1]);
    if (index >= source.slices.size()) return false;
    auto& slice = source.slices[index];
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    view.Texture2DArray.MipLevels = 1;
    view.Texture2DArray.FirstArraySlice = static_cast<UINT>(index);
    view.Texture2DArray.ArraySize = 1;
    if (!slice.y) {
        view.Format = DXGI_FORMAT_R16_UNORM;
        if (FAILED(context_->device()->CreateShaderResourceView(texture, &view, slice.y.GetAddressOf()))) return false;
    }
    if (!slice.uv) {
        view.Format = DXGI_FORMAT_R16G16_UNORM;
        if (FAILED(context_->device()->CreateShaderResourceView(texture, &view, slice.uv.GetAddressOf()))) return false;
    }
    tile.view = slice.y.Get();
    tile.chromaView = slice.uv.Get();
    tile.textureSize = source.size;
    return true;
}

void UnifiedGridView::prepareHudLabels(const QSize& physical, int columns, int rows)
{
    const qreal dpr = devicePixelRatioF();
    const QRect content = gridContentRect(physical, columns, rows);
    for (int slot = 0; overlayEnabled_ && slot < tileCount_; ++slot) {
        if (soloTile_ >= 0 && slot != soloTile_) continue;
        const QRect cell = D3D11Compositor::gridCellRect(
            content.size(), columns, rows, soloTile_ >= 0 ? 0 : slot).translated(content.topLeft());
        if (cell.isEmpty()) continue;
        const int cellWidth = cell.width();
        const int cellHeight = cell.height();
        const auto& hud = tileHud_[slot];
        if (hud.source.isEmpty() || hud.text.fileName.isEmpty()) continue;
        auto text = hud.text;
        if (!text.details.isEmpty()) text.details += QStringLiteral(" · ");
        if (!hud.playing) text.details += uiText("paused") + QStringLiteral(" · ");
        else if (hud.fps > 0) text.details += QStringLiteral("%1 fps · ").arg(hud.fps, 0, 'f', 1);
        const QSize area = hud.source.scaled(QSize(cellWidth, cellHeight), Qt::KeepAspectRatio);
        const double zoom = viewTransforms_[slot].scale;
        text.details += QStringLiteral("%1×%2 → %3×%4 · %5% · %6×")
            .arg(hud.source.width()).arg(hud.source.height())
            .arg(area.width()).arg(area.height())
            .arg(100.0 * area.width() / hud.source.width(), 0, 'f', 0).arg(zoom, 0, 'f', 2);
        if (zoom > 1.0001) {
            text.details += uiText(" · visible %1×%2")
                .arg(qRound(hud.source.width() / zoom)).arg(qRound(hud.source.height() / zoom));
        }
        if (text != labels_[slot]) labels_[slot] = std::move(text);
        const QSize labelSize(cellWidth, cellHeight);
        hudImageSizes_[slot] = labelSize;
        if (rasterizedLabelSizes_[slot] != labelSize || rasterizedLabels_[slot] != labels_[slot]) {
            requestHudImage(slot, labelSize, dpr);
        }
    }
}

void UnifiedGridView::requestHudImage(int slot, QSize size, qreal dpr)
{
    if (hudJobs_[slot]) return;
    auto* job = new QFutureWatcher<HudImage>(this);
    hudJobs_[slot] = job;
    connect(job, &QFutureWatcher<HudImage>::finished, this, [this, slot, job] {
        auto result = job->result();
        hudJobs_[slot] = nullptr;
        job->deleteLater();
        if (result.text != labels_[slot] || result.size != hudImageSizes_[slot]) {
            if (!tileHud_[slot].playing) update();
            return;
        }
        rasterizedLabels_[slot] = std::move(result.text);
        rasterizedLabelSizes_[slot] = result.size;
        labelImages_[slot] = std::move(result.image);
        if (!tileHud_[slot].playing) update();
    });
    job->setFuture(QtConcurrent::run([text = labels_[slot], size, dpr] {
        return HudImage{text, rasterizeVideoHud(text, size, dpr), size};
    }));
}

void UnifiedGridView::drawHudLabels(int columns, int rows)
{
    const QRect content = gridContentRect(swapChainClientSize_, columns, rows);
    for (int slot = 0; overlayEnabled_ && slot < tileCount_; ++slot) {
        if ((soloTile_ >= 0 && slot != soloTile_) || labels_[slot].fileName.isEmpty()) continue;
        const QRect cell = D3D11Compositor::gridCellRect(
            content.size(), columns, rows, soloTile_ >= 0 ? 0 : slot).translated(content.topLeft());
        if (cell.isEmpty()) continue;
        const auto& image = labelImages_[slot];
        if (image.isNull() || rasterizedLabelSizes_[slot] != hudImageSizes_[slot]) continue;
        if (!labelTextures_[slot] || labelTextureSizes_[slot] != image.size()) {
            labelTextures_[slot].Reset();
            labelViews_[slot].Reset();
            uploadedLabelKeys_[slot] = 0;
            D3D11_TEXTURE2D_DESC description{};
            description.Width = static_cast<UINT>(image.width());
            description.Height = static_cast<UINT>(image.height());
            description.MipLevels = 1;
            description.ArraySize = 1;
            description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            description.SampleDesc.Count = 1;
            description.Usage = D3D11_USAGE_DEFAULT;
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(context_->device()->CreateTexture2D(
                    &description, nullptr, labelTextures_[slot].GetAddressOf()))
                && SUCCEEDED(context_->device()->CreateShaderResourceView(
                    labelTextures_[slot].Get(), nullptr,
                    labelViews_[slot].GetAddressOf()))) {
                labelTextureSizes_[slot] = image.size();
            } else {
                labelTextures_[slot].Reset();
                labelViews_[slot].Reset();
                continue;
            }
        }
        if (uploadedLabelKeys_[slot] != image.cacheKey()) {
            context_->immediateContext()->UpdateSubresource(
                labelTextures_[slot].Get(), 0, nullptr, image.constBits(),
                static_cast<UINT>(image.bytesPerLine()), 0);
            uploadedLabelKeys_[slot] = image.cacheKey();
        }
        compositor_.drawOverlay(context_->immediateContext(), labelViews_[slot].Get(),
                                renderTargetView_.Get(), cell.x(), cell.y(),
                                image.width(), image.height());
    }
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
    const std::lock_guard lock(context_->immediateContextMutex());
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
