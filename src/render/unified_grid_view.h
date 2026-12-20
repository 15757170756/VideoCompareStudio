#pragma once

#include "media/decoded_frame.h"
#include "render/d3d11_compositor.h"
#include "render/video_hud.h"
#include "render/hardware_frame_converter.h"
#include "render/view_transform.h"

struct AVFrame;

#include <QImage>
#include <QByteArray>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QTimer>
#include <QWidget>

#include <array>
#include <functional>
#include <memory>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi1_3.h>

namespace vcs {

class D3D11Context;

// One swap chain and one composition pass for all tiles of the grid.
class UnifiedGridView : public QWidget {
public:
    explicit UnifiedGridView(D3D11Context* context, QWidget* parent = nullptr);
    ~UnifiedGridView() override;

    static void layoutForCount(int count, int& columns, int& rows);

    void setTileCount(int count);
    void setSoloTile(int slot);
    QRect tileRect(int slot) const;
    void setTileImage(int slot, const QImage& image, bool requestPaint = true);
    void setTileHardwareFrame(int slot, std::shared_ptr<const AVFrame> frame, bool requestPaint = true);
    void setTileGpuPreview(int slot, DecodedFramePtr frame, bool requestPaint = true);
    void presentVideoFrames();
    QSize previewContentSize(int slot, const QSize& sourceSize) const;
    void clearTile(int slot);
    void setProfilePts(int slot, qint64 pts, bool synthetic) {
        if (slot >= 0 && slot < 8) profilePts_[slot] = {pts, synthetic};
    }
    void setTileHud(int slot, VideoHudText text, QSize source, bool playing, qint64 pts);
    void setOverlayEnabled(bool enabled);
    void setCompareSelection(int first, int second);
    void setABPreview(int reference, int candidate);
    void setClickHandler(std::function<void(int)> handler) { clickHandler_ = std::move(handler); }
    void setPointerHoverCallback(std::function<void(int, const QPointF&)> callback) {
        pointerHoverCallback_ = std::move(callback);
        setMouseTracking(static_cast<bool>(pointerHoverCallback_));
    }
    // Converts a widget-local point to the decoded source pixel under it.
    // Returns false over letterbox bars, empty tiles or a missing source.
    bool sourcePixelAt(const QPointF& position, int* slot, int* sourceX, int* sourceY) const;
    void setFillMode(bool fill);
    void setFullResolutionRoi(bool enabled);
    void setLinkedViews(bool linked);
    void setViewTransform(int slot, const ViewTransform& transform);
    void releasePresentation();
    void setDropHandler(std::function<void(int, const QStringList&)> handler);
    void setComparisonPair(int slot, const QImage& reference, const QImage& candidate,
                           int mode, double wipePosition, double overlayOpacity,
                           bool blinkShowCandidate,
                           ViewTransform referenceView = {}, ViewTransform candidateView = {});
    void clearComparison();

    // Reads the last presented frame back into `image` (test/verification only).
    bool readBackBuffer(QImage& image);
    QString status() const { return status_; }
    qint64 frameCount() const { return frameCount_; }

    ViewTransform viewTransform(int slot) const;
    void resetView(int slot);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    ViewTransform comparisonReferenceTransform_;
    ViewTransform comparisonCandidateTransform_;
    int tileAt(const QPoint& position) const;
    // The rectangle occupied by all cells. In fit mode this is the largest
    // rectangle whose cells match the source aspect, centered in the widget;
    // leftover space stays outside the grid instead of between pictures.
    QRect gridContentRect(const QSize& target, int columns, int rows,
                          const QSize& fallbackSource = QSize()) const;
    void clampPan(ViewTransform& view) const;

private:
    bool ensureSwapChain(const QSize& physical);
    bool canSubmitFrame();
    QSize swapChainClientSize_;
    bool createRenderTarget();
    bool ensureTexture(int slot, const QImage& image);
    void releaseSwapChain();
    void schedulePresentRetry();
    void presentGrid();
    void prepareHudLabels(const QSize& physical, int columns, int rows);
    void requestHudImage(int slot, QSize size, qreal dpr);
    void drawHudLabels(int columns, int rows);
    bool setP010Planes(int slot, const AVFrame& frame, D3D11Compositor::TileInput& tile);

