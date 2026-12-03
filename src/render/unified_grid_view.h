#pragma once

#include "render/d3d11_compositor.h"
#include "render/hardware_frame_converter.h"
#include "render/view_transform.h"

struct AVFrame;

#include <QImage>
#include <QWidget>

#include <array>
#include <functional>
#include <memory>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi1_2.h>

namespace vcs {

class D3D11Context;

// Experimental unified surface: one swap chain and one composition pass for all
// tiles of the grid. Plain QWidget (no Q_OBJECT) so tests can use it without
// moc. Input handling is intentionally not implemented yet.
class UnifiedGridView : public QWidget {
public:
    explicit UnifiedGridView(D3D11Context* context, QWidget* parent = nullptr);
    ~UnifiedGridView() override;

    static void layoutForCount(int count, int& columns, int& rows);

    void setTileCount(int count);
    void setSoloTile(int slot);
    void setTileImage(int slot, const QImage& image);
    void setTileHardwareFrame(int slot, std::shared_ptr<const AVFrame> frame);
    void setTileGpuPreview(int slot, ID3D11ShaderResourceView* view, int width, int height);
    void clearTile(int slot);
    void setTileLabel(int slot, const QString& text);
    void setLinkedViews(bool linked);
    void setDropHandler(std::function<void(const QStringList&)> handler);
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
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    ViewTransform comparisonReferenceTransform_;
    ViewTransform comparisonCandidateTransform_;
    int tileAt(const QPoint& position) const;
    void clampPan(ViewTransform& view) const;

private:
    bool ensureSwapChain();
    QSize swapChainClientSize_;
    bool createRenderTarget();
    bool ensureTexture(int slot, const QImage& image);
    void releaseSwapChain();

    D3D11Context* context_ = nullptr;
    D3D11Compositor compositor_;
    bool compositorTried_ = false;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView_;
    std::array<QImage, 8> images_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 8> hardwareTextures_;
    // A COM texture reference does not pin its decoder-pool slice.
    std::array<std::shared_ptr<const AVFrame>, 8> hardwareFrames_;
    std::array<unsigned int, 8> hardwareSlices_{};
    std::array<int, 8> hardwareWidths_{};
    std::array<int, 8> hardwareHeights_{};
    std::array<HardwareFrameConverter, 8> hardwareConverters_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 8> textures_;
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 8> views_;
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 8> gpuPreviews_;
    std::array<QSize, 8> gpuPreviewSizes_;
    std::array<qint64, 8> uploadedImageKeys_{};
    std::array<int, 8> textureWidths_{};
    std::array<int, 8> textureHeights_{};
    std::array<QImage, 8> labelImages_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 8> labelTextures_;
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 8> labelViews_;
    std::array<QString, 8> labels_;
    std::array<int, 8> labelWidths_{};
    std::array<int, 8> labelHeights_{};
    int tileCount_ = 2;
    int soloTile_ = -1;
    qint64 frameCount_ = 0;
    std::array<ViewTransform, 8> viewTransforms_;
    bool linkedViews_ = true;
    std::function<void(const QStringList&)> dropHandler_;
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
    bool dragging_ = false;
    QPoint lastDragPosition_;
    QString status_;
};

} // namespace vcs
