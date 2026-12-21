#pragma once

#include "media/decoded_frame.h"
#include "render/view_transform.h"
#include "render/video_hud.h"

#include <QWidget>
#include <QElapsedTimer>
#include <QImage>
#include <QRectF>
#include "render/d3d11_compositor.h"
#include <QPointF>
#include <QSize>
#include <array>
#include <functional>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>

class QPaintEvent;
class QResizeEvent;
class QPaintEngine;
class QMouseEvent;
class QWheelEvent;

namespace vcs {

class D3D11Context;

class D3D11VideoWidget : public QWidget {
public:
    explicit D3D11VideoWidget(D3D11Context* context, QWidget* parent = nullptr);
    ~D3D11VideoWidget() override;

    void setFrame(const DecodedFramePtr& frame);
    void setComparisonImage(const QImage& image);
    // GPU wipe: both images are uploaded to textures and combined in one
    // D3D11 pass instead of CompareEngine::compose().
    void setComparisonPair(const QImage& reference, const QImage& candidate,
                           int mode, double wipePosition, double overlayOpacity,
                           bool blinkShowCandidate,
                           ViewTransform referenceView = {}, ViewTransform candidateView = {});
    void clearComparisonPair();
    // Presents a sub-rectangle of an externally composed texture (hybrid path:
    // one compositor produces a shared texture, each tile shows its region).
    void setCompositionView(ID3D11ShaderResourceView* view, const QRectF& normalizedSource);
    bool readBackBuffer(QImage& image);
    void releasePresentation();
    void setViewTransform(const ViewTransform& transform, bool notify = false);
    ViewTransform viewTransform() const;
    qint64 frameCount() const { return frameCount_; }
    // Paint/present synchronously (used before waking a decoder that would
    // otherwise queue the next GPU render ahead of this tile's Present).
    void presentImmediately() { if (isVisible()) repaint(); }
    void setFillMode(bool fill);
    void setHudText(QChar slot, const VideoHudText& text);
    void setOverlayEnabled(bool enabled);
    void setCompareSelected(bool selected);
    void setClickCallback(std::function<void()> callback) { clickCallback_ = std::move(callback); }
    void setPointerHoverCallback(std::function<void(const QPointF&, bool)> callback) {
        pointerHoverCallback_ = std::move(callback);
        setMouseTracking(static_cast<bool>(pointerHoverCallback_));
    }
    bool sourcePixelAt(const QPointF& position, int* sourceX, int* sourceY) const;
    void setPlaybackActive(bool active);
    // Used only to estimate a frame number after a plain time seek; exact
    // display-order numbers always win when the decoder knows them.
    void setMediaFrameRate(double fps, bool variable);
    bool fillMode() const;
    // Exact on-screen content box for the current geometry, in physical pixels.
    // Decoders render the SDR preview at this size so a 4K tone map costs no
    // more than the pixels actually displayed.
    QSize contentSizeHint() const;
    // Requests HDR presentation. Hdr10 uses R10G10B10A2 + G2084/P2020; ScRgb
    // uses R16G16B16A16_FLOAT + G10/P709 with a PQ->linear shader. Falls back
    // to SDR if the output does not support the colour space.
    enum class DisplayOutput { Sdr = 0, Hdr10 = 1, ScRgb = 2 };
    void setOutputMode(DisplayOutput mode);
    DisplayOutput outputMode() const; // requested mode; see hdr10Active()/scrgbActive() for the surface
    bool hdr10Active() const;
    bool scrgbActive() const;
    bool hdrOutputRejected() const { return rejectedHdrMode_ != DisplayOutput::Sdr; }
    void clearHdrOutputRejection() { rejectedHdrMode_ = DisplayOutput::Sdr; }
    void setViewTransformCallback(std::function<void(const ViewTransform&)> callback);
    QString renderStatus() const;

protected:
    bool event(QEvent* event) override;
    QPaintEngine* paintEngine() const override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    ViewTransform comparisonReferenceTransform_;
    ViewTransform comparisonCandidateTransform_;
    enum class TextureEncoding { SdrVideo, SdrHud, Pq };
    QSize physicalClientSize();
    bool ensureSwapChain(DisplayOutput mode);
    void releaseSwapChain();
    bool createRenderTarget();
    ID3D11PixelShader* textureShader(TextureEncoding encoding);
    bool ensureTexturePipeline();
    bool drawTextureRegion(ID3D11ShaderResourceView* view, const QRectF& source,
                           const QRectF& destination, TextureEncoding encoding);
    void videoGeometry(int sourceWidth, int sourceHeight, bool applyViewTransform,
                       QRectF& source, QRectF& destination) const;
    void presentClear(const QString& status);
    HRESULT present(UINT interval = 1, bool clearOnly = false);
    bool captureBackBuffer(QImage& image);
    bool renderComparisonPair();
    bool renderCompositionView();
    bool renderNativeSdrPreview();
    bool renderSoftwareImage(const QImage& image, bool applyViewTransform = true);
    bool renderPqFrame(const AVFrame* frame);
    bool renderHardwareFrame(const AVFrame* frame);
    bool ensureVideoProcessor(ID3D11Texture2D* sourceTexture, const D3D11_TEXTURE2D_DESC& sourceDesc);
    void releaseVideoProcessor();
    void setRenderError(const QString& message);
    bool ensureOverlayResources(const unsigned char* bits, int width, int height);
    void drawOverlay();

