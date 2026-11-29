#include "render/d3d11_video_widget.h"

#include "render/d3d11_context.h"

#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QMouseEvent>
#include <QWheelEvent>

#include <d3dcompiler.h>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <utility>
#include <dxgi.h>
#include <dxgi1_6.h>
#include <windows.h>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace vcs {
namespace {

constexpr char kVideoShader[] = R"(
struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

VSOutput VSMain(uint vertexId : SV_VertexID) {
    const float2 positions[3] = {
        float2(-1.0, -1.0),
        float2(-1.0,  3.0),
        float2( 3.0, -1.0)
    };
    const float2 texCoords[3] = {
        float2(0.0, 1.0),
        float2(0.0, -1.0),
        float2(2.0, 1.0)
    };
    VSOutput output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    output.uv = texCoords[vertexId];
    return output;
}

Texture2D videoTexture : register(t0);
SamplerState linearSampler : register(s0);

float4 PSMain(VSOutput input) : SV_TARGET {
    return videoTexture.Sample(linearSampler, input.uv);
}
)";

constexpr char kComposedShader[] = R"(
struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

Texture2D videoTexture : register(t0);
SamplerState linearSampler : register(s0);

cbuffer RectParams : register(b0) {
    float4 sourceRect;
};

float4 PSComposed(VSOutput input) : SV_TARGET {
    const float2 uv = sourceRect.xy + input.uv * sourceRect.zw;
    return videoTexture.Sample(linearSampler, uv);
}
)";

constexpr char kPqScRgbShader[] = R"(
struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

Texture2D videoTexture : register(t0);
SamplerState linearSampler : register(s0);

float3 PqToLinear(float3 e) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    float3 p = pow(max(e, 0.0), 1.0 / m2);
    float3 num = max(p - c1, 0.0);
    float3 den = c2 - c3 * p;
    return pow(max(num / den, 0.0), 1.0 / m1);
}

float4 PSPqToScRgb(VSOutput input) : SV_TARGET {
    // R10G10B10A2 samples as PQ code/1023; PQ covers 0..10000 nits.
    // scRGB uses 1.0 == 80 nits, so highlights may exceed 1.0 in FP16.
    float3 pq = videoTexture.Sample(linearSampler, input.uv).rgb;
    float3 lin = PqToLinear(pq) * (10000.0 / 80.0);
    return float4(lin, 1.0);
}
)";

QString hresultText(HRESULT result)
{
    return QStringLiteral("HRESULT 0x%1")
        .arg(static_cast<quint32>(result), 8, 16, QLatin1Char('0'));
}

} // namespace