    D3D11Context* context_ = nullptr;
    D3D11Compositor compositor_;
    bool compositorTried_ = false;
    QTimer presentRetryTimer_;
    QElapsedTimer contextRetryTimer_;
    QElapsedTimer presentTraceClock_;
    QByteArray bufferedPresentTrace_;
    unsigned dxgiBusyPresents_ = 0;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    struct CloseEvent { void operator()(HANDLE h) const { CloseHandle(h); } };
    std::unique_ptr<void, CloseEvent> frameReady_;
    UINT chainFlags_ = 0;
    bool frameReserved_ = false;
    QElapsedTimer frameWait_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView_;
    std::array<QImage, 8> images_;
    // A COM texture reference does not pin its decoder-pool slice.
    std::array<std::shared_ptr<const AVFrame>, 8> hardwareFrames_;
    std::array<HardwareFrameConverter, 8> hardwareConverters_;
    struct P010Planes {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> y;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> uv;
    };
    struct P010Source {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        std::vector<P010Planes> slices;
        QSize size;
    };
    std::array<P010Source, 8> p010Sources_;
    std::array<ID3D11ShaderResourceView*, 8> convertedHardwareViews_{};
    std::array<QSize, 8> convertedHardwareSizes_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 8> textures_;
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 8> views_;
    std::array<DecodedFramePtr, 8> gpuPreviews_;
    std::array<qint64, 8> uploadedImageKeys_{};
    std::array<int, 8> textureWidths_{};
    std::array<int, 8> textureHeights_{};
    std::array<QImage, 8> labelImages_;
    std::array<QSize, 8> rasterizedLabelSizes_;
    struct HudImage {
        VideoHudText text;
        QImage image;
        QSize size;
    };
    std::array<QFutureWatcher<HudImage>*, 8> hudJobs_{};
    std::array<VideoHudText, 8> rasterizedLabels_;
    std::array<QSize, 8> hudImageSizes_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 8> labelTextures_;
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 8> labelViews_;
    std::array<VideoHudText, 8> labels_;
    std::array<QSize, 8> labelTextureSizes_;
    std::array<qint64, 8> uploadedLabelKeys_{};
    struct TileHud {
        VideoHudText text;
        QSize source;
        bool playing = false;
        qint64 pts = -1;
        qint64 presentedPts = -1;
        int samples = 0;
        double fps = 0;
        QElapsedTimer rate;
    };
    struct ProfilePts { qint64 pts = -1; bool synthetic = false; };
    std::array<ProfilePts, 8> profilePts_{};
    std::array<TileHud, 8> tileHud_;
    bool overlayEnabled_ = true;
    bool fillMode_ = false;
    bool fullResolutionRoi_ = false;
    int tileCount_ = 2;
    int soloTile_ = -1;
    qint64 frameCount_ = 0;
    std::array<ViewTransform, 8> viewTransforms_;
    bool linkedViews_ = true;
    std::function<void(int, const QStringList&)> dropHandler_;
    int comparisonSlot_ = -1;
    int comparisonMode_ = 2;
    double comparisonWipe_ = 0.5;
    double comparisonOpacity_ = 0.5;
    bool comparisonBlink_ = false;
    QImage comparisonReference_;
    QImage comparisonCandidate_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> comparisonReferenceTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> comparisonReferenceView_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> comparisonCandidateTexture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> comparisonCandidateView_;
    int comparisonTextureWidth_ = 0;
    int comparisonTextureHeight_ = 0;
    bool comparisonTextureHighDepth_ = false;
    qint64 comparisonReferenceUploadKey_ = 0;
    qint64 comparisonCandidateUploadKey_ = 0;
    int dragSlot_ = -1;
    int clickSlot_ = -1;
    QPointF clickPosition_;
    std::function<void(int)> clickHandler_;
    std::function<void(int, const QPointF&)> pointerHoverCallback_;
    std::array<int, 2> compareSelection_{-1, -1};
    int abPreviewReference_ = -1;
    int abPreviewCandidate_ = -1;
    QPointF lastDragPosition_;
    QString status_;
};

} // namespace vcs
