#pragma once
#include "render/playback_profile.h"
#include "render/grid_handoff.h"

#include "hdr/pipeline/hdr_processing_policy.h"

#include <QString>
#include <wrl/client.h>
#include <memory>
#include <mutex>
#include <vector>
#include <d3d11.h>

struct AVBufferRef;
struct AVFrame;
struct VcsPlaceboD3D11;
struct VcsPlaceboInput;
struct VcsPlaceboOutput;

namespace vcs {

class D3D11Context {
public:
    ~D3D11Context();

    bool initialize();
    bool isInitialized() const;
    bool isHardwareDecodeAvailable() const;
    QString errorString() const;
    ID3D11Device* device() const;
    ID3D11DeviceContext* immediateContext() const;
    AVBufferRef* ffmpegHardwareDeviceContext() const;
    unsigned int adapterVendorId() const;
    unsigned int adapterDeviceId() const;
    D3D_FEATURE_LEVEL featureLevel() const;
    // Human-readable HDR capability of the primary DXGI output. Sets
    // *hdrAvailable when the output currently reports an HDR colour space or
    // advertises HDR10/scRGB support. This is a capability probe, not an HDR
    // rendering path.
    QString displayHdrInfo(bool* hdrAvailable, HMONITOR monitor = nullptr) const;
    std::recursive_mutex& immediateContextMutex();
    bool nativeHdrPreviewEnabled() const;
    bool vividViewportEnabled() const { return vividViewport_; }
    GridHandoff& gridHandoff() { return gridHandoff_; }
    profile::Queries& queries() { return queries_; }
    // The returned view leases its target until the last consumer releases it.
    std::shared_ptr<ID3D11ShaderResourceView> renderNativeHdrPreview(
        const AVFrame* frame, unsigned width, unsigned height, bool& vividStatisticsUsed,
        VcsPlaceboInput*& input, Microsoft::WRL::ComPtr<ID3D11Texture2D>& sampleableCopy,
        int toneMapMode, bool referenceSdr, VcsHdrDecision& decision,
        float cropX = 0.0f, float cropY = 0.0f, float cropW = 0.0f, float cropH = 0.0f);
    void releaseNativeHdrInput(VcsPlaceboInput*& input);

private:
    void releaseHardwareDeviceContext();
    static void ffmpegLockImmediateContext(void* context);
    static void ffmpegUnlockImmediateContext(void* context);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediateContext_;
    D3D_FEATURE_LEVEL featureLevel_ = D3D_FEATURE_LEVEL_11_0;
    AVBufferRef* ffmpegHardwareDeviceContext_ = nullptr;
    unsigned int adapterVendorId_ = 0;
    unsigned int adapterDeviceId_ = 0;
    bool vividViewport_ = false;
    QString errorString_;
    std::recursive_mutex immediateContextMutex_;
    profile::Queries queries_;
    GridHandoff gridHandoff_;
    struct PreviewTarget {
        unsigned width = 0;
        unsigned height = 0;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        VcsPlaceboOutput* nativeOutput = nullptr;
    };
    std::mutex previewTargetsMutex_;
    std::vector<std::shared_ptr<PreviewTarget>> previewTargets_;
    VcsPlaceboD3D11* nativeHdrPreview_ = nullptr;
};

} // namespace vcs