D3D11VideoWidget::D3D11VideoWidget(D3D11Context* context, QWidget* parent)
    : QWidget(parent), context_(context)
{
    setAttribute(Qt::WA_NativeWindow, true);
    setAttribute(Qt::WA_PaintOnScreen, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAutoFillBackground(false);
    setMinimumSize(64, 36);
    setStyleSheet("background: #0e1116;");
}

D3D11VideoWidget::~D3D11VideoWidget() = default;

void D3D11VideoWidget::setFrame(const DecodedFramePtr& frame)
{
    currentFrame_ = frame;
    update();
}

void D3D11VideoWidget::setComparisonImage(const QImage& image)
{
    comparisonImage_ = image;
    comparisonPairActive_ = false;
    update();
}

void D3D11VideoWidget::setComparisonPair(
    const QImage& reference, const QImage& candidate,
    int mode, double wipePosition, double overlayOpacity, bool blinkShowCandidate)
{
    if (reference.isNull() || candidate.isNull()) {
        clearComparisonPair();
        return;
    }
    QImage referenceImage = reference.format() == QImage::Format_ARGB32
        ? reference : reference.convertToFormat(QImage::Format_ARGB32);
    QImage candidateImage = candidate.format() == QImage::Format_ARGB32
        ? candidate : candidate.convertToFormat(QImage::Format_ARGB32);
    if (candidateImage.size() != referenceImage.size()) {
        candidateImage = candidateImage.scaled(referenceImage.size(),
            Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    comparisonReference_ = referenceImage;
    comparisonCandidate_ = candidateImage;
    comparisonMode_ = qBound(0, mode, 5);
    comparisonWipePosition_ = qBound(0.0, wipePosition, 1.0);
    comparisonOverlayOpacity_ = qBound(0.0, overlayOpacity, 1.0);
    comparisonBlinkCandidate_ = blinkShowCandidate;
    comparisonPairActive_ = true;
    comparisonImage_ = {};
    update();
}

void D3D11VideoWidget::clearComparisonPair()
{
    comparisonPairActive_ = false;
    comparisonReference_ = {};
    comparisonCandidate_ = {};
    update();
}

void D3D11VideoWidget::setViewTransform(const ViewTransform& transform, bool notify)
{
    viewTransform_ = transform;
    viewTransform_.normalize();
    update();
    if (notify && viewTransformCallback_) {
        viewTransformCallback_(viewTransform_);
    }
}

ViewTransform D3D11VideoWidget::viewTransform() const
{
    return viewTransform_;
}

void D3D11VideoWidget::setLabelPrefix(const QString& prefix)
{
    if (labelPrefix_ == prefix) {
        return;
    }
    labelPrefix_ = prefix;
    update();
}

void D3D11VideoWidget::setFillMode(bool fill)
{
    if (fillMode_ == fill) {
        return;
    }
    fillMode_ = fill;
    update();
}

bool D3D11VideoWidget::fillMode() const
{
    return fillMode_;
}

void D3D11VideoWidget::setOutputMode(DisplayOutput mode)
{
    if (outputMode_ == mode) {
        return;
    }
    outputMode_ = mode;
    hdr10Active_ = false;
    scrgbActive_ = false;
    swapChain_.Reset();
    renderTargetView_.Reset();
    swapChainFailed_ = false;
    update();
}

D3D11VideoWidget::DisplayOutput D3D11VideoWidget::outputMode() const
{
    return outputMode_;
}

bool D3D11VideoWidget::hdr10Active() const
{
    return hdr10Active_;
}

bool D3D11VideoWidget::scrgbActive() const
{
    return scrgbActive_;
}

void D3D11VideoWidget::setViewTransformCallback(
    std::function<void(const ViewTransform&)> callback)
{
    viewTransformCallback_ = std::move(callback);
}

QString D3D11VideoWidget::renderStatus() const
{
    return renderStatus_;
}

QPaintEngine* D3D11VideoWidget::paintEngine() const
{
    if (context_ && context_->isInitialized()) {
        return nullptr;
    }
    return QWidget::paintEngine();
}

void D3D11VideoWidget::paintEvent(QPaintEvent*)
{
    if (!context_ || !context_->isInitialized()) {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(14, 17, 22));
        const QImage fallbackImage = !comparisonImage_.isNull()
            ? comparisonImage_
            : (currentFrame_ ? currentFrame_->softwarePreview : QImage{});
        if (!fallbackImage.isNull()) {
            QRect sourceRect = fallbackImage.rect();
            if (comparisonImage_.isNull() && viewTransform_.scale > 1.000001) {
                const int cropWidth = qMax(1, qRound(sourceRect.width() / viewTransform_.scale));
                const int cropHeight = qMax(1, qRound(sourceRect.height() / viewTransform_.scale));
                const int left = qBound(0,
                    qRound((0.5 + viewTransform_.panX) * sourceRect.width() - cropWidth * 0.5),
                    qMax(0, sourceRect.width() - cropWidth));
                const int top = qBound(0,
                    qRound((0.5 + viewTransform_.panY) * sourceRect.height() - cropHeight * 0.5),
                    qMax(0, sourceRect.height() - cropHeight));
                sourceRect = QRect(left, top, cropWidth, cropHeight);
            }
            painter.drawImage(rect(), fallbackImage, sourceRect);
        } else {
            painter.setPen(QColor(120, 132, 148));
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("D3D11 renderer unavailable"));
        }
        return;
    }

    ++frameCount_;
    // FFmpeg D3D11VA decode and the video processor share the immediate context.
    // The same recursive mutex is registered as FFmpeg's D3D11VA lock callback.
    std::lock_guard<std::recursive_mutex> contextLock(context_->immediateContextMutex());
    // Empty tiles still own a native window. Create the swap chain and present a
    // dark clear so the default white HWND background never shows through.
    if (!ensureSwapChain() || !createRenderTarget()) {
        return;
    }

    if ((hdr10Active_ || scrgbActive_) && comparisonImage_.isNull() && currentFrame_
        && currentFrame_->toneMappedHdr10 && currentFrame_->nativeFrame) {
        if (renderPqFrame(currentFrame_->nativeFrame.get())) {
            return;
        }
    }

    if (comparisonPairActive_ && !comparisonReference_.isNull()
        && !comparisonCandidate_.isNull()) {
        if (renderComparisonPair()) {
            return;
        }
    }

    if (compositionActive_ && compositionView_) {
        if (renderCompositionView()) {
            return;
        }
    }

    if (!comparisonImage_.isNull()) {
        renderSoftwareImage(comparisonImage_, false);
        return;
    }

    if (currentFrame_) {
        // A tone-mapped HDR frame is an SDR BT.709 preview image. Its native
        // frame is still HDR, so it must never be fed to the SDR video processor.
        if (currentFrame_->toneMapped && !currentFrame_->softwarePreview.isNull()) {
            renderSoftwareImage(currentFrame_->softwarePreview);
        } else if (currentFrame_->hardwareFrame && currentFrame_->nativeFrame) {
            if (!renderHardwareFrame(currentFrame_->nativeFrame.get())) {
                // A hardware surface that cannot be consumed by the video processor
                // is transferred to system memory only as a last-resort preview path.
                AVFrame* transferred = av_frame_alloc();
                if (transferred
                    && av_hwframe_transfer_data(transferred, currentFrame_->nativeFrame.get(), 0) >= 0) {
                    constexpr int maxPreviewWidth = 1920;
                    constexpr int maxPreviewHeight = 1080;
                    const double scale = qMin(
                        1.0,
                        qMin(static_cast<double>(maxPreviewWidth) / transferred->width,
                             static_cast<double>(maxPreviewHeight) / transferred->height));
                    const int previewWidth = qMax(1, static_cast<int>(transferred->width * scale));
                    const int previewHeight = qMax(1, static_cast<int>(transferred->height * scale));
                    SwsContext* sws = sws_getContext(
                        transferred->width, transferred->height,
                        static_cast<AVPixelFormat>(transferred->format),
                        previewWidth, previewHeight, AV_PIX_FMT_BGRA,
                        SWS_BILINEAR | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
                    if (sws) {
                        int matrix = transferred->width >= 1280 ? SWS_CS_ITU709 : SWS_CS_ITU601;
                        if (transferred->colorspace == AVCOL_SPC_BT2020_NCL
                            || transferred->colorspace == AVCOL_SPC_BT2020_CL) {
                            matrix = SWS_CS_BT2020;
                        }
                        const int* coefficients = sws_getCoefficients(matrix);
                        const int sourceRange = transferred->color_range == AVCOL_RANGE_JPEG ? 1 : 0;
                        sws_setColorspaceDetails(sws, coefficients, sourceRange,
                                                 coefficients, 1, 0, 1 << 16, 1 << 16);
                        QImage image(previewWidth, previewHeight, QImage::Format_ARGB32);
                        uint8_t* dst[4] = { image.bits(), nullptr, nullptr, nullptr };
                        int dstStride[4] = { static_cast<int>(image.bytesPerLine()), 0, 0, 0 };
                        sws_scale(sws, transferred->data, transferred->linesize,
                                  0, transferred->height, dst, dstStride);
                        sws_freeContext(sws);
                        renderSoftwareImage(image);
                        setRenderError(QStringLiteral("Hardware surface used CPU-transfer preview fallback"));
                    }
                }
                if (transferred) {
                    av_frame_free(&transferred);
                }
            }
        } else if (!currentFrame_->softwarePreview.isNull()) {
            renderSoftwareImage(currentFrame_->softwarePreview);
        }
    } else {
        const float clear[4] = {0.055f, 0.067f, 0.086f, 1.0f};
        context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(), clear);
        swapChain_->Present(1, 0);
    }
}

void D3D11VideoWidget::wheelEvent(QWheelEvent* event)
{
    const double steps = static_cast<double>(event->angleDelta().y()) / 120.0;
    if (qFuzzyIsNull(steps)) {
        event->ignore();
        return;
    }
    ViewTransform next = viewTransform_;
    next.scale *= std::pow(1.15, steps);
    next.normalize();
    setViewTransform(next, true);
    event->accept();
}

void D3D11VideoWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && viewTransform_.scale > 1.000001) {
        dragging_ = true;
        lastMousePosition_ = event->position().toPoint();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::RightButton) {
        setViewTransform(ViewTransform{}, true);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void D3D11VideoWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (dragging_) {
        const QPoint current = event->position().toPoint();
        const QPoint delta = current - lastMousePosition_;
        lastMousePosition_ = current;
        ViewTransform next = viewTransform_;
        next.panX -= static_cast<double>(delta.x()) / qMax(1, width()) / next.scale;
        next.panY -= static_cast<double>(delta.y()) / qMax(1, height()) / next.scale;
        next.normalize();
        setViewTransform(next, true);
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void D3D11VideoWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && dragging_) {
        dragging_ = false;
        unsetCursor();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void D3D11VideoWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (swapChain_) {
        renderTargetView_.Reset();
        releaseVideoProcessor();
        const HRESULT result = swapChain_->ResizeBuffers(
            0, static_cast<UINT>(qMax(1, width())), static_cast<UINT>(qMax(1, height())),
            DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(result)) {
            setRenderError(QStringLiteral("Swap-chain resize failed: %1").arg(hresultText(result)));
            return;
        }
        createRenderTarget();
    }
    update();
}

bool D3D11VideoWidget::ensureSwapChain()
{
    if (swapChain_) {
        return true;
    }
    if (swapChainFailed_ || !context_ || !context_->device()) {
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    HRESULT result = context_->device()->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
    if (SUCCEEDED(result)) {
        result = dxgiDevice->GetAdapter(adapter.GetAddressOf());
    }
    if (SUCCEEDED(result)) {
        result = adapter->GetParent(IID_PPV_ARGS(&factory));
    }
    if (FAILED(result)) {
        swapChainFailed_ = true;
        setRenderError(QStringLiteral("Could not obtain DXGI factory: %1").arg(hresultText(result)));
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = static_cast<UINT>(qMax(1, width()));
    description.Height = static_cast<UINT>(qMax(1, height()));
    DXGI_FORMAT swapChainFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    DXGI_COLOR_SPACE_TYPE outputColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    bool wantHdrOutput = false;
    if (outputMode_ == DisplayOutput::Hdr10) {
        swapChainFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
        outputColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        wantHdrOutput = true;
    } else if (outputMode_ == DisplayOutput::ScRgb) {
        swapChainFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        outputColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
        wantHdrOutput = true;
    }
    description.Format = swapChainFormat;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    result = factory->CreateSwapChainForHwnd(
        context_->device(), reinterpret_cast<HWND>(winId()), &description,
        nullptr, nullptr, swapChain_.GetAddressOf());
    if (FAILED(result)) {
        swapChainFailed_ = true;
        setRenderError(QStringLiteral("CreateSwapChainForHwnd failed: %1").arg(hresultText(result)));
        return false;
    }
    factory->MakeWindowAssociation(reinterpret_cast<HWND>(winId()), DXGI_MWA_NO_ALT_ENTER);
    hdr10Active_ = false;
    scrgbActive_ = false;
    if (wantHdrOutput) {
        Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain3;
        if (SUCCEEDED(swapChain_.As(&swapChain3))) {
            UINT support = 0;
            if (SUCCEEDED(swapChain3->CheckColorSpaceSupport(outputColorSpace, &support))
                && (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0
                && SUCCEEDED(swapChain3->SetColorSpace1(outputColorSpace))) {
                hdr10Active_ = outputMode_ == DisplayOutput::Hdr10;
                scrgbActive_ = outputMode_ == DisplayOutput::ScRgb;
            }
        }
        if (!hdr10Active_ && !scrgbActive_) {
            // The output cannot present this colour space: recreate the swap
            // chain in SDR instead of presenting HDR values as SDR.
            outputMode_ = DisplayOutput::Sdr;
            swapChain_.Reset();
            renderTargetView_.Reset();
            return ensureSwapChain();
        }
    }
    return createRenderTarget();
}

bool D3D11VideoWidget::createRenderTarget()
{
    if (renderTargetView_ || !swapChain_) {
        return renderTargetView_ != nullptr;
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT result = swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (SUCCEEDED(result)) {
        result = context_->device()->CreateRenderTargetView(
            backBuffer.Get(), nullptr, renderTargetView_.GetAddressOf());
    }
    if (FAILED(result)) {
        setRenderError(QStringLiteral("Could not create swap-chain render target: %1").arg(hresultText(result)));
        return false;
    }
    return true;
}

bool D3D11VideoWidget::createSoftwarePipeline()
{
    if (vertexShader_ && pixelShader_ && sampler_) {
        return true;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> vertexByteCode;
    Microsoft::WRL::ComPtr<ID3DBlob> pixelByteCode;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    HRESULT result = D3DCompile(
        kVideoShader, sizeof(kVideoShader) - 1, "VideoRender.hlsl", nullptr, nullptr,
        "VSMain", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        vertexByteCode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)) {
        setRenderError(QStringLiteral("Vertex shader compilation failed: %1").arg(hresultText(result)));
        return false;
    }
    errors.Reset();
    result = D3DCompile(
        kVideoShader, sizeof(kVideoShader) - 1, "VideoRender.hlsl", nullptr, nullptr,
        "PSMain", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        pixelByteCode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)) {
        setRenderError(QStringLiteral("Pixel shader compilation failed: %1").arg(hresultText(result)));
        return false;
    }

    result = context_->device()->CreateVertexShader(
        vertexByteCode->GetBufferPointer(), vertexByteCode->GetBufferSize(),
        nullptr, vertexShader_.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = context_->device()->CreatePixelShader(
            pixelByteCode->GetBufferPointer(), pixelByteCode->GetBufferSize(),
            nullptr, pixelShader_.GetAddressOf());
    }
    if (FAILED(result)) {
        setRenderError(QStringLiteral("Could not create video shaders: %1").arg(hresultText(result)));
        return false;
    }

    D3D11_SAMPLER_DESC samplerDescription{};
    samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
    result = context_->device()->CreateSamplerState(
        &samplerDescription, sampler_.GetAddressOf());
    if (FAILED(result)) {
        setRenderError(QStringLiteral("Could not create video sampler: %1").arg(hresultText(result)));
        return false;
    }
    return true;
}

bool D3D11VideoWidget::ensureOverlayResources(const unsigned char* bits, int width, int height)
{
    if (!context_ || !bits || width <= 0 || height <= 0) {
        return false;
    }
    ID3D11Device* device = context_->device();
    ID3D11DeviceContext* immediate = context_->immediateContext();
    if (!device || !immediate) {
        return false;
    }

    if (!overlayBlend_) {
        D3D11_BLEND_DESC blend{};
        auto& target = blend.RenderTarget[0];
        target.BlendEnable = TRUE;
        target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
        target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        target.BlendOp = D3D11_BLEND_OP_ADD;
        target.SrcBlendAlpha = D3D11_BLEND_ONE;
        target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&blend, overlayBlend_.GetAddressOf()))) {
            return false;
        }
    }

    if (!overlayTexture_ || overlayTextureWidth_ != width || overlayTextureHeight_ != height) {
        overlayTexture_.Reset();
        overlayTextureView_.Reset();
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(width);
        description.Height = static_cast<UINT>(height);
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DYNAMIC;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateTexture2D(&description, nullptr, overlayTexture_.GetAddressOf()))) {
            return false;
        }
        if (FAILED(device->CreateShaderResourceView(
                overlayTexture_.Get(), nullptr, overlayTextureView_.GetAddressOf()))) {
            return false;
        }
        overlayTextureWidth_ = width;
        overlayTextureHeight_ = height;
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(immediate->Map(overlayTexture_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    const int stride = width * 4;
    for (int row = 0; row < height; ++row) {
        std::memcpy(static_cast<unsigned char*>(mapped.pData) + row * mapped.RowPitch,
                    bits + row * stride, static_cast<size_t>(stride));
    }
    immediate->Unmap(overlayTexture_.Get(), 0);
    return true;
}

void D3D11VideoWidget::drawOverlay()
{
    if (!context_ || !context_->isInitialized() || !swapChain_ || !currentFrame_) {
        return;
    }
    const int sourceWidth = currentFrame_->width;
    const int sourceHeight = currentFrame_->height;
    const int boxWidth = width();
    const int boxHeight = height();
    if (sourceWidth <= 0 || sourceHeight <= 0 || boxWidth <= 0 || boxHeight <= 0) {
        return;
    }

    const double sourceAspect = static_cast<double>(sourceWidth) / sourceHeight;
    const double boxAspect = static_cast<double>(boxWidth) / boxHeight;
    int contentWidth = boxWidth;
    int contentHeight = boxHeight;
    if (boxAspect > sourceAspect) {
        contentWidth = qRound(boxHeight * sourceAspect);
    } else {
        contentHeight = qRound(boxWidth / sourceAspect);
    }
    const double percent = 100.0 * contentWidth / sourceWidth;
    const double zoom = viewTransform_.scale;
    QString text;
    if (!labelPrefix_.isEmpty()) {
        text += labelPrefix_ + QStringLiteral(" · ");
    }
    text += QStringLiteral("%1×%2 → %3×%4 · display %5% · zoom %6×")
        .arg(sourceWidth)
        .arg(sourceHeight)
        .arg(contentWidth)
        .arg(contentHeight)
        .arg(percent, 0, 'f', 1)
        .arg(zoom, 0, 'f', 2);
    if (zoom > 1.0001) {
        text += QStringLiteral(" · visible %1×%2 · effective %3%")
            .arg(qMax(1, qRound(sourceWidth / zoom)))
            .arg(qMax(1, qRound(sourceHeight / zoom)))
            .arg(percent * zoom, 0, 'f', 1);
    }
    const std::wstring wideText = text.toStdWString();

    const int stripWidth = boxWidth;
    const int stripHeight = 26;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = stripWidth;
    info.bmiHeader.biHeight = -stripHeight;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!memory || !bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        if (screen) ReleaseDC(nullptr, screen);
        return;
    }
    HGDIOBJ oldBitmap = SelectObject(memory, bitmap);
    std::memset(bits, 0, static_cast<size_t>(stripWidth) * stripHeight * 4);
    SetBkMode(memory, TRANSPARENT);
    SetTextColor(memory, RGB(240, 245, 252));
    HFONT font = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(memory, font);
    RECT rectangle{8, 0, stripWidth - 8, stripHeight};
    DrawTextW(memory, wideText.c_str(), -1, &rectangle,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(memory, oldFont);
    DeleteObject(font);

    auto* pixels = reinterpret_cast<unsigned int*>(bits);
    const int pixelCount = stripWidth * stripHeight;
    for (int i = 0; i < pixelCount; ++i) {
        const unsigned int value = pixels[i];
        if ((value & 0x00ffffffu) != 0) {
            pixels[i] = (value & 0x00ffffffu) | 0xff000000u;
        }
    }

    const bool uploaded = ensureOverlayResources(static_cast<const unsigned char*>(bits),
                                                 stripWidth, stripHeight);

    SelectObject(memory, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);

    if (!uploaded || !overlayTextureView_ || !overlayBlend_ || !createSoftwarePipeline()) {
        return;
    }

    ID3D11DeviceContext* immediate = context_->immediateContext();
    ID3D11RenderTargetView* renderTarget = renderTargetView_.Get();
    immediate->OMSetRenderTargets(1, &renderTarget, nullptr);
    D3D11_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(stripWidth);
    viewport.Height = static_cast<float>(stripHeight);
    viewport.MaxDepth = 1.0f;
    immediate->RSSetViewports(1, &viewport);
    immediate->VSSetShader(vertexShader_.Get(), nullptr, 0);
    immediate->PSSetShader(pixelShader_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* resource = overlayTextureView_.Get();
    immediate->PSSetShaderResources(0, 1, &resource);
    ID3D11SamplerState* sampler = sampler_.Get();
    immediate->PSSetSamplers(0, 1, &sampler);
    const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    immediate->OMSetBlendState(overlayBlend_.Get(), blendFactor, 0xffffffffu);
    immediate->Draw(3, 0);
    immediate->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
    ID3D11ShaderResourceView* nullView = nullptr;
    immediate->PSSetShaderResources(0, 1, &nullView);

    D3D11_VIEWPORT fullViewport{};
    fullViewport.Width = static_cast<float>(qMax(1, boxWidth));
    fullViewport.Height = static_cast<float>(qMax(1, boxHeight));
    fullViewport.MaxDepth = 1.0f;
    immediate->RSSetViewports(1, &fullViewport);
}

bool D3D11VideoWidget::ensurePqScRgbShader()
{
    if (pqScRgbShader_) {
        return true;
    }
    if (pqScRgbShaderTried_ || !context_ || !context_->device()) {
        return false;
    }
    pqScRgbShaderTried_ = true;
    Microsoft::WRL::ComPtr<ID3DBlob> byteCode;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    const HRESULT result = D3DCompile(
        kPqScRgbShader, sizeof(kPqScRgbShader) - 1, "PqScRgb.hlsl", nullptr, nullptr,
        "PSPqToScRgb", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        byteCode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)) {
        if (errors && errors->GetBufferSize() > 0) {
            setRenderError(QString::fromLocal8Bit(
                static_cast<const char*>(errors->GetBufferPointer()),
                static_cast<int>(errors->GetBufferSize())));
        }
        return false;
    }
    return SUCCEEDED(context_->device()->CreatePixelShader(
        byteCode->GetBufferPointer(), byteCode->GetBufferSize(), nullptr,
        pqScRgbShader_.GetAddressOf()));
}

bool D3D11VideoWidget::renderPqFrame(const AVFrame* frame)
{
    if (!frame || frame->format != AV_PIX_FMT_X2RGB10LE || frame->width <= 0
        || frame->height <= 0 || !createSoftwarePipeline()) {
        return false;
    }
    if (!ensureSwapChain() || !createRenderTarget() || !renderTargetView_) {
        return false;
    }
    ID3D11Device* device = context_->device();
    ID3D11DeviceContext* immediate = context_->immediateContext();
    if (!device || !immediate) {
        return false;
    }
    if (!pqTexture_ || pqTextureWidth_ != frame->width || pqTextureHeight_ != frame->height) {
        pqTextureView_.Reset();
        pqTexture_.Reset();
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(frame->width);
        description.Height = static_cast<UINT>(frame->height);
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&description, nullptr, pqTexture_.GetAddressOf()))) {
            return false;
        }
        if (FAILED(device->CreateShaderResourceView(
                pqTexture_.Get(), nullptr, pqTextureView_.GetAddressOf()))) {
            return false;
        }
        pqTextureWidth_ = frame->width;
        pqTextureHeight_ = frame->height;
    }
    immediate->UpdateSubresource(pqTexture_.Get(), 0, nullptr, frame->data[0],
                                 static_cast<UINT>(frame->linesize[0]), 0);

    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    immediate->ClearRenderTargetView(renderTargetView_.Get(), clear);
    immediate->OMSetRenderTargets(1, renderTargetView_.GetAddressOf(), nullptr);
    const double aspect = static_cast<double>(frame->width) / qMax(1, frame->height);
    const double widgetAspect = static_cast<double>(qMax(1, width())) / qMax(1, height());
    D3D11_VIEWPORT viewport{};
    if (widgetAspect > aspect) {
        viewport.Height = static_cast<float>(qMax(1, height()));
        viewport.Width = static_cast<float>(viewport.Height * aspect);
        viewport.TopLeftX = (static_cast<float>(width()) - viewport.Width) * 0.5f;
    } else {
        viewport.Width = static_cast<float>(qMax(1, width()));
        viewport.Height = static_cast<float>(viewport.Width / aspect);
        viewport.TopLeftY = (static_cast<float>(height()) - viewport.Height) * 0.5f;
    }
    viewport.MaxDepth = 1.0f;
    immediate->RSSetViewports(1, &viewport);
    immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    immediate->VSSetShader(vertexShader_.Get(), nullptr, 0);
    ID3D11PixelShader* pixelShader = pixelShader_.Get();
    if (outputMode_ == DisplayOutput::ScRgb) {
        if (!ensurePqScRgbShader()) {
            return false;
        }
        pixelShader = pqScRgbShader_.Get();
    }
    immediate->PSSetShader(pixelShader, nullptr, 0);
    ID3D11ShaderResourceView* resource = pqTextureView_.Get();
    immediate->PSSetShaderResources(0, 1, &resource);
    ID3D11SamplerState* sampler = sampler_.Get();
    immediate->PSSetSamplers(0, 1, &sampler);
    immediate->Draw(3, 0);
    ID3D11ShaderResourceView* nullView = nullptr;
    immediate->PSSetShaderResources(0, 1, &nullView);

    const HRESULT presentResult = swapChain_->Present(1, 0);
    if (FAILED(presentResult)) {
        setRenderError(QStringLiteral("HDR10 swap-chain present failed: %1")
                           .arg(hresultText(presentResult)));
        return false;
    }
    renderStatus_ = outputMode_ == DisplayOutput::ScRgb
        ? QStringLiteral("HDR scRGB frame presented (R16G16B16A16_FLOAT)")
        : QStringLiteral("HDR10 PQ frame presented (R10G10B10A2)");
    return true;
}

