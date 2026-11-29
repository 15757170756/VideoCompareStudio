#include "render/unified_grid_view.h"

extern "C" {
#include <libavutil/frame.h>
}

#include "render/d3d11_context.h"

#include <QColor>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFont>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QString>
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

void UnifiedGridView::setTileCount(int count)
{
    tileCount_ = qBound(1, count, 8);
    update();
}

void UnifiedGridView::setTileHardwareFrame(int slot, const AVFrame* frame)
{
    if (slot < 0 || slot >= static_cast<int>(hardwareTextures_.size())) {
        return;
    }
    if (!frame || frame->format != AV_PIX_FMT_D3D11 || !frame->data[0]) {
        hardwareTextures_[slot].Reset();
        update();
        return;
    }
    hardwareTextures_[slot] = reinterpret_cast<ID3D11Texture2D*>(frame->data[0]);
    hardwareSlices_[slot] = static_cast<unsigned int>(
        reinterpret_cast<uintptr_t>(frame->data[1]));
    hardwareWidths_[slot] = frame->width;
    hardwareHeights_[slot] = frame->height;
    images_[slot] = {};
    update();
}

void UnifiedGridView::setTileImage(int slot, const QImage& image)
{
    if (slot < 0 || slot >= static_cast<int>(images_.size())) {
        return;
    }
    hardwareTextures_[slot].Reset();
    images_[slot] = image.format() == QImage::Format_ARGB32
        ? image : image.convertToFormat(QImage::Format_ARGB32);
    textureWidths_[slot] = 0;
    textureHeights_[slot] = 0;
    textures_[slot].Reset();
    views_[slot].Reset();
    update();
}

void UnifiedGridView::clearTile(int slot)
{
    if (slot < 0 || slot >= static_cast<int>(images_.size())) {
        return;
    }
    images_[slot] = {};
    hardwareTextures_[slot].Reset();
    textures_[slot].Reset();
    views_[slot].Reset();
    textureWidths_[slot] = 0;
    textureHeights_[slot] = 0;
    update();
}

void UnifiedGridView::setTileLabel(int slot, const QString& text)
{
    if (slot < 0 || slot >= static_cast<int>(labels_.size())) {
        return;
    }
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
    int mode, double wipePosition, double overlayOpacity, bool blinkShowCandidate)
{
    if (slot < 0 || reference.isNull() || candidate.isNull()) {
        clearComparison();
        return;
    }
    comparisonSlot_ = slot;
    comparisonReference_ = reference.format() == QImage::Format_ARGB32
        ? reference : reference.convertToFormat(QImage::Format_ARGB32);
    comparisonCandidate_ = candidate.format() == QImage::Format_ARGB32
        ? candidate : candidate.convertToFormat(QImage::Format_ARGB32);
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
    update();
}

void UnifiedGridView::setLinkedViews(bool linked)
{
    linkedViews_ = linked;
}