    D3D11Context* context_ = nullptr;
    DecodedFramePtr currentFrame_;
    QString renderStatus_;
    VideoHudText hudText_;
    qint64 profileDrawStart_ = 0;
    QChar labelSlot_;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> softwareTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> softwareTextureView_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    std::array<Microsoft::WRL::ComPtr<ID3D11PixelShader>, 5> textureShaders_;
    std::array<bool, 5> textureShaderTried_{};
    Microsoft::WRL::ComPtr<ID3D11Buffer> textureParams_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> overlayTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> overlayTextureView_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> overlayBlend_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> pqTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> pqTextureView_;
    int pqTextureWidth_ = 0;
    int pqTextureHeight_ = 0;
    DisplayOutput rejectedHdrMode_ = DisplayOutput::Sdr;
    DisplayOutput outputMode_ = DisplayOutput::Sdr;
    DisplayOutput surfaceMode_ = DisplayOutput::Sdr;
    QSize surfaceSize_;
    QImage* captureImage_ = nullptr; // non-owning, only during synchronous repaint()
    int overlayTextureWidth_ = 0;
    int overlayTextureHeight_ = 0;
    // Rebuilding the text strip per frame dominated CPU time on several
    // tiles. Cache it until the text, size or output encoding changes.
    VideoHudText overlayStripText_;
    QSize overlayStripSize_;
    DisplayOutput overlayStripMode_ = DisplayOutput::Sdr;
    double overlayStripDpr_ = 0.0;
    QElapsedTimer overlayFpsTimer_;
    qint64 overlayFpsFrames_ = 0;
    double overlayFps_ = 0.0;
    qint64 overlayFrameNumber_ = -1;
    qint64 overlayLastPtsUs_ = -1;
    bool overlaySnapshotPending_ = true;
    bool overlayEnabled_ = true;
    bool playbackActive_ = false;
    bool presentRetryPending_ = false;
    QElapsedTimer contextRetryTimer_;
    double mediaFrameRate_ = 0.0;
    bool mediaVariableFrameRate_ = false;

    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice_;
    Microsoft::WRL::ComPtr<ID3D11VideoContext> videoContext_;
    Microsoft::WRL::ComPtr<ID3D11VideoContext1> videoContext1_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> processorEnumerator_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> videoProcessor_;
    int processorWidth_ = 0;
    int processorHeight_ = 0;
    int processorOutputWidth_ = 0;
    int processorOutputHeight_ = 0;
    DXGI_FORMAT processorFormat_ = DXGI_FORMAT_UNKNOWN;

    int softwareTextureWidth_ = 0;
    int softwareTextureHeight_ = 0;
    bool swapChainFailed_ = false;
    QImage comparisonImage_;
    QImage comparisonReference_;
    QImage comparisonCandidate_;
    double comparisonWipePosition_ = 0.5;
    int comparisonMode_ = 2;
    double comparisonOverlayOpacity_ = 0.5;
    bool comparisonBlinkCandidate_ = false;
    bool comparisonPairActive_ = false;
    qint64 frameCount_ = 0;
    D3D11Compositor compositor_;
    bool compositorTried_ = false;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> comparisonReferenceTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> comparisonReferenceView_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> comparisonCandidateTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> comparisonCandidateView_;
    int comparisonTextureWidth_ = 0;
    int comparisonTextureHeight_ = 0;
    bool comparisonTextureHighDepth_ = false;
    qint64 comparisonReferenceUploadKey_ = 0;
    qint64 comparisonCandidateUploadKey_ = 0;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> compositionView_;
    QRectF compositionRect_;
    bool compositionActive_ = false;
    ViewTransform viewTransform_;
    bool fillMode_ = false;
    std::function<void(const ViewTransform&)> viewTransformCallback_;
    bool dragging_ = false;
    QPointF lastMousePosition_;
    QPointF clickPosition_;
    std::function<void()> clickCallback_;
    std::function<void(const QPointF&, bool)> pointerHoverCallback_;
    bool compareSelected_ = false;
    bool clickPending_ = false;
};

} // namespace vcs