bool D3D11VideoWidget::renderComparisonPair()
{
    if (comparisonReference_.isNull() || comparisonCandidate_.isNull()
        || !context_ || !context_->device() || !context_->immediateContext()) {
        return false;
    }
    if (!compositorTried_) {
        compositorTried_ = true;
        QString error;
        if (!compositor_.initialize(context_->device(), &error)) {
            setRenderError(error);
            return false;
        }
    }
    const int width = comparisonReference_.width();
    const int height = comparisonReference_.height();
    if (width <= 0 || height <= 0) {
        return false;
    }
    ID3D11Device* device = context_->device();
    if (!comparisonReferenceTexture_ || !comparisonCandidateTexture_
        || comparisonTextureWidth_ != width || comparisonTextureHeight_ != height) {
        comparisonReferenceView_.Reset();
        comparisonReferenceTexture_.Reset();
        comparisonCandidateView_.Reset();
        comparisonCandidateTexture_.Reset();
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(width);
        description.Height = static_cast<UINT>(height);
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(
                &description, nullptr, comparisonReferenceTexture_.GetAddressOf()))
            || FAILED(device->CreateShaderResourceView(
                comparisonReferenceTexture_.Get(), nullptr,
                comparisonReferenceView_.GetAddressOf()))
            || FAILED(device->CreateTexture2D(
                &description, nullptr, comparisonCandidateTexture_.GetAddressOf()))
            || FAILED(device->CreateShaderResourceView(
                comparisonCandidateTexture_.Get(), nullptr,
                comparisonCandidateView_.GetAddressOf()))) {
            setRenderError(QStringLiteral("Could not allocate comparison textures"));
            return false;
        }
        comparisonTextureWidth_ = width;
        comparisonTextureHeight_ = height;
    }
    context_->immediateContext()->UpdateSubresource(
        comparisonReferenceTexture_.Get(), 0, nullptr,
        comparisonReference_.constBits(),
        static_cast<UINT>(comparisonReference_.bytesPerLine()), 0);
    context_->immediateContext()->UpdateSubresource(
        comparisonCandidateTexture_.Get(), 0, nullptr,
        comparisonCandidate_.constBits(),
        static_cast<UINT>(comparisonCandidate_.bytesPerLine()), 0);

    if (!ensureSwapChain() || !createRenderTarget()) {
        return false;
    }
    const double aspect = static_cast<double>(width) / qMax(1, height);
    const double widgetAspect = static_cast<double>(qMax(1, this->width()))
        / qMax(1, this->height());
    int viewportWidth = qMax(1, this->width());
    int viewportHeight = qMax(1, this->height());
    int viewportX = 0;
    int viewportY = 0;
    if (widgetAspect > aspect) {
        viewportWidth = qRound(viewportHeight * aspect);
        viewportX = (this->width() - viewportWidth) / 2;
    } else {
        viewportHeight = qRound(viewportWidth / aspect);
        viewportY = (this->height() - viewportHeight) / 2;
    }

    D3D11Compositor::Params params;
    params.mode = D3D11Compositor::fromCompareMode(comparisonMode_);
    params.wipePosition = static_cast<float>(comparisonWipePosition_);
    params.overlayOpacity = static_cast<float>(comparisonOverlayOpacity_);
    params.blinkShowCandidate = comparisonBlinkCandidate_;
    compositor_.compose(
        context_->immediateContext(), comparisonReferenceView_.Get(),
        comparisonCandidateView_.Get(), renderTargetView_.Get(),
        params,
        viewportX, viewportY, viewportWidth, viewportHeight);
    const HRESULT presentResult = swapChain_->Present(1, 0);
    if (FAILED(presentResult)) {
        setRenderError(QStringLiteral("Comparison present failed: %1")
                           .arg(hresultText(presentResult)));
        return false;
    }
    renderStatus_ = QStringLiteral("Comparison composed on GPU (mode %1)")
                        .arg(comparisonMode_);
    return true;
}

