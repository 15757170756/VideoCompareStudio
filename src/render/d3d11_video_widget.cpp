#include "ui/ui_text.h"
#include "render/d3d11_video_widget.h"
#include "render/comparison_border.h"
#include <QApplication>

#include <QElapsedTimer>

#include "render/d3d11_context.h"
#include "render/playback_trace.h"
#include "render/view_geometry.h"

#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QMouseEvent>
#include <QTimer>
#include <QWheelEvent>

#include <d3dcompiler.h>
#include <algorithm>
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

cbuffer TextureParams : register(b0) {
    float4 sourceRect;
    float isHud;
};

float4 SampleTexture(VSOutput input) {
    return videoTexture.Sample(linearSampler, sourceRect.xy + input.uv * sourceRect.zw);
}

float4 PSSdr(VSOutput input) : SV_TARGET {
    float4 sdr = SampleTexture(input);
    return float4(sdr.rgb, isHud > 0.5 ? sdr.a : 1.0);
}

float3 SdrToLinear(float3 value) {
    // SDR video is displayed as nominal gamma 2.2 BT.709. GDI HUD colors are sRGB.
    if (isHud > 0.5) {
        return lerp(value / 12.92, pow((value + 0.055) / 1.055, 2.4), step(0.04045, value));
    }
    return pow(value, 2.2);
}

float4 PSSdrToScRgb(VSOutput input) : SV_TARGET {
    float4 sdr = SampleTexture(input);
    // Fixed SDR reference white of 80 nits, i.e. 1.0 in scRGB.
    return float4(SdrToLinear(sdr.rgb), isHud > 0.5 ? sdr.a : 1.0);
}

float3 LinearToPq(float3 value) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    float3 p = pow(max(value, 0.0), m1);
    return pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}

float4 PSSdrToHdr10(VSOutput input) : SV_TARGET {
    float4 sdr = SampleTexture(input);
    const float3x3 bt709To2020 = float3x3(
        0.627404, 0.329283, 0.043313,
        0.069097, 0.919540, 0.011362,
        0.016391, 0.088013, 0.895595);
    if (isHud > 0.5) clip(sdr.a - 0.5);
    return float4(LinearToPq(mul(bt709To2020, SdrToLinear(sdr.rgb)) * (80.0 / 10000.0)), 1.0);
}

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

float4 PSPqToHdr10(VSOutput input) : SV_TARGET {
    // FFmpeg X2RGB10LE stores red in bits 20..29; DXGI samples those as blue.
    return float4(SampleTexture(input).bgr, 1.0);
}

float4 PSPqToScRgb(VSOutput input) : SV_TARGET {
    // R10G10B10A2 samples as PQ code/1023; PQ covers 0..10000 nits.
    // scRGB uses 1.0 == 80 nits, so highlights may exceed 1.0 in FP16.
    float3 pq = SampleTexture(input).bgr;
    float3 lin = PqToLinear(pq) * (10000.0 / 80.0);
    // The PQ buffer is BT.2020; scRGB uses linear BT.709 primaries.
    // Preserve negative components and super-white in the floating target.
    const float3x3 bt2020To709 = float3x3(
         1.660491, -0.587641, -0.072850,
        -0.124550,  1.132900, -0.008349,
        -0.018151, -0.100579,  1.118730);
    return float4(mul(bt2020To709, lin), 1.0);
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
    // A seek or a frame step can land anywhere; refresh the HUD immediately
    // instead of waiting for the two-per-second sampling window.
    if (frame) {
        if (overlayLastPtsUs_ < 0 || frame->timelinePtsUs < overlayLastPtsUs_
            || frame->timelinePtsUs - overlayLastPtsUs_ > 200000) {
            overlaySnapshotPending_ = true;
        }
        overlayLastPtsUs_ = frame->timelinePtsUs;
    }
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
    int mode, double wipePosition, double overlayOpacity, bool blinkShowCandidate,
    ViewTransform referenceView, ViewTransform candidateView)
{
    comparisonReferenceTransform_ = referenceView;
    comparisonCandidateTransform_ = candidateView;
    if (reference.isNull() || candidate.isNull()) {
        clearComparisonPair();
        return;
    }
    const bool highDepth = D3D11Compositor::fromCompareMode(mode) == D3D11Compositor::Mode::Difference
        && reference.format() == QImage::Format_RGBA64 && candidate.format() == QImage::Format_RGBA64
        && reference.size() == candidate.size();
    const auto format = highDepth ? QImage::Format_RGBA64 : QImage::Format_ARGB32;
    QImage referenceImage = reference.convertToFormat(format);
    QImage candidateImage = candidate.convertToFormat(format);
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
    if (qEnvironmentVariableIntValue("VCS_TRACE_VIEW") == 1) {
        qInfo("VCS_VIEW %c %.6f %.6f %.6f", labelSlot_.toLatin1(),
              viewTransform_.scale, viewTransform_.panX, viewTransform_.panY);
    }
    update();
    if (notify && viewTransformCallback_) {
        viewTransformCallback_(viewTransform_);
    }
}

ViewTransform D3D11VideoWidget::viewTransform() const
{
    return viewTransform_;
}

void D3D11VideoWidget::setHudText(QChar slot, const VideoHudText& text)
{
    labelSlot_ = slot;
    if (hudText_ == text) {
        return;
    }
    hudText_ = text;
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
    if (outputMode_ != mode) {
        outputMode_ = mode;
        swapChainFailed_ = false;
        // Select the actual surface on paint, under the immediate-context lock.
        update();
    }
}

D3D11VideoWidget::DisplayOutput D3D11VideoWidget::outputMode() const
{
    return outputMode_;
}

bool D3D11VideoWidget::hdr10Active() const
{
    return swapChain_ && surfaceMode_ == DisplayOutput::Hdr10;
}

