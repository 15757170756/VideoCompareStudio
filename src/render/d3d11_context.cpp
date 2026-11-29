#include "render/d3d11_context.h"

#include <array>

#include <dxgi1_2.h>
#include <dxgi1_6.h>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

namespace vcs {

D3D11Context::~D3D11Context()
{
    releaseHardwareDeviceContext();
}

void D3D11Context::ffmpegLockImmediateContext(void* context)
{
    auto* self = static_cast<D3D11Context*>(context);
    self->immediateContextMutex_.lock();
}

void D3D11Context::ffmpegUnlockImmediateContext(void* context)
{
    auto* self = static_cast<D3D11Context*>(context);
    self->immediateContextMutex_.unlock();
}

void D3D11Context::releaseHardwareDeviceContext()
{
    if (ffmpegHardwareDeviceContext_) {
        av_buffer_unref(&ffmpegHardwareDeviceContext_);
    }
}

bool D3D11Context::initialize()
{
    releaseHardwareDeviceContext();
    device_.Reset();
    immediateContext_.Reset();
    errorString_.clear();
    adapterVendorId_ = 0;
    adapterDeviceId_ = 0;

    constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    constexpr std::array<D3D_FEATURE_LEVEL, 4> featureLevels = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };
    constexpr std::array<D3D_FEATURE_LEVEL, 3> fallbackLevels = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };

    auto createDevice = [&](IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType) {
        HRESULT createResult = D3D11CreateDevice(
            adapter, driverType, nullptr, flags,
            featureLevels.data(), static_cast<UINT>(featureLevels.size()),
            D3D11_SDK_VERSION, device_.GetAddressOf(), &featureLevel_,
            immediateContext_.GetAddressOf());
        if (createResult == E_INVALIDARG) {
            createResult = D3D11CreateDevice(
                adapter, driverType, nullptr, flags,
                fallbackLevels.data(), static_cast<UINT>(fallbackLevels.size()),
                D3D11_SDK_VERSION, device_.ReleaseAndGetAddressOf(), &featureLevel_,
                immediateContext_.ReleaseAndGetAddressOf());
        }
        return createResult;
    };

    // Prefer the discrete NVIDIA adapter when present. On hybrid laptops and
    // desktops, the default DXGI adapter may otherwise be the integrated GPU.
    Microsoft::WRL::ComPtr<IDXGIFactory1> dxgiFactory;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> preferredAdapter;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&dxgiFactory)))) {
        SIZE_T largestDedicatedMemory = 0;
        for (UINT adapterIndex = 0;; ++adapterIndex) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
            const HRESULT enumResult = dxgiFactory->EnumAdapters1(adapterIndex, candidate.GetAddressOf());
            if (enumResult == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (FAILED(enumResult)) {
                continue;
            }

            DXGI_ADAPTER_DESC1 description{};
            if (FAILED(candidate->GetDesc1(&description))
                || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
                continue;
            }
            if (description.VendorId == 0x10DE) {
                preferredAdapter = candidate;
                break;
            }
            if (!preferredAdapter || description.DedicatedVideoMemory > largestDedicatedMemory) {
                largestDedicatedMemory = description.DedicatedVideoMemory;
                preferredAdapter = candidate;
            }
        }
    }

    HRESULT result = preferredAdapter
        ? createDevice(preferredAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN)
        : createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE);
    if (FAILED(result) && preferredAdapter) {
        device_.Reset();
        immediateContext_.Reset();
        result = createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE);
    }

    if (FAILED(result)) {
        errorString_ = QStringLiteral("D3D11CreateDevice failed (HRESULT 0x%1).")
            .arg(static_cast<quint32>(result), 8, 16, QLatin1Char('0'));
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC adapterDescription{};
    if (SUCCEEDED(device_.As(&dxgiDevice))
        && SUCCEEDED(dxgiDevice->GetAdapter(adapter.GetAddressOf()))
        && SUCCEEDED(adapter->GetDesc(&adapterDescription))) {
        adapterVendorId_ = adapterDescription.VendorId;
        adapterDeviceId_ = adapterDescription.DeviceId;
    }

    // FFmpeg and the renderer deliberately share this exact D3D11 device/context.
    // D3D11VA AVFrames can therefore be passed to the video processor without a
    // GPU->CPU->GPU round trip.
    ffmpegHardwareDeviceContext_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!ffmpegHardwareDeviceContext_) {
        errorString_ = QStringLiteral("D3D11 is ready, but FFmpeg could not allocate a D3D11VA device context.");
        return true;
    }

    auto* deviceContext = reinterpret_cast<AVHWDeviceContext*>(ffmpegHardwareDeviceContext_->data);
    auto* d3d11Context = reinterpret_cast<AVD3D11VADeviceContext*>(deviceContext->hwctx);
    d3d11Context->device = device_.Get();
    d3d11Context->device->AddRef();
    d3d11Context->device_context = immediateContext_.Get();
    d3d11Context->device_context->AddRef();
    // Decoder surfaces are D3D11 video-decoder resources. The video processor
    // consumes them directly through an input view; no shader-resource bind is needed.
    d3d11Context->BindFlags = D3D11_BIND_DECODER;
    d3d11Context->lock = &D3D11Context::ffmpegLockImmediateContext;
    d3d11Context->unlock = &D3D11Context::ffmpegUnlockImmediateContext;
    d3d11Context->lock_ctx = this;

    const int ffmpegResult = av_hwdevice_ctx_init(ffmpegHardwareDeviceContext_);
    if (ffmpegResult < 0) {
        av_buffer_unref(&ffmpegHardwareDeviceContext_);
        errorString_ = QStringLiteral(
            "D3D11 is ready, but FFmpeg D3D11VA initialization failed (%1). Software decode remains available.")
            .arg(ffmpegResult);
        return true;
    }

    return true;
}