void D3D11VideoWidget::setCompositionView(
    ID3D11ShaderResourceView* view, const QRectF& normalizedSource)
{
    compositionView_ = view;
    compositionRect_ = normalizedSource;
    compositionActive_ = view != nullptr;
    update();
}

bool D3D11VideoWidget::ensureComposedPipeline()
{
    if (composedShader_ && composedParams_) {
        return true;
    }
    if (composedPipelineTried_ || !context_ || !context_->device()) {
        return composedShader_ != nullptr;
    }
    composedPipelineTried_ = true;
    if (!createSoftwarePipeline()) {
        return false;
    }
    Microsoft::WRL::ComPtr<ID3DBlob> byteCode;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    if (FAILED(D3DCompile(
            kComposedShader, sizeof(kComposedShader) - 1, "Composed.hlsl", nullptr, nullptr,
            "PSComposed", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
            byteCode.GetAddressOf(), errors.GetAddressOf()))) {
        return false;
    }
    if (FAILED(context_->device()->CreatePixelShader(
            byteCode->GetBufferPointer(), byteCode->GetBufferSize(), nullptr,
            composedShader_.GetAddressOf()))) {
        return false;
    }
    D3D11_BUFFER_DESC description{};
    description.ByteWidth = 16;
    description.Usage = D3D11_USAGE_DYNAMIC;
    description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(context_->device()->CreateBuffer(
        &description, nullptr, composedParams_.GetAddressOf()));
}

