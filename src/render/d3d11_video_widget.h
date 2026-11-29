#pragma once

#include "media/decoded_frame.h"
#include "render/view_transform.h"

#include <QWidget>
#include <QImage>
#include <QRectF>
#include "render/d3d11_compositor.h"
#include <QPoint>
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
                           bool blinkShowCandidate);
    void clearComparisonPair();
    // Presents a sub-rectangle of an externally composed texture (hybrid path:
    // one compositor produces a shared texture, each tile shows its region).
    void setCompositionView(ID3D11ShaderResourceView* view, const QRectF& normalizedSource);
    bool readBackBuffer(QImage& image);
    void setViewTransform(const ViewTransform& transform, bool notify = false);
    ViewTransform viewTransform() const;
    qint64 frameCount() const { return frameCount_; }
    void setFillMode(bool fill);
    void setLabelPrefix(const QString& prefix);
    bool fillMode() const;
    // Requests HDR presentation. Hdr10 uses R10G10B10A2 + G2084/P2020; ScRgb
    // uses R16G16B16A16_FLOAT + G10/P709 with a PQ->linear shader. Falls back
    // to SDR if the output does not support the colour space.
    enum class DisplayOutput { Sdr = 0, Hdr10 = 1, ScRgb = 2 };
    void setOutputMode(DisplayOutput mode);
    DisplayOutput outputMode() const;
    bool hdr10Active() const;
    bool scrgbActive() const;
    void setViewTransformCallback(std::function<void(const ViewTransform&)> callback);
    QString renderStatus() const;

protected:
    QPaintEngine* paintEngine() const override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    bool ensureSwapChain();
    bool createRenderTarget();
    bool createSoftwarePipeline();
    bool ensurePqScRgbShader();
    bool renderComparisonPair();
    bool ensureComposedPipeline();
    bool renderCompositionView();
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
    QString labelPrefix_;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> softwareTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> softwareTextureView_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pqScRgbShader_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> overlayTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> overlayTextureView_;    Microsoft::WRL::ComPtr<ID3D11BlendState> overlayBlend_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> pqTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> pqTextureView_;
    int pqTextureWidth_ = 0;
    int pqTextureHeight_ = 0;
    bool hdr10Requested_ = false;
    bool hdr10Active_ = false;
    DisplayOutput outputMode_ = DisplayOutput::Sdr;
    bool scrgbActive_ = false;
    bool pqScRgbShaderTried_ = false;
    int overlayTextureWidth_ = 0;
    int overlayTextureHeight_ = 0;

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
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> compositionView_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> composedShader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> composedParams_;
    QRectF compositionRect_;
    bool compositionActive_ = false;
    bool composedPipelineTried_ = false;
    ViewTransform viewTransform_;
    bool fillMode_ = false;
    std::function<void(const ViewTransform&)> viewTransformCallback_;
    bool dragging_ = false;
    QPoint lastMousePosition_;
};

} // namespace vcs