bool D3D11Context::isInitialized() const
{
    return device_ != nullptr && immediateContext_ != nullptr;
}

bool D3D11Context::isHardwareDecodeAvailable() const
{
    return isInitialized() && ffmpegHardwareDeviceContext_ != nullptr;
}

QString D3D11Context::errorString() const
{
    return errorString_;
}

ID3D11Device* D3D11Context::device() const
{
    return device_.Get();
}

ID3D11DeviceContext* D3D11Context::immediateContext() const
{
    return immediateContext_.Get();
}

AVBufferRef* D3D11Context::ffmpegHardwareDeviceContext() const
{
    return ffmpegHardwareDeviceContext_;
}

unsigned int D3D11Context::adapterVendorId() const
{
    return adapterVendorId_;
}

unsigned int D3D11Context::adapterDeviceId() const
{
    return adapterDeviceId_;
}

D3D_FEATURE_LEVEL D3D11Context::featureLevel() const
{
    return featureLevel_;
}

QString D3D11Context::displayHdrInfo(bool* hdrAvailable) const
{
    if (hdrAvailable) *hdrAvailable = false;
    if (!device_) {
        return QStringLiteral("Display: unknown (no D3D device)");
    }
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(device_.As(&dxgiDevice))) {
        return QStringLiteral("Display: unknown (DXGI device unavailable)");
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(adapter.GetAddressOf()))) {
        return QStringLiteral("Display: unknown (no DXGI adapter)");
    }
    Microsoft::WRL::ComPtr<IDXGIOutput> output;
    if (FAILED(adapter->EnumOutputs(0, output.GetAddressOf()))) {
        return QStringLiteral("Display: no attached output");
    }
    Microsoft::WRL::ComPtr<IDXGIOutput6> output6;
    if (FAILED(output.As(&output6))) {
        return QStringLiteral("Display: HDR query unavailable");
    }
    DXGI_OUTPUT_DESC1 description{};
    if (FAILED(output6->GetDesc1(&description))) {
        return QStringLiteral("Display: HDR query failed");
    }
    const bool hdr = description.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020
        || description.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
    if (hdrAvailable) *hdrAvailable = hdr;
    const QString colourSpace =
        description.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020
            ? QStringLiteral("HDR10")
            : description.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709
                ? QStringLiteral("scRGB")
                : QStringLiteral("SDR");
    return QStringLiteral("Display: %1 · %2 · max %3 nits")
        .arg(hdr ? QStringLiteral("HDR capable") : QStringLiteral("SDR only"))
        .arg(colourSpace)
        .arg(static_cast<int>(description.MaxLuminance));
}

std::recursive_mutex& D3D11Context::immediateContextMutex()
{
    return immediateContextMutex_;
}

} // namespace vcs