bool D3D11VideoWidget::renderCompositionView()
{
    if (!compositionActive_ || !compositionView_ || !context_
        || !context_->immediateContext()) {
        return false;
    }
    if (!ensureComposedPipeline() || !ensureSwapChain() || !createRenderTarget()) {
        return false;
    }
    ID3D11DeviceContext* immediate = context_->immediateContext();
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(immediate->Map(composedParams_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    const float rect[4] = {
        static_cast<float>(compositionRect_.x()),
        static_cast<float>(compositionRect_.y()),
        static_cast<float>(compositionRect_.width()),
        static_cast<float>(compositionRect_.height())};
    std::memcpy(mapped.pData, rect, sizeof(rect));
    immediate->Unmap(composedParams_.Get(), 0);

    D3D11_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(qMax(1, width()));
    viewport.Height = static_cast<float>(qMax(1, height()));
    viewport.MaxDepth = 1.0f;
    immediate->RSSetViewports(1, &viewport);
    immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    immediate->OMSetRenderTargets(1, renderTargetView_.GetAddressOf(), nullptr);
    immediate->VSSetShader(vertexShader_.Get(), nullptr, 0);
    immediate->PSSetShader(composedShader_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* view = compositionView_.Get();
    immediate->PSSetShaderResources(0, 1, &view);
    ID3D11SamplerState* sampler = sampler_.Get();
    immediate->PSSetSamplers(0, 1, &sampler);
    ID3D11Buffer* buffer = composedParams_.Get();
    immediate->PSSetConstantBuffers(0, 1, &buffer);
    immediate->Draw(3, 0);
    if (FAILED(swapChain_->Present(1, 0))) {
        return false;
    }
    renderStatus_ = QStringLiteral("Composition region presented");
    return true;
}

bool D3D11VideoWidget::readBackBuffer(QImage& image)
{
    image = {};
    if (!swapChain_ || !context_ || !context_->device()) {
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

bool D3D11VideoWidget::renderSoftwareImage(const QImage& sourceImage, bool applyViewTransform)
{
    if (sourceImage.isNull() || !createSoftwarePipeline()) {
        return false;
    }

    QImage image = sourceImage.format() == QImage::Format_ARGB32
        ? sourceImage : sourceImage.convertToFormat(QImage::Format_ARGB32);
    if (image.isNull()) {
        return false;
    }

    if (applyViewTransform && viewTransform_.scale > 1.000001) {
        const double scale = viewTransform_.scale;
        const int cropWidth = qMax(1, qRound(image.width() / scale));
        const int cropHeight = qMax(1, qRound(image.height() / scale));
        const double centerX = 0.5 + viewTransform_.panX;
        const double centerY = 0.5 + viewTransform_.panY;
        const int left = qBound(0, qRound(centerX * image.width() - cropWidth * 0.5),
                                qMax(0, image.width() - cropWidth));
        const int top = qBound(0, qRound(centerY * image.height() - cropHeight * 0.5),
                               qMax(0, image.height() - cropHeight));
        image = image.copy(QRect(left, top, cropWidth, cropHeight));
    }

    // Fill mode crops the frame to the widget aspect instead of letterboxing it.
    if (fillMode_ && !image.isNull()) {
        const double targetAspect = static_cast<double>(qMax(1, width())) / qMax(1, height());
        const double imageAspect = static_cast<double>(image.width()) / qMax(1, image.height());
        int croppedWidth = image.width();
        int croppedHeight = image.height();
        if (imageAspect > targetAspect) {
            croppedWidth = qMax(1, qRound(image.height() * targetAspect));
        } else {
            croppedHeight = qMax(1, qRound(image.width() / targetAspect));
        }
        image = image.copy((image.width() - croppedWidth) / 2,
                           (image.height() - croppedHeight) / 2,
                           croppedWidth, croppedHeight);
    }

    if (!softwareTexture_ || softwareTextureWidth_ != image.width()
        || softwareTextureHeight_ != image.height()) {
        softwareTextureView_.Reset();
        softwareTexture_.Reset();
        D3D11_TEXTURE2D_DESC textureDescription{};
        textureDescription.Width = static_cast<UINT>(image.width());
        textureDescription.Height = static_cast<UINT>(image.height());
        textureDescription.MipLevels = 1;
        textureDescription.ArraySize = 1;
        textureDescription.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        textureDescription.SampleDesc.Count = 1;
        textureDescription.Usage = D3D11_USAGE_DEFAULT;
        textureDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        HRESULT result = context_->device()->CreateTexture2D(
            &textureDescription, nullptr, softwareTexture_.GetAddressOf());
        if (SUCCEEDED(result)) {
            result = context_->device()->CreateShaderResourceView(
                softwareTexture_.Get(), nullptr, softwareTextureView_.GetAddressOf());
        }
        if (FAILED(result)) {
            setRenderError(QStringLiteral("Could not allocate software frame texture: %1").arg(hresultText(result)));
            return false;
        }
        softwareTextureWidth_ = image.width();
        softwareTextureHeight_ = image.height();
    }

    context_->immediateContext()->UpdateSubresource(
        softwareTexture_.Get(), 0, nullptr, image.constBits(),
        static_cast<UINT>(image.bytesPerLine()), 0);

    const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(), clear);
    context_->immediateContext()->OMSetRenderTargets(1, renderTargetView_.GetAddressOf(), nullptr);
    const double aspect = static_cast<double>(image.width()) / qMax(1, image.height());
    const double widgetAspect = static_cast<double>(qMax(1, width())) / qMax(1, height());
    D3D11_VIEWPORT viewport{};
    if (widgetAspect > aspect) {
        viewport.Height = static_cast<float>(qMax(1, height()));
        viewport.Width = static_cast<float>(viewport.Height * aspect);
        viewport.TopLeftX = (static_cast<float>(width()) - viewport.Width) * 0.5f;
    } else {
        viewport.Width = static_cast<float>(qMax(1, width()));
        viewport.Height = static_cast<float>(viewport.Width / aspect);
        viewport.TopLeftY = (static_cast<float>(height()) - viewport.Height) * 0.5f;
    }
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    context_->immediateContext()->RSSetViewports(1, &viewport);
    context_->immediateContext()->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->immediateContext()->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context_->immediateContext()->PSSetShader(pixelShader_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* resourceView = softwareTextureView_.Get();
    context_->immediateContext()->PSSetShaderResources(0, 1, &resourceView);
    ID3D11SamplerState* sampler = sampler_.Get();
    context_->immediateContext()->PSSetSamplers(0, 1, &sampler);
    context_->immediateContext()->Draw(3, 0);
    ID3D11ShaderResourceView* nullView = nullptr;
    context_->immediateContext()->PSSetShaderResources(0, 1, &nullView);

    drawOverlay();

    const HRESULT presentResult = swapChain_->Present(1, 0);
    if (FAILED(presentResult)) {
        setRenderError(QStringLiteral("Swap-chain present failed: %1").arg(hresultText(presentResult)));
        return false;
    }
    renderStatus_ = QStringLiteral("Software frame uploaded to D3D11 texture");
    return true;
}

bool D3D11VideoWidget::ensureVideoProcessor(
    ID3D11Texture2D* sourceTexture, const D3D11_TEXTURE2D_DESC& sourceDescription)
{
    if (videoProcessor_ && processorWidth_ == static_cast<int>(sourceDescription.Width)
        && processorHeight_ == static_cast<int>(sourceDescription.Height)
        && processorFormat_ == sourceDescription.Format
        && processorOutputWidth_ == qMax(1, width())
        && processorOutputHeight_ == qMax(1, height())) {
        return true;
    }

    releaseVideoProcessor();
    HRESULT result = context_->device()->QueryInterface(IID_PPV_ARGS(&videoDevice_));
    if (SUCCEEDED(result)) {
        result = context_->immediateContext()->QueryInterface(IID_PPV_ARGS(&videoContext_));
    }
    if (SUCCEEDED(result)) {
        // D3D11.1 exposes explicit BT.2020/PQ/HLG color-space signalling.
        context_->immediateContext()->QueryInterface(IID_PPV_ARGS(&videoContext1_));
    }
    if (FAILED(result)) {
        setRenderError(QStringLiteral("D3D11 video interfaces unavailable: %1").arg(hresultText(result)));
        return false;
    }

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC contentDescription{};
    contentDescription.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    contentDescription.InputFrameRate = {60, 1};
    contentDescription.InputWidth = sourceDescription.Width;
    contentDescription.InputHeight = sourceDescription.Height;
    contentDescription.OutputFrameRate = {60, 1};
    contentDescription.OutputWidth = static_cast<UINT>(qMax(1, width()));
    contentDescription.OutputHeight = static_cast<UINT>(qMax(1, height()));
    contentDescription.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    result = videoDevice_->CreateVideoProcessorEnumerator(
        &contentDescription, processorEnumerator_.GetAddressOf());
    if (FAILED(result)) {
        setRenderError(QStringLiteral("CreateVideoProcessorEnumerator failed: %1").arg(hresultText(result)));
        return false;
    }

    UINT formatSupport = 0;
    result = processorEnumerator_->CheckVideoProcessorFormat(sourceDescription.Format, &formatSupport);
    if (FAILED(result) || (formatSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) == 0) {
        setRenderError(QStringLiteral("D3D11 video processor does not accept source texture format %1.")
            .arg(static_cast<int>(sourceDescription.Format)));
        return false;
    }

    UINT outputSupport = 0;
    result = processorEnumerator_->CheckVideoProcessorFormat(
        DXGI_FORMAT_B8G8R8A8_UNORM, &outputSupport);
    if (FAILED(result) || (outputSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT) == 0) {
        setRenderError(QStringLiteral("D3D11 video processor cannot output BGRA8 for this device."));
        return false;
    }

    result = videoDevice_->CreateVideoProcessor(
        processorEnumerator_.Get(), 0, videoProcessor_.GetAddressOf());
    if (FAILED(result)) {
        setRenderError(QStringLiteral("CreateVideoProcessor failed: %1").arg(hresultText(result)));
        return false;
    }

    processorWidth_ = static_cast<int>(sourceDescription.Width);
    processorHeight_ = static_cast<int>(sourceDescription.Height);
    processorOutputWidth_ = qMax(1, width());
    processorOutputHeight_ = qMax(1, height());
    processorFormat_ = sourceDescription.Format;
    Q_UNUSED(sourceTexture);
    return true;
}

bool D3D11VideoWidget::renderHardwareFrame(const AVFrame* frame)
{
    if (!frame || frame->format != AV_PIX_FMT_D3D11 || !frame->data[0]) {
        return false;
    }

    auto* sourceTexture = reinterpret_cast<ID3D11Texture2D*>(frame->data[0]);
    D3D11_TEXTURE2D_DESC sourceDescription{};
    sourceTexture->GetDesc(&sourceDescription);
    if (!ensureVideoProcessor(sourceTexture, sourceDescription)) {
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT result = swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(result)) {
        setRenderError(QStringLiteral("Could not obtain swap-chain buffer: %1").arg(hresultText(result)));
        return false;
    }

    const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(), black);

    Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> outputView;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDescription{};
    outputDescription.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    outputDescription.Texture2D.MipSlice = 0;
    result = videoDevice_->CreateVideoProcessorOutputView(
        backBuffer.Get(), processorEnumerator_.Get(), &outputDescription, outputView.GetAddressOf());
    if (FAILED(result)) {
        setRenderError(QStringLiteral("CreateVideoProcessorOutputView failed: %1").arg(hresultText(result)));
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> inputView;
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDescription{};
    inputDescription.FourCC = 0;
    inputDescription.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    inputDescription.Texture2D.MipSlice = 0;
    inputDescription.Texture2D.ArraySlice = static_cast<UINT>(
        reinterpret_cast<std::uintptr_t>(frame->data[1]));
    result = videoDevice_->CreateVideoProcessorInputView(
        sourceTexture, processorEnumerator_.Get(), &inputDescription, inputView.GetAddressOf());
    if (FAILED(result)) {
        setRenderError(QStringLiteral("CreateVideoProcessorInputView failed: %1").arg(hresultText(result)));
        return false;
    }

    const double cropScale = viewTransform_.scale;
    const LONG cropWidth = qMax<LONG>(1, static_cast<LONG>(frame->width / cropScale));
    const LONG cropHeight = qMax<LONG>(1, static_cast<LONG>(frame->height / cropScale));
    const double centerX = 0.5 + viewTransform_.panX;
    const double centerY = 0.5 + viewTransform_.panY;
    const LONG cropLeft = qBound<LONG>(0L,
        static_cast<LONG>(qRound(centerX * frame->width - cropWidth * 0.5)),
        qMax<LONG>(0L, static_cast<LONG>(frame->width) - cropWidth));
    const LONG cropTop = qBound<LONG>(0L,
        static_cast<LONG>(qRound(centerY * frame->height - cropHeight * 0.5)),
        qMax<LONG>(0L, static_cast<LONG>(frame->height) - cropHeight));
    RECT sourceRect{cropLeft, cropTop, cropLeft + cropWidth, cropTop + cropHeight};
    if (fillMode_) {
        // Crop the source to the widget aspect so the destination can fill the
        // whole tile without black letterbox bars.
        const double targetAspect = static_cast<double>(qMax(1, width())) / qMax(1, height());
        LONG sourceWidthRect = sourceRect.right - sourceRect.left;
        LONG sourceHeightRect = sourceRect.bottom - sourceRect.top;
        if (sourceWidthRect > 0 && sourceHeightRect > 0) {
            const double sourceAspectRect = static_cast<double>(sourceWidthRect) / sourceHeightRect;
            if (sourceAspectRect > targetAspect) {
                const LONG croppedWidth = static_cast<LONG>(qRound(sourceHeightRect * targetAspect));
                sourceRect.left += (sourceWidthRect - croppedWidth) / 2;
                sourceRect.right = sourceRect.left + croppedWidth;
            } else {
                const LONG croppedHeight = static_cast<LONG>(qRound(sourceWidthRect / targetAspect));
                sourceRect.top += (sourceHeightRect - croppedHeight) / 2;
                sourceRect.bottom = sourceRect.top + croppedHeight;
            }
        }
    }
    const double sourceAspect = static_cast<double>(frame->width) / qMax(1, frame->height);
    const double widgetAspect = static_cast<double>(qMax(1, width())) / qMax(1, height());
    RECT destinationRect{};
    if (fillMode_) {
        destinationRect = {0, 0, width(), height()};
    } else if (widgetAspect > sourceAspect) {
        const LONG destinationWidth = static_cast<LONG>(height() * sourceAspect);
        destinationRect = {(width() - destinationWidth) / 2, 0,
                           (width() + destinationWidth) / 2, height()};
    } else {
        const LONG destinationHeight = static_cast<LONG>(width() / sourceAspect);
        destinationRect = {0, (height() - destinationHeight) / 2,
                           width(), (height() + destinationHeight) / 2};
    }
    videoContext_->VideoProcessorSetStreamFrameFormat(
        videoProcessor_.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
    videoContext_->VideoProcessorSetStreamSourceRect(
        videoProcessor_.Get(), 0, TRUE, &sourceRect);
    videoContext_->VideoProcessorSetStreamDestRect(
        videoProcessor_.Get(), 0, TRUE, &destinationRect);
    videoContext_->VideoProcessorSetOutputTargetRect(
        videoProcessor_.Get(), TRUE, &destinationRect);

    D3D11_VIDEO_PROCESSOR_COLOR_SPACE colorSpace{};
    colorSpace.Usage = 0;
    colorSpace.RGB_Range = 0;
    colorSpace.YCbCr_Matrix = (frame->colorspace == AVCOL_SPC_BT709
        || frame->colorspace == AVCOL_SPC_BT2020_NCL
        || frame->colorspace == AVCOL_SPC_BT2020_CL
        || (frame->colorspace == AVCOL_SPC_UNSPECIFIED && frame->width >= 1280)) ? 1 : 0;
    colorSpace.YCbCr_xvYCC = 0;
    colorSpace.Nominal_Range = frame->color_range == AVCOL_RANGE_JPEG ? 1 : 2;
    videoContext_->VideoProcessorSetStreamColorSpace(videoProcessor_.Get(), 0, &colorSpace);

    if (videoContext1_) {
        DXGI_COLOR_SPACE_TYPE inputColorSpace = DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
        if (frame->colorspace == AVCOL_SPC_BT2020_NCL
            || frame->colorspace == AVCOL_SPC_BT2020_CL) {
            if (frame->color_trc == AVCOL_TRC_SMPTE2084) {
                inputColorSpace = DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020;
            } else if (frame->color_trc == AVCOL_TRC_ARIB_STD_B67) {
                inputColorSpace = frame->color_range == AVCOL_RANGE_JPEG
                    ? DXGI_COLOR_SPACE_YCBCR_FULL_GHLG_TOPLEFT_P2020
                    : DXGI_COLOR_SPACE_YCBCR_STUDIO_GHLG_TOPLEFT_P2020;
            } else {
                inputColorSpace = frame->color_range == AVCOL_RANGE_JPEG
                    ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020
                    : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020;
            }
        } else if (frame->colorspace == AVCOL_SPC_BT709) {
            inputColorSpace = frame->color_range == AVCOL_RANGE_JPEG
                ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709
                : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
        }
        videoContext1_->VideoProcessorSetStreamColorSpace1(
            videoProcessor_.Get(), 0, inputColorSpace);
        // The current preview surface is SDR BGRA8. This signals the intended
        // output gamut/transfer; reference-grade HDR tone mapping remains a separate task.
        videoContext1_->VideoProcessorSetOutputColorSpace1(
            videoProcessor_.Get(), DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    }

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.OutputIndex = 0;
    stream.InputFrameOrField = 0;
    stream.PastFrames = 0;
    stream.FutureFrames = 0;
    stream.pInputSurface = inputView.Get();

    result = videoContext_->VideoProcessorBlt(
        videoProcessor_.Get(), outputView.Get(), 0, 1, &stream);
    if (FAILED(result)) {
        setRenderError(QStringLiteral("VideoProcessorBlt failed: %1").arg(hresultText(result)));
        return false;
    }

    drawOverlay();

    result = swapChain_->Present(1, 0);
    if (FAILED(result)) {
        setRenderError(QStringLiteral("Swap-chain present failed: %1").arg(hresultText(result)));
        return false;
    }
    renderStatus_ = QStringLiteral("D3D11VA surface presented through D3D11 video processor");
    return true;
}

void D3D11VideoWidget::releaseVideoProcessor()
{
    videoProcessor_.Reset();
    processorEnumerator_.Reset();
    videoContext1_.Reset();
    videoContext_.Reset();
    videoDevice_.Reset();
    processorWidth_ = 0;
    processorHeight_ = 0;
    processorOutputWidth_ = 0;
    processorOutputHeight_ = 0;
    processorFormat_ = DXGI_FORMAT_UNKNOWN;
}

void D3D11VideoWidget::setRenderError(const QString& message)
{
    renderStatus_ = message;
}

} // namespace vcs
