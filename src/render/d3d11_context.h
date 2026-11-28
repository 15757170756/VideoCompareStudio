#pragma once

#include <QString>
#include <wrl/client.h>
#include <mutex>
#include <d3d11.h>

struct AVBufferRef;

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
    std::recursive_mutex& immediateContextMutex();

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
};

} // namespace vcs