void UnifiedGridView::setDropHandler(std::function<void(const QStringList&)> handler)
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
        dropHandler_(files);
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
    int columns = 1;
    int rows = 1;
    layoutForCount(tileCount_, columns, rows);
    const int cellWidth = qMax(1, width() / columns);
    const int cellHeight = qMax(1, height() / rows);
    const int column = position.x() / cellWidth;
    const int row = position.y() / cellHeight;
    if (column < 0 || column >= columns || row < 0 || row >= rows) {
        return -1;
    }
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
    if (swapChain_) {
        return true;
    }
    if (!context_ || !context_->device() || width() <= 0 || height() <= 0) {
        return false;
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
    description.Width = static_cast<UINT>(width());
    description.Height = static_cast<UINT>(height());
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
    if (textures_[slot] && textureWidths_[slot] == image.width()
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
    textureWidths_[slot] = image.width();
    textureHeights_[slot] = image.height();
    return true;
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
    std::lock_guard<std::recursive_mutex> lock(context_->immediateContextMutex());
    ++frameCount_;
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
        if (hardwareTextures_[slot]) {
            ID3D11ShaderResourceView* converted = nullptr;
            int convertedWidth = 0;
            int convertedHeight = 0;
            QString conversionError;
            if (hardwareConverters_[slot].convert(
                    context_->device(), context_->immediateContext(),
                    hardwareTextures_[slot].Get(), hardwareSlices_[slot],
                    hardwareWidths_[slot], hardwareHeights_[slot],
                    &converted, &convertedWidth, &convertedHeight, &conversionError)) {
                tiles.push_back({converted, nullptr, false, convertedWidth, convertedHeight,
                                 static_cast<float>(viewTransforms_[slot].scale),
                                 static_cast<float>(viewTransforms_[slot].panX),
                                 static_cast<float>(viewTransforms_[slot].panY)});
                continue;
            }
            status_ = QStringLiteral("Unified grid: hardware frame conversion failed: %1")
                          .arg(conversionError);
        }
        const QImage& image = images_[slot];
        if (image.isNull() || !ensureTexture(slot, image)) {
            tiles.push_back({});
            continue;
        }
        context_->immediateContext()->UpdateSubresource(
            textures_[slot].Get(), 0, nullptr, image.constBits(),
            static_cast<UINT>(image.bytesPerLine()), 0);
        tiles.push_back({views_[slot].Get(), nullptr, false, image.width(), image.height(),
                         static_cast<float>(viewTransforms_[slot].scale),
                         static_cast<float>(viewTransforms_[slot].panX),
                         static_cast<float>(viewTransforms_[slot].panY)});
    }

    int columns = 1;
    int rows = 1;
    layoutForCount(tileCount_, columns, rows);
    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(), clear);
    compositor_.composeGrid(context_->immediateContext(), tiles, columns, rows,
                            renderTargetView_.Get(), width(), height());

    // Optional comparison override for one cell (Wipe/Overlay/Difference/...).
    if (comparisonSlot_ >= 0 && comparisonSlot_ < tileCount_
        && !comparisonReference_.isNull() && !comparisonCandidate_.isNull()) {
        const int refWidth = comparisonReference_.width();
        const int refHeight = comparisonReference_.height();
        if (!comparisonReferenceTexture_ || comparisonTextureWidth_ != refWidth
            || comparisonTextureHeight_ != refHeight) {
            comparisonReferenceTexture_.Reset();
            comparisonReferenceView_.Reset();
            comparisonCandidateTexture_.Reset();
            comparisonCandidateView_.Reset();
            D3D11_TEXTURE2D_DESC description{};
            description.Width = static_cast<UINT>(refWidth);
            description.Height = static_cast<UINT>(refHeight);
            description.MipLevels = 1;
            description.ArraySize = 1;
            description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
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
            }
        }
        if (comparisonReferenceTexture_ && comparisonCandidateTexture_) {
            context_->immediateContext()->UpdateSubresource(
                comparisonReferenceTexture_.Get(), 0, nullptr,
                comparisonReference_.constBits(),
                static_cast<UINT>(comparisonReference_.bytesPerLine()), 0);
            context_->immediateContext()->UpdateSubresource(
                comparisonCandidateTexture_.Get(), 0, nullptr,
                comparisonCandidate_.constBits(),
                static_cast<UINT>(comparisonCandidate_.bytesPerLine()), 0);
            const int cellWidth = qMax(1, width() / columns);
            const int cellHeight = qMax(1, height() / rows);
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
            compositor_.compose(context_->immediateContext(), comparisonReferenceView_.Get(),
                                comparisonCandidateView_.Get(), renderTargetView_.Get(),
                                params, viewX, viewY, viewWidth, viewHeight);
        }
    }

    // HUD labels: rendered with QPainter into an RGBA image, uploaded and drawn
    // as an alpha-blended quad at the top of each cell.
    const int cellWidth = qMax(1, width() / columns);
    const int cellHeight = qMax(1, height() / rows);
    for (int slot = 0; slot < tileCount_; ++slot) {
        if (labels_[slot].isEmpty()) {
            continue;
        }
        if (labelImages_[slot].isNull()) {
            QImage label(360, 26, QImage::Format_ARGB32);
            label.fill(Qt::transparent);
            QPainter painter(&label);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setBrush(QColor(0, 0, 0, 160));
            painter.setPen(Qt::NoPen);
            painter.drawRoundedRect(label.rect().adjusted(0, 0, -1, -1), 6, 6);
            painter.setPen(QColor(235, 240, 248));
            QFont font = painter.font();
            font.setPixelSize(13);
            painter.setFont(font);
            painter.drawText(label.rect().adjusted(8, 0, -6, 0),
                             Qt::AlignVCenter | Qt::AlignLeft, labels_[slot]);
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
            description.Usage = D3D11_USAGE_DEFAULT;
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(context_->device()->CreateTexture2D(
                    &description, nullptr, labelTextures_[slot].GetAddressOf()))
                && SUCCEEDED(context_->device()->CreateShaderResourceView(
                    labelTextures_[slot].Get(), nullptr,
                    labelViews_[slot].GetAddressOf()))) {
                labelWidths_[slot] = labelImages_[slot].width();
                labelHeights_[slot] = labelImages_[slot].height();
            }
        }
        if (!labelTextures_[slot]) {
            continue;
        }
        context_->immediateContext()->UpdateSubresource(
            labelTextures_[slot].Get(), 0, nullptr, labelImages_[slot].constBits(),
            static_cast<UINT>(labelImages_[slot].bytesPerLine()), 0);
        const int column = slot % columns;
        const int row = slot / columns;
        const int labelX = column * cellWidth
            + qMax(2, (cellWidth - labelWidths_[slot]) / 2);
        const int labelY = row * cellHeight + 4;
        compositor_.drawOverlay(context_->immediateContext(), labelViews_[slot].Get(),
                                renderTargetView_.Get(), labelX, labelY,
                                labelWidths_[slot], labelHeights_[slot]);
    }

    swapChain_->Present(1, 0);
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
