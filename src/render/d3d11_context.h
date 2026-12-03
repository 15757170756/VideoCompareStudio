#pragma once

#include <QString>
#include <wrl/client.h>
#include <mutex>
#include <d3d11.h>

struct AVBufferRef;
struct AVFrame;
struct VcsPlaceboD3D11;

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
    // Writes SDR RGB into a caller-owned target. False means use the existing HDR path.
    bool renderNativeHdrPreview(const AVFrame* frame, ID3D11Texture2D* target,
                                bool& vividStatisticsUsed);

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
    QString errorString_;
    std::recursive_mutex immediateContextMutex_;
    VcsPlaceboD3D11* nativeHdrPreview_ = nullptr;
};

} // namespace vcs