bool D3D11VideoWidget::scrgbActive() const
{
    return swapChain_ && surfaceMode_ == DisplayOutput::ScRgb;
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

bool D3D11VideoWidget::event(QEvent* event)
{
    if (event->type() == QEvent::ScreenChangeInternal
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        || event->type() == QEvent::DevicePixelRatioChange
#endif
    ) {
        update();
    }
    return QWidget::event(event);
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
    const GuiPlaybackStage stage("tile_draw");
    if (!context_ || !context_->isInitialized()) {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(14, 17, 22));
        const QImage fallbackImage = !comparisonImage_.isNull()
            ? comparisonImage_
            : (currentFrame_ && !currentFrame_->toneMappedHdr10 ? currentFrame_->softwarePreview : QImage{});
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

    // FFmpeg D3D11VA decode and the video processor share the immediate context.
    // The same recursive mutex is registered as FFmpeg's D3D11VA lock callback.
    static const bool trace = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") == 1;
    QElapsedTimer lockWait;
    if (trace && currentFrame_ && currentFrame_->nativeSdrPreview) lockWait.start();
    const auto waitStart = profile::start();
    std::unique_lock<std::recursive_mutex> contextLock(context_->immediateContextMutex(), std::defer_lock);
    if (captureImage_) {
        contextLock.lock();
    } else if (!contextLock.try_lock()) {
        if (tracePlaybackStages() && !contextRetryTimer_.isValid()) contextRetryTimer_.start();
        if (!presentRetryPending_) {
            presentRetryPending_ = true;
            QTimer::singleShot(8, this, [this] {
                presentRetryPending_ = false;
                if (isVisible()) update();
            });
        }
        return;
    }
    ++frameCount_;
    if (contextRetryTimer_.isValid()) {
        qInfo("VCS_STAGE tile_context_retry %c %lld", labelSlot_.toLatin1(),
              static_cast<long long>(contextRetryTimer_.nsecsElapsed() / 1000));
        contextRetryTimer_.invalidate();
    }
    const int profileSlot = labelSlot_.unicode() - 'A';
    profile::Timer hold{profile::tileHold, profileSlot};
    profile::Owner owner{profile::tileHold, profileSlot};
    profile::elapsed(profile::tileWait, waitStart, profileSlot);
    if (lockWait.isValid()) {
        qInfo("VCS_CONTEXT_WAIT %lld", static_cast<long long>(lockWait.nsecsElapsed() / 1000));
    }
    const bool pair = comparisonPairActive_ && !comparisonReference_.isNull()
        && !comparisonCandidate_.isNull();
    const bool composition = compositionActive_ && compositionView_;
    const bool hardware = !composition && comparisonImage_.isNull() && currentFrame_
        && currentFrame_->hardwareFrame && currentFrame_->nativeFrame && !currentFrame_->toneMappedHdr10
        && !currentFrame_->nativeSdrPreview
        && !(currentFrame_->toneMapped && !currentFrame_->softwarePreview.isNull());
    // The pair compositor (including Difference) and the video processor output
    // SDR codes directly. Keep them on an actual SDR surface, without rejecting
    // the user's HDR request. SDR textures have explicit output shaders instead.
    if (!ensureSwapChain(pair || hardware ? DisplayOutput::Sdr : outputMode_)) return;
    // Normal completion ends the GPU interval just before Present. Close it
    // on failed draws as well, before the shared context lock is released.
    struct FinishQuery {
        D3D11Context* device;
        ~FinishQuery() { device->queries().end(device->immediateContext()); }
    } finish{context_};
    context_->queries().begin(context_->immediateContext(), profile::tileGpu, profileSlot);
    profileDrawStart_ = profile::start();

    if (pair) {
        if (!renderComparisonPair()) presentClear(QStringLiteral("GPU SDR comparison failed"));
        return;
    }
    if (!comparisonImage_.isNull()) {
        if (!renderSoftwareImage(comparisonImage_, false)) {
            presentClear(QStringLiteral("Comparison image presentation failed"));
        }
        return;
    }
    if (composition) {
        if (!renderCompositionView()) presentClear(QStringLiteral("Composition region presentation failed"));
        return;
    }
    if (currentFrame_ && currentFrame_->toneMappedHdr10 && surfaceMode_ != DisplayOutput::Sdr) {
        if (!renderPqFrame(currentFrame_->nativeFrame.get())) {
            presentClear(QStringLiteral("HDR PQ frame presentation failed"));
        }
        return;
    }
    if (currentFrame_ && currentFrame_->nativeSdrPreview) {
        if (!renderNativeSdrPreview()) presentClear(QStringLiteral("Native SDR preview presentation failed"));
        return;
    }
    if (currentFrame_ && currentFrame_->toneMappedHdr10) {
        // A queued PQ frame may outlive an HDR→SDR transition. Its optional
        // softwarePreview can be a swscale copy of PQ codes, not an SDR tone map.
        presentClear(rejectedHdrMode_ == outputMode_ && outputMode_ != DisplayOutput::Sdr
            ? QStringLiteral("HDR output unavailable; waiting for SDR preview")
            : QStringLiteral("Waiting for SDR preview"));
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
                profile::count(profile::transferAttempts, profileSlot);
                AVFrame* transferred = av_frame_alloc();
                if (transferred
                    && av_hwframe_transfer_data(transferred, currentFrame_->nativeFrame.get(), 0) >= 0) {
                    const int previewWidth = transferred->width;
                    const int previewHeight = transferred->height;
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
                        const int rows = image.isNull() ? 0 : sws_scale(sws, transferred->data, transferred->linesize,
                                  0, transferred->height, dst, dstStride);
                        sws_freeContext(sws);
                        if (rows != previewHeight) {
                            av_frame_free(&transferred);
                            presentClear(QStringLiteral("Incomplete full-resolution fallback preview"));
                            return;
                        }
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
        presentClear(QStringLiteral("No video frame"));
    }
}

void D3D11VideoWidget::presentClear(const QString& status)
{
    // Keep the historical dark tile in SDR; black is valid in both HDR encodings.
    const float sdrClear[4] = {0.055f, 0.067f, 0.086f, 1.0f};
    const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(),
        surfaceMode_ == DisplayOutput::Sdr ? sdrClear : black);
    const HRESULT result = present(1, true);
    renderStatus_ = FAILED(result) ? status + QStringLiteral(": %1").arg(hresultText(result)) : status;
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
    if (event->button() == Qt::LeftButton) {
        clickPosition_ = event->position();
        clickPending_ = true;
        dragging_ = viewTransform_.scale > 1.000001;
        if (dragging_) {
            lastMousePosition_ = event->position();
            setCursor(Qt::ClosedHandCursor);
        }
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
    if (pointerHoverCallback_) pointerHoverCallback_(event->position(), true);
    if ((event->position() - clickPosition_).manhattanLength() >= QApplication::startDragDistance()) {
        clickPending_ = false;
    }
    if (dragging_) {
        // Qt mouse positions and widget dimensions are both logical pixels;
        // their ratio is normalized for the physical-pixel render viewport.
        const QPointF current = event->position();
        const QPointF delta = current - lastMousePosition_;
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

void D3D11VideoWidget::leaveEvent(QEvent* event)
{
    if (pointerHoverCallback_) pointerHoverCallback_(QPointF(), false);
    QWidget::leaveEvent(event);
}

bool D3D11VideoWidget::sourcePixelAt(const QPointF& position, int* sourceX, int* sourceY) const
{
    if (!sourceX || !sourceY || !currentFrame_ || currentFrame_->width <= 0
        || currentFrame_->height <= 0 || surfaceSize_.isEmpty()
        || !comparisonImage_.isNull() || comparisonPairActive_) {
        return false;
    }
    const double scaleX = double(surfaceSize_.width()) / qMax(1, width());
    const double scaleY = double(surfaceSize_.height()) / qMax(1, height());
    const QPointF physical(position.x() * scaleX, position.y() * scaleY);
    QRectF source, destination;
    const bool alreadyCropped = currentFrame_->nativeSdrPreviewCropped;
    videoGeometry(currentFrame_->width, currentFrame_->height, !alreadyCropped, source, destination);
    if (destination.width() <= 0.0 || destination.height() <= 0.0
        || physical.x() < destination.left() || physical.x() >= destination.right()
        || physical.y() < destination.top() || physical.y() >= destination.bottom()) {
        return false;
    }
    const double nx = source.x() + (physical.x() - destination.x()) / destination.width() * source.width();
    const double ny = source.y() + (physical.y() - destination.y()) / destination.height() * source.height();
    // The texture contains only the zoomed ROI. Map its normalized coordinate
    // back into the original source before reporting the probed pixel.
    const auto crop = alreadyCropped ? viewTransform_.normalizedCrop()
                                     : std::array<float, 4>{0.0f, 0.0f, 1.0f, 1.0f};
    const double originalX = crop[0] + nx * crop[2];
    const double originalY = crop[1] + ny * crop[3];
    *sourceX = std::clamp(static_cast<int>(std::floor(originalX * currentFrame_->width)),
                          0, currentFrame_->width - 1);
    *sourceY = std::clamp(static_cast<int>(std::floor(originalY * currentFrame_->height)),
                          0, currentFrame_->height - 1);
    return true;
}

void D3D11VideoWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        const bool clicked = clickPending_ && rect().contains(event->position().toPoint());
        clickPending_ = false;
        dragging_ = false;
        unsetCursor();
        event->accept();
        if (clicked && clickCallback_) clickCallback_();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void D3D11VideoWidget::setCompareSelected(bool selected)
{
    if (compareSelected_ == selected) return;
    compareSelected_ = selected;
    update();
}

void D3D11VideoWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    swapChainFailed_ = false;
    // Qt resize events are logical and may precede the HWND size change.
    // Synchronize the real client size at draw time under the context lock.
    update();
}

QSize D3D11VideoWidget::physicalClientSize()
{
    RECT client{};
    if (!GetClientRect(reinterpret_cast<HWND>(winId()), &client)) return {};
    return QSize(client.right - client.left, client.bottom - client.top);
}

QSize D3D11VideoWidget::contentSizeHint() const
{
    if (!currentFrame_ || currentFrame_->width <= 0 || currentFrame_->height <= 0
        || surfaceSize_.isEmpty()) {
        return {};
    }
    QRectF source, destination;
    videoGeometry(currentFrame_->width, currentFrame_->height, true, source, destination);
    const int width = qMax(2, qRound(destination.width()) & ~1);
    const int height = qMax(2, qRound(destination.height()) & ~1);
    return QSize(width, height);
}

void D3D11VideoWidget::releaseSwapChain()
{
    // A flip-model HWND can own only one live chain. Flush deferred destruction
    // before replacing it, but never ClearState() on the shared decode context.
    auto* immediate = context_->immediateContext();
    immediate->OMSetRenderTargets(0, nullptr, nullptr);
    renderTargetView_.Reset();
    releaseVideoProcessor();
    swapChain_.Reset();
    surfaceSize_ = {};
    surfaceMode_ = DisplayOutput::Sdr;
    immediate->Flush();
}

void D3D11VideoWidget::releasePresentation()
{
    setFrame({});
    setComparisonImage({});
    clearComparisonPair();
    softwareTextureView_.Reset();
    softwareTexture_.Reset();
    pqTextureView_.Reset();
    pqTexture_.Reset();
    overlayTextureView_.Reset();
    overlayTexture_.Reset();
    comparisonReferenceView_.Reset();
    comparisonReferenceTexture_.Reset();
    comparisonCandidateView_.Reset();
    comparisonCandidateTexture_.Reset();
    if (context_ && swapChain_) {
        const std::lock_guard lock(context_->immediateContextMutex());
        releaseSwapChain();
    }
}

bool D3D11VideoWidget::ensureSwapChain(DisplayOutput mode)
{
    const QSize client = physicalClientSize();
    if (client.isEmpty()) return false;
    if (mode == rejectedHdrMode_) mode = DisplayOutput::Sdr;
    if (swapChain_ && surfaceMode_ != mode) releaseSwapChain();
    if (swapChain_) {
        if (surfaceSize_ != client) {
            context_->immediateContext()->OMSetRenderTargets(0, nullptr, nullptr);
            renderTargetView_.Reset();
            releaseVideoProcessor();
            const HRESULT result = swapChain_->ResizeBuffers(0, static_cast<UINT>(client.width()),
                static_cast<UINT>(client.height()), DXGI_FORMAT_UNKNOWN, 0);
            if (FAILED(result)) {
                setRenderError(QStringLiteral("Swap-chain resize failed: %1").arg(hresultText(result)));
                return false;
            }
            surfaceSize_ = client;
        }
        return createRenderTarget();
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
    description.Width = static_cast<UINT>(client.width());
    description.Height = static_cast<UINT>(client.height());
    DXGI_FORMAT swapChainFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    DXGI_COLOR_SPACE_TYPE outputColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    const bool wantHdrOutput = mode != DisplayOutput::Sdr;
    if (mode == DisplayOutput::Hdr10) {
        swapChainFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
        outputColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    } else if (mode == DisplayOutput::ScRgb) {
        swapChainFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        outputColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
    }
    description.Format = swapChainFormat;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    // Two flip-model buffers leave the per-tile path able to present only
    // every other attempt on the measured RTX 4060 Ti (4K60 single: ~30 fps,
    // 8K30 HDR: ~12.5 fps, half of Present calls return WAS_STILL_DRAWING and
    // drop the frame). The extra buffers keep presentation fed without
    // changing the decoded frame rate.
    description.BufferCount = 5;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    result = factory->CreateSwapChainForHwnd(
        context_->device(), reinterpret_cast<HWND>(winId()), &description,
        nullptr, nullptr, swapChain_.GetAddressOf());
    if (FAILED(result)) {
        if (wantHdrOutput) {
            rejectedHdrMode_ = mode;
            if (swapChain_) releaseSwapChain();
            return ensureSwapChain(DisplayOutput::Sdr);
        }
        swapChainFailed_ = true;
        setRenderError(QStringLiteral("CreateSwapChainForHwnd failed: %1").arg(hresultText(result)));
        return false;
    }
    factory->MakeWindowAssociation(reinterpret_cast<HWND>(winId()), DXGI_MWA_NO_ALT_ENTER);
    if (wantHdrOutput) {
        Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain3;
        UINT support = 0;
        const bool accepted = SUCCEEDED(swapChain_.As(&swapChain3))
            && SUCCEEDED(swapChain3->CheckColorSpaceSupport(outputColorSpace, &support))
            && (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0
            && SUCCEEDED(swapChain3->SetColorSpace1(outputColorSpace));
        if (!accepted) {
            rejectedHdrMode_ = mode;
            swapChain3.Reset();
            releaseSwapChain();
            return ensureSwapChain(DisplayOutput::Sdr);
        }
        // A successfully activated preference supersedes older HDR rejections.
        rejectedHdrMode_ = DisplayOutput::Sdr;
    }
    surfaceMode_ = mode;
    surfaceSize_ = client;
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

bool D3D11VideoWidget::ensureTexturePipeline()
{
    if (vertexShader_ && sampler_ && textureParams_) return true;

    Microsoft::WRL::ComPtr<ID3DBlob> vertexByteCode;
    HRESULT result = D3DCompile(
        kVideoShader, sizeof(kVideoShader) - 1, "VideoRender.hlsl", nullptr, nullptr,
        "VSMain", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, vertexByteCode.GetAddressOf(), nullptr);
    if (SUCCEEDED(result)) {
        result = context_->device()->CreateVertexShader(
            vertexByteCode->GetBufferPointer(), vertexByteCode->GetBufferSize(),
            nullptr, vertexShader_.ReleaseAndGetAddressOf());
    }
    if (FAILED(result)) {
        setRenderError(QStringLiteral("Could not create video vertex shader: %1").arg(hresultText(result)));
        return false;
    }

    D3D11_SAMPLER_DESC samplerDescription{};
    samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
    result = context_->device()->CreateSamplerState(&samplerDescription, sampler_.ReleaseAndGetAddressOf());
    if (FAILED(result)) return false;

    D3D11_BUFFER_DESC description{};
    description.ByteWidth = 32; // two 16-byte HLSL constant-buffer registers
    description.Usage = D3D11_USAGE_DYNAMIC;
    description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(context_->device()->CreateBuffer(
        &description, nullptr, textureParams_.ReleaseAndGetAddressOf()));
}

ID3D11PixelShader* D3D11VideoWidget::textureShader(TextureEncoding encoding)
{
    constexpr std::array entryPoints{"PSSdr", "PSSdrToHdr10", "PSSdrToScRgb", "PSPqToHdr10", "PSPqToScRgb"};
    if (encoding == TextureEncoding::Pq && surfaceMode_ == DisplayOutput::Sdr) return nullptr;
    const auto index = static_cast<size_t>(surfaceMode_) + (encoding == TextureEncoding::Pq ? 2 : 0);
    auto& shader = textureShaders_[index];
    if (!textureShaderTried_[index]) {
        textureShaderTried_[index] = true;
        Microsoft::WRL::ComPtr<ID3DBlob> byteCode;
        Microsoft::WRL::ComPtr<ID3DBlob> errors;
        HRESULT result = D3DCompile(
            kVideoShader, sizeof(kVideoShader) - 1, "VideoRender.hlsl", nullptr, nullptr,
            entryPoints[index], "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
            byteCode.GetAddressOf(), errors.GetAddressOf());
        if (SUCCEEDED(result)) {
            result = context_->device()->CreatePixelShader(
                byteCode->GetBufferPointer(), byteCode->GetBufferSize(), nullptr, shader.GetAddressOf());
        }
        if (FAILED(result)) {
            setRenderError(errors ? QString::fromLocal8Bit(static_cast<const char*>(errors->GetBufferPointer()),
                static_cast<int>(errors->GetBufferSize())) : hresultText(result));
        }
    }
    return shader.Get();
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

    if (!overlayTextureView_ || overlayTextureWidth_ != width || overlayTextureHeight_ != height) {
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

void D3D11VideoWidget::setOverlayEnabled(bool enabled)
{
    if (overlayEnabled_ == enabled) return;
    overlayEnabled_ = enabled;
    update();
}

void D3D11VideoWidget::setPlaybackActive(bool active)
{
    if (playbackActive_ == active) return;
    playbackActive_ = active;
    // The rate is meaningless while paused; repaint the strip with paused status.
    overlaySnapshotPending_ = true;
    update();
}

void D3D11VideoWidget::setMediaFrameRate(double fps, bool variable)
{
    mediaFrameRate_ = fps;
    mediaVariableFrameRate_ = variable;
    update();
}

void D3D11VideoWidget::drawOverlay()
{
    if (!overlayEnabled_ || !context_ || !context_->isInitialized() || !swapChain_ || !currentFrame_) {
        return;
    }
    const int sourceWidth = currentFrame_->width;
    const int sourceHeight = currentFrame_->height;
    const int boxWidth = surfaceSize_.width();
    const int boxHeight = surfaceSize_.height();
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
    const qreal dpr = devicePixelRatioF();
    profile::Timer hudTimer{profile::hudCpu, labelSlot_.unicode() - 'A'};
    profile::count(profile::hudDraw, labelSlot_.unicode() - 'A');
    // Presented frames per second for this tile, refreshed twice a second.
    ++overlayFpsFrames_;
    if (!overlayFpsTimer_.isValid()) overlayFpsTimer_.start();
    const qint64 fpsElapsed = overlayFpsTimer_.elapsed();
    if (fpsElapsed >= 500) {
        overlayFps_ = 1000.0 * static_cast<double>(overlayFpsFrames_) / fpsElapsed;
        overlayFpsFrames_ = 0;
        overlayFpsTimer_.restart();
    }
    if (fpsElapsed >= 500 || overlaySnapshotPending_) {
        // Snapshot the frame counter at the same cadence; sampling it per frame
        // would invalidate the cached HUD strip on every frame. A seek forces
        // one snapshot so a paused player still shows the landed frame.
        if (currentFrame_->displayOrdinal >= 0) {
            overlayFrameNumber_ = currentFrame_->displayOrdinal + 1;
        } else if (mediaFrameRate_ > 0.0 && !mediaVariableFrameRate_) {
            overlayFrameNumber_ = qRound64(currentFrame_->timelinePtsUs * mediaFrameRate_ / 1e6) + 1;
        } else {
            overlayFrameNumber_ = -1;
        }
        overlaySnapshotPending_ = false;
    }
    // Two short lines read better than one truncated line in a 4-up grid.
    auto text = hudText_;
    if (playbackActive_) {
        if (overlayFps_ > 0.0) {
            text.details += (text.details.isEmpty() ? QString() : QStringLiteral(" · "))
                + QStringLiteral("%1 fps").arg(overlayFps_, 0, 'f', 1);
        }
    } else {
        text.details += (text.details.isEmpty() ? QString() : QStringLiteral(" · "))
            + uiText("paused");
    }
    // Exact display-order number when the decoder has one; a plain time seek
    // still yields the exact frame for constant-frame-rate sources.

    QString secondLine = QStringLiteral("%1×%2 → %3×%4 · %5% · %6×")
        .arg(sourceWidth)
        .arg(sourceHeight)
        .arg(contentWidth)
        .arg(contentHeight)
        .arg(percent, 0, 'f', 0)
        .arg(zoom, 0, 'f', 2);
    if (zoom > 1.0001) {
        secondLine += uiText(" · visible %1×%2")
            .arg(qMax(1, qRound(sourceWidth / zoom)))
            .arg(qMax(1, qRound(sourceHeight / zoom)));
    }
    if (!text.details.isEmpty()) text.details += QStringLiteral(" · ");
    text.details += secondLine;
    const int stripWidth = boxWidth;
    const QSize stripSize(stripWidth, boxHeight);
    // Static text and geometry make the strip reusable across frames.
    if (overlayTextureView_ && text == overlayStripText_ && stripSize == overlayStripSize_
        && surfaceMode_ == overlayStripMode_ && qFuzzyCompare(dpr, overlayStripDpr_)) {
        auto* immediate = context_->immediateContext();
        if (surfaceMode_ != DisplayOutput::Hdr10) {
            immediate->OMSetBlendState(overlayBlend_.Get(), nullptr, 0xffffffffu);
        }
        drawTextureRegion(overlayTextureView_.Get(), QRectF(0, 0, 1, 1),
                          QRectF(0, 0, overlayTextureWidth_, overlayTextureHeight_), TextureEncoding::SdrHud);
        immediate->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
        return;
    }
    const auto strip = rasterizeVideoHud(text, stripSize, dpr);
    const bool uploaded = !strip.isNull()
        && ensureOverlayResources(strip.constBits(), strip.width(), strip.height());

    if (!uploaded || !overlayTextureView_ || !overlayBlend_) return;
    overlayStripText_ = text;
    overlayStripSize_ = stripSize;
    overlayStripMode_ = surfaceMode_;
    overlayStripDpr_ = dpr;

    auto* immediate = context_->immediateContext();
    // PQ is nonlinear: never alpha-blend into it. The HDR10 HUD shader masks
    // transparent pixels and writes already encoded, opaque glyph pixels.
    if (surfaceMode_ != DisplayOutput::Hdr10) {
        immediate->OMSetBlendState(overlayBlend_.Get(), nullptr, 0xffffffffu);
    }
    drawTextureRegion(overlayTextureView_.Get(), QRectF(0, 0, 1, 1),
        QRectF(0, 0, strip.width(), strip.height()), TextureEncoding::SdrHud);
    immediate->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
}
bool D3D11VideoWidget::renderPqFrame(const AVFrame* frame)
{
    if (!frame || frame->format != AV_PIX_FMT_X2RGB10LE || frame->width <= 0
        || frame->height <= 0 || !frame->data[0] || frame->linesize[0] < frame->width * 4) {
        return false;
    }
    ID3D11Device* device = context_->device();
    ID3D11DeviceContext* immediate = context_->immediateContext();
    if (!device || !immediate) {
        return false;
    }
    if (!pqTextureView_ || pqTextureWidth_ != frame->width || pqTextureHeight_ != frame->height) {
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
    QRectF source, destination;
    videoGeometry(frame->width, frame->height, true, source, destination);
    if (!drawTextureRegion(pqTextureView_.Get(), source, destination, TextureEncoding::Pq)) return false;
    drawOverlay();
    const HRESULT presentResult = present();
    if (FAILED(presentResult)) {
        setRenderError(QStringLiteral("HDR10 swap-chain present failed: %1")
                           .arg(hresultText(presentResult)));
        return false;
    }
    renderStatus_ = surfaceMode_ == DisplayOutput::ScRgb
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
    const bool highDepth = comparisonReference_.format() == QImage::Format_RGBA64;
    if (!comparisonReferenceView_ || !comparisonCandidateView_
        || comparisonTextureWidth_ != width || comparisonTextureHeight_ != height
        || comparisonTextureHighDepth_ != highDepth) {
        comparisonReferenceView_.Reset();
        comparisonReferenceTexture_.Reset();
        comparisonCandidateView_.Reset();
        comparisonCandidateTexture_.Reset();
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(width);
        description.Height = static_cast<UINT>(height);
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = highDepth ? DXGI_FORMAT_R16G16B16A16_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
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
        comparisonTextureHighDepth_ = highDepth;
        comparisonReferenceUploadKey_ = comparisonCandidateUploadKey_ = 0;
    }
    const auto uploadIfChanged = [this](ID3D11Texture2D* texture, const QImage& image, qint64& key) {
        if (key == image.cacheKey()) return;
        context_->immediateContext()->UpdateSubresource(
            texture, 0, nullptr, image.constBits(), static_cast<UINT>(image.bytesPerLine()), 0);
        key = image.cacheKey();
    };
    uploadIfChanged(comparisonReferenceTexture_.Get(), comparisonReference_, comparisonReferenceUploadKey_);
    uploadIfChanged(comparisonCandidateTexture_.Get(), comparisonCandidate_, comparisonCandidateUploadKey_);

    // The compositor applies the two independent view transforms itself. Its
    // result is fitted to the physical tile with the original source aspect.
    const double aspect = static_cast<double>(width) / height;
    const int targetWidth = surfaceSize_.width();
    const int targetHeight = surfaceSize_.height();
    const int viewportWidth = qBound(1, qRound(targetHeight * aspect), targetWidth);
    const int viewportHeight = qBound(1, qRound(targetWidth / aspect), targetHeight);
    const int viewportX = (targetWidth - viewportWidth) / 2;
    const int viewportY = (targetHeight - viewportHeight) / 2;
    D3D11Compositor::Params params;
    params.mode = D3D11Compositor::fromCompareMode(comparisonMode_);
    params.wipePosition = static_cast<float>(comparisonWipePosition_);
    params.overlayOpacity = static_cast<float>(comparisonOverlayOpacity_);
    params.blinkShowCandidate = comparisonBlinkCandidate_;
    params.referenceCrop = comparisonReferenceTransform_.normalizedCrop();
    params.candidateCrop = comparisonCandidateTransform_.normalizedCrop();
    const float black[4] = {0, 0, 0, 1};
    context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(), black);
    if (!compositor_.compose(
            context_->immediateContext(), comparisonReferenceView_.Get(),
            comparisonCandidateView_.Get(), renderTargetView_.Get(),
            params, viewportX, viewportY, viewportWidth, viewportHeight)) {
        setRenderError(QStringLiteral("GPU comparison draw failed"));
        return false;
    }
    const HRESULT presentResult = present();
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

void D3D11VideoWidget::videoGeometry(int sourceWidth, int sourceHeight, bool applyViewTransform,
                                     QRectF& source, QRectF& destination) const
{
    const double w = surfaceSize_.width();
    const double h = surfaceSize_.height();
    const double aspect = static_cast<double>(qMax(1, sourceWidth)) / qMax(1, sourceHeight);
    const auto view = applyViewTransform ? viewTransform_ : ViewTransform{};
    double cropW = 1.0 / view.scale;
    double cropH = cropW;
    destination = QRectF(0, 0, w, h);
    if (fillMode_) {
        if (aspect > w / h) cropW *= w / h / aspect;
        else cropH *= aspect / (w / h);
    } else if (aspect > w / h) {
        destination.setHeight(w / aspect);
        destination.moveTop((h - destination.height()) / 2);
    } else {
        destination.setWidth(h * aspect);
        destination.moveLeft((w - destination.width()) / 2);
    }
    source = QRectF(qBound(0.0, 0.5 + view.panX - cropW / 2, 1.0 - cropW),
                    qBound(0.0, 0.5 + view.panY - cropH / 2, 1.0 - cropH), cropW, cropH);
}

bool D3D11VideoWidget::drawTextureRegion(ID3D11ShaderResourceView* view, const QRectF& source,
                                         const QRectF& destination, TextureEncoding encoding)
{
    if (!view || !ensureTexturePipeline()) return false;
    auto* shader = textureShader(encoding);
    if (!shader) return false;
    auto* immediate = context_->immediateContext();
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(immediate->Map(textureParams_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    const float params[8] = {
        static_cast<float>(source.x()), static_cast<float>(source.y()),
        static_cast<float>(source.width()), static_cast<float>(source.height()),
        encoding == TextureEncoding::SdrHud ? 1.0f : 0.0f};
    std::memcpy(mapped.pData, params, sizeof(params));
    immediate->Unmap(textureParams_.Get(), 0);

    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = static_cast<float>(destination.x());
    viewport.TopLeftY = static_cast<float>(destination.y());
    viewport.Width = static_cast<float>(destination.width());
    viewport.Height = static_cast<float>(destination.height());
    viewport.MaxDepth = 1.0f;
    // The native HDR mapper can leave a smaller scissor on this context.
    immediate->RSSetState(nullptr);
    immediate->RSSetViewports(1, &viewport);
    immediate->IASetInputLayout(nullptr);
    immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    immediate->OMSetRenderTargets(1, renderTargetView_.GetAddressOf(), nullptr);
    immediate->VSSetShader(vertexShader_.Get(), nullptr, 0);
    immediate->PSSetShader(shader, nullptr, 0);
    immediate->PSSetShaderResources(0, 1, &view);
    ID3D11SamplerState* sampler = sampler_.Get();
    immediate->PSSetSamplers(0, 1, &sampler);
    ID3D11Buffer* buffer = textureParams_.Get();
    immediate->PSSetConstantBuffers(0, 1, &buffer);
    immediate->Draw(3, 0);
    ID3D11ShaderResourceView* nullView = nullptr;
    immediate->PSSetShaderResources(0, 1, &nullView);
    return true;
}

bool D3D11VideoWidget::renderCompositionView()
{
    if (!drawTextureRegion(compositionView_.Get(), compositionRect_,
            QRectF(QPointF(0, 0), QSizeF(surfaceSize_)), TextureEncoding::SdrVideo)
        || FAILED(present())) return false;
    renderStatus_ = QStringLiteral("Composition region presented");
    return true;
}

bool D3D11VideoWidget::renderNativeSdrPreview()
{
    QRectF source, destination;
    // A zoomed SDR/HDR native preview is rendered by libplacebo directly from
    // the visible source ROI, so its texture is already cropped. Applying the
    // view transform again would crop it a second time (2x zoom showed a ~4x
    // view on hardware decode while the software tile showed the correct ROI).
    // Only full-frame native previews still need the view transform here.
    const bool alreadyCropped = currentFrame_->nativeSdrPreviewCropped;
    videoGeometry(currentFrame_->width, currentFrame_->height, !alreadyCropped, source, destination);
    const float black[] = {0, 0, 0, 1};
    context_->immediateContext()->ClearRenderTargetView(renderTargetView_.Get(), black);
    if (!drawTextureRegion(currentFrame_->nativeSdrPreview.get(), source, destination,
                           TextureEncoding::SdrVideo)) return false;
    drawOverlay();
    static const bool trace = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") == 1;
    QElapsedTimer presentTimer;
    if (trace) presentTimer.start();
    // Experimental: let DWM choose the latest submitted SDR preview at vblank.
    static const bool unpaced = qEnvironmentVariableIntValue("VCS_NATIVE_PRESENT_IMMEDIATE") == 1;
    const HRESULT presentResult = present(unpaced ? 0 : 1);
    if (FAILED(presentResult)) return false;
    if (presentTimer.isValid() && presentResult == S_OK) {
        const auto waitUs = static_cast<long long>(presentTimer.nsecsElapsed() / 1000);
        qInfo("VCS_PRESENT native %lld %lld", static_cast<long long>(currentFrame_->timelinePtsUs), waitUs);
        DXGI_FRAME_STATISTICS stats{};
        UINT submitted = 0;
        if (swapChain_->GetLastPresentCount(&submitted) == S_OK
            && swapChain_->GetFrameStatistics(&stats) == S_OK) {
            qInfo("VCS_DXGI_STATS %u %u %u", submitted, stats.PresentCount, stats.PresentRefreshCount);
        }
    }
    renderStatus_ = QStringLiteral("Native libplacebo D3D11 preview presented");
    return true;
}

bool D3D11VideoWidget::readBackBuffer(QImage& image)
{
    image = {};
    if (captureImage_ || !isVisible()) return false;
    // Flip discard invalidates the presented buffer. Capture on demand before
    // Present, under paintEvent's lock; normal playback performs no readback.
    captureImage_ = &image;
    repaint();
    captureImage_ = nullptr;
    return !image.isNull();
}

HRESULT D3D11VideoWidget::present(UINT interval, bool clearOnly)
{
    if (compareSelected_ && renderTargetView_) {
        const float pqBorder[] = {0.46f, 0.34f, 0.35f, 1.f};
        const float scRgbBorder[] = {0.54f, 0.08f, 0.095f, 1.f};
        const auto& color = surfaceMode_ == DisplayOutput::Hdr10 ? pqBorder
            : surfaceMode_ == DisplayOutput::ScRgb ? scRgbBorder : SdrComparisonBorder;
        const std::array area{QRect(QPoint(), physicalClientSize())};
        drawComparisonBorders(context_->immediateContext(), renderTargetView_.Get(),
                              area, qMax(1, qRound(devicePixelRatioF())), color);
    }
    if (captureImage_) captureBackBuffer(*captureImage_);
    static const int traceMode = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT");
    const bool trace = traceMode == 1;
    QElapsedTimer timer;
    if (trace || tracePlaybackStages()) timer.start();
    // Never block the UI thread inside the shared context lock. With several
    // flip-model chains a blocking Present can stall decoding for a whole
    // vblank each. While paused, a busy swap chain needs a repaint because
    // there may be no next video frame to trigger one.
    const int slot = labelSlot_.unicode() - 'A';
    context_->queries().end(context_->immediateContext());
    profile::elapsed(profile::tileCpu, profileDrawStart_, slot);
    const auto presentStart = profile::start();
    HRESULT result = [&] {
        const GuiPlaybackStage stage("tile_present");
        return swapChain_->Present(interval, DXGI_PRESENT_DO_NOT_WAIT);
    }();
    profile::presentResult(result, false, presentStart, slot);
    if (profile::enabled && !clearOnly && result == S_OK && currentFrame_) {
        profile::dimensions(slot, surfaceSize_.width(), surfaceSize_.height(), false);
        profile::accepted(slot, currentFrame_->timelinePtsUs, currentFrame_->synthesizedTimestamp);
    }
    if (tracePlaybackStages()) {
        const auto presentUs = timer.nsecsElapsed() / 1000;
        if (presentUs >= 5000 || FAILED(result)) {
            qInfo("VCS_STAGE tile_present %c %lld 0x%08lx", labelSlot_.toLatin1(),
                  static_cast<long long>(presentUs), result);
        }
    }
    if (result == DXGI_ERROR_WAS_STILL_DRAWING) {
        // A 30 Hz source presents every other vblank; DO_NOT_WAIT often reports
        // the previous flip as still in flight on those attempts. Retrying a
        // few ms later recovers the frame. Do not retry for 50/60 Hz content:
        // that steals vblanks from the next frame (measured 4K60: 30 -> 24 fps).
        const bool lowCadence = mediaFrameRate_ > 0.0 && mediaFrameRate_ < 45.0;
        if (!presentRetryPending_ && (lowCadence || !playbackActive_)) {
            presentRetryPending_ = true;
            QTimer::singleShot(lowCadence ? 2 : 16, this, [this] {
                presentRetryPending_ = false;
                const bool retryLowCadence = mediaFrameRate_ > 0.0 && mediaFrameRate_ < 45.0;
                if ((retryLowCadence || !playbackActive_) && isVisible()) update();
            });
        }
        result = S_FALSE;
    }
    if (traceMode != 0 && result == S_OK && currentFrame_ && !labelSlot_.isNull()) {
        const char* route = currentFrame_->nativeSdrPreview ? "native"
            : currentFrame_->toneMapped ? "fallback" : "other";
        qInfo("VCS_GRID_TILE %c %s %lld", labelSlot_.toLatin1(), route,
              static_cast<long long>(currentFrame_->timelinePtsUs));
    }
    if (trace) {
        qInfo("VCS_TILE_PRESENT %c %lld", labelSlot_.toLatin1(),
              static_cast<long long>(timer.nsecsElapsed() / 1000));
    }
    return result;
}

bool D3D11VideoWidget::captureBackBuffer(QImage& image)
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
    QImage::Format imageFormat;
    switch (description.Format) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: imageFormat = QImage::Format_ARGB32; break;
    case DXGI_FORMAT_R10G10B10A2_UNORM: imageFormat = QImage::Format_BGR30; break;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: imageFormat = QImage::Format_RGBA16FPx4; break;
    default: return false;
    }
    QImage result(static_cast<int>(description.Width), static_cast<int>(description.Height), imageFormat);
    if (result.isNull()) return false;
    description.MiscFlags = 0;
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
    for (UINT y = 0; y < description.Height; ++y) {
        std::memcpy(result.scanLine(static_cast<int>(y)),
                    static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch,
                    static_cast<size_t>(result.bytesPerLine()));
    }
    context_->immediateContext()->Unmap(staging.Get(), 0);
    image = result;
    return true;
}

bool D3D11VideoWidget::renderSoftwareImage(const QImage& sourceImage, bool applyViewTransform)
{
    if (sourceImage.isNull()) return false;
    const QImage image = sourceImage.format() == QImage::Format_ARGB32
        ? sourceImage : sourceImage.convertToFormat(QImage::Format_ARGB32);
    if (image.isNull()) return false;

    if (!softwareTextureView_ || softwareTextureWidth_ != image.width()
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
    QRectF source, destination;
    videoGeometry(image.width(), image.height(), applyViewTransform, source, destination);
    if (!drawTextureRegion(softwareTextureView_.Get(), source, destination, TextureEncoding::SdrVideo)) return false;
    drawOverlay();

    const HRESULT presentResult = present();
    if (FAILED(presentResult)) {
        setRenderError(QStringLiteral("Swap-chain present failed: %1").arg(hresultText(presentResult)));
        return false;
    }
    if (currentFrame_ && currentFrame_->toneMapped && qEnvironmentVariableIntValue("VCS_TRACE_PRESENT") == 1) {
        qInfo("VCS_PRESENT upload %lld", static_cast<long long>(currentFrame_->timelinePtsUs));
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
        && processorOutputWidth_ == surfaceSize_.width()
        && processorOutputHeight_ == surfaceSize_.height()) {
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
    contentDescription.OutputWidth = static_cast<UINT>(surfaceSize_.width());
    contentDescription.OutputHeight = static_cast<UINT>(surfaceSize_.height());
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
    processorOutputWidth_ = surfaceSize_.width();
    processorOutputHeight_ = surfaceSize_.height();
    processorFormat_ = sourceDescription.Format;
    Q_UNUSED(sourceTexture);
    return true;
}

bool D3D11VideoWidget::renderHardwareFrame(const AVFrame* frame)
{
    if (!frame || frame->format != AV_PIX_FMT_D3D11 || !frame->data[0] || frame->width <= 0 || frame->height <= 0) {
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

    QRectF source, destination;
    videoGeometry(frame->width, frame->height, true, source, destination);
    const auto toRect = [](const QRectF& r, int w, int h) {
        const int left = qBound(0, qRound(r.left()), w - 1);
        const int top = qBound(0, qRound(r.top()), h - 1);
        return RECT{left, top, qBound(left + 1, qRound(r.right()), w),
                    qBound(top + 1, qRound(r.bottom()), h)};
    };
    const RECT sourceRect = toRect(QRectF(source.x() * frame->width, source.y() * frame->height,
        source.width() * frame->width, source.height() * frame->height), frame->width, frame->height);
    const RECT destinationRect = toRect(destination, surfaceSize_.width(), surfaceSize_.height());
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

    profile::count(profile::processor, labelSlot_.unicode() - 'A');
    result = videoContext_->VideoProcessorBlt(
        videoProcessor_.Get(), outputView.Get(), 0, 1, &stream);
    if (FAILED(result)) {
        setRenderError(QStringLiteral("VideoProcessorBlt failed: %1").arg(hresultText(result)));
        return false;
    }

    drawOverlay();

    result = present();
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
