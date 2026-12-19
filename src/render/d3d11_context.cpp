#include "render/d3d11_context.h"
#include "render/playback_trace.h"

#ifdef VCS_HAVE_NATIVE_PLACEBO_D3D11
#include "render/placebo_d3d11_input.h"
#endif

#include <algorithm>
#include <array>
#include <utility>
#include <QElapsedTimer>

#include <dxgi1_2.h>
#include <dxgi1_6.h>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

namespace vcs {

namespace {
thread_local qint64 ffmpegWaitUs = 0;
thread_local profile::Tick ffmpegHeldSince = 0;
thread_local unsigned ffmpegLockDepth = 0;
}

D3D11Context::~D3D11Context()
{
    releaseHardwareDeviceContext();
}

void D3D11Context::ffmpegLockImmediateContext(void* context)
{
    auto* self = static_cast<D3D11Context*>(context);
    if (ffmpegLockDepth++ != 0) {
        self->immediateContextMutex_.lock();
        return;
    }
    const bool timed = profile::enabled || tracePlaybackStages();
    QElapsedTimer wait;
    if (timed) wait.start();
    std::unique_lock lock(self->immediateContextMutex_);
    if (self->gridHandoff_.offer(lock)) profile::count(profile::workerYields);
    lock.release(); // FFmpeg pairs this acquisition with ffmpegUnlockImmediateContext.
    if (timed) {
        const auto ns = wait.nsecsElapsed();
        ffmpegWaitUs = ns / 1000;
        if (profile::enabled) {
            ffmpegHeldSince = profile::now();
            profile::setOwner(profile::decodeHold, profile::worker);
            profile::record(profile::decodeWait, profile::worker, ns);
        }
    }
}

void D3D11Context::ffmpegUnlockImmediateContext(void* context)
{
    auto* self = static_cast<D3D11Context*>(context);
    if (profile::enabled && ffmpegLockDepth == 1) {
        profile::elapsed(profile::decodeHold, ffmpegHeldSince);
        profile::clearOwner();
    }
    self->immediateContextMutex_.unlock();
    if (--ffmpegLockDepth != 0) return;
    if (tracePlaybackStages() && ffmpegWaitUs >= 3000) {
        qInfo("VCS_STAGE decode_lock %lld", static_cast<long long>(ffmpegWaitUs));
    }
}

bool D3D11Context::nativeHdrPreviewEnabled() const
{
#ifdef VCS_HAVE_NATIVE_PLACEBO_D3D11
    static const QByteArray preference = qgetenv("VCS_NATIVE_PLACEBO_D3D11");
    return (preference.isEmpty() || preference == "1") && featureLevel_ >= D3D_FEATURE_LEVEL_11_0;
#else
    return false;
#endif
}

std::shared_ptr<ID3D11ShaderResourceView> D3D11Context::renderNativeHdrPreview(
    const AVFrame* frame, unsigned width, unsigned height, bool& vividStatisticsUsed,
    VcsPlaceboInput*& input, Microsoft::WRL::ComPtr<ID3D11Texture2D>& sampleableCopy,
    int toneMapMode, bool referenceSdr, VcsHdrDecision& decision,
    float cropX, float cropY, float cropW, float cropH)
{
    vividStatisticsUsed = false;
#ifdef VCS_HAVE_NATIVE_PLACEBO_D3D11
    if (!frame || !frame->data[0] || !width || !height || !device_) return {};
    const bool upload422 = frame->format == AV_PIX_FMT_YUV422P10LE;
    if (!upload422 && frame->format != AV_PIX_FMT_D3D11) return {};
    static const int traceMode = qEnvironmentVariableIntValue("VCS_TRACE_PRESENT");
    const bool trace = traceMode == 1 || tracePlaybackStages();
    static const bool cacheInput = qEnvironmentVariable("VCS_NATIVE_INPUT_CACHE") != QStringLiteral("0");
    static const bool forceSurfaceCopy = qgetenv("VCS_D3D11_SHADER_SURFACES") == "0";
    static const bool authored = qEnvironmentVariableIntValue("VCS_HDR10PLUS_AUTHORED_CURVE") == 1;
    static const QByteArray vividOverride = qgetenv("VCS_CUVA_SCENE_STATISTICS");
    const bool vivid = vividOverride == "1" ||
        (vividOverride.isEmpty() && toneMapMode == VCS_HDR_TONE_HLG_SDR);
    QElapsedTimer timer;
    if (trace) timer.start();
    const auto poolStart = profile::start();
    std::shared_ptr<PreviewTarget> target;
    std::shared_ptr<PreviewTarget> displaced;
    {
        const std::lock_guard lock(previewTargetsMutex_);
        const auto free = [](const auto& item) { return item.use_count() == 1; };
        const auto reusable = std::find_if(previewTargets_.begin(), previewTargets_.end(),
            [&](const auto& item) { return free(item) && item->width == width && item->height == height; });
        if (reusable != previewTargets_.end()) {
            target = *reusable;
        } else {
            // Eight sources, each with a three-frame queue plus current, in-flight
            // and transient transport references. Replace an idle mismatched size.
            constexpr std::size_t maxTargets = 8 * 7;
            const auto idle = std::find_if(previewTargets_.begin(), previewTargets_.end(), free);
            if (idle == previewTargets_.end() && previewTargets_.size() >= maxTargets) return {};

            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            target = std::make_shared<PreviewTarget>();
            target->width = width;
            target->height = height;
            if (FAILED(device_->CreateTexture2D(&desc, nullptr, target->texture.GetAddressOf()))
                || FAILED(device_->CreateShaderResourceView(target->texture.Get(), nullptr,
                                                             target->view.GetAddressOf()))) return {};
            if (idle != previewTargets_.end()) displaced = std::exchange(*idle, target);
            else previewTargets_.push_back(target);
            profile::count(profile::targetAlloc);
            if (traceMode || tracePlaybackStages()) qInfo("VCS_NATIVE_TARGET_ALLOC %ux%u", width, height);
        }
    }
    profile::elapsed(profile::poolAcquire, poolStart);
    profile::dimensions(profile::worker, width, height, true);
    if (trace) timer.restart();
    qint64 lockUs = 0;
    bool ok;
    {
        const auto waitStart = profile::start();
        std::unique_lock lock(immediateContextMutex_);
        if (!ffmpegLockDepth && gridHandoff_.offer(lock)) profile::count(profile::workerYields);
        profile::Timer hold{profile::hdrHold};
        profile::Owner owner{profile::hdrHold, profile::worker};
        profile::elapsed(profile::hdrWait, waitStart);
        if (trace) lockUs = timer.nsecsElapsed() / 1000;
        if (!nativeHdrPreview_) {
            profile::Timer init{profile::bridgeInit};
            nativeHdrPreview_ = vcs_placebo_d3d11_create(device_.Get());
            if (nativeHdrPreview_)
                vcs_placebo_d3d11_set_vivid_viewport(nativeHdrPreview_, vividViewport_);
        }
        if (displaced) vcs_placebo_d3d11_release_output(nativeHdrPreview_, &displaced->nativeOutput);
        if (!nativeHdrPreview_) return {};
        auto* decoderTexture = reinterpret_cast<ID3D11Texture2D*>(frame->data[0]);
        D3D11_TEXTURE2D_DESC sourceDesc{};
        if (!upload422) decoderTexture->GetDesc(&sourceDesc);
        AVFrame copyFrame{};
        if (!upload422 && (forceSurfaceCopy || !(sourceDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE))) {
            const auto slice = reinterpret_cast<uintptr_t>(frame->data[1]);
            if ((sourceDesc.Format != DXGI_FORMAT_NV12 && sourceDesc.Format != DXGI_FORMAT_P010)
                || slice >= sourceDesc.ArraySize || sourceDesc.MipLevels != 1
                || sourceDesc.SampleDesc.Count != 1) return {};
            D3D11_TEXTURE2D_DESC cached{};
            if (sampleableCopy) sampleableCopy->GetDesc(&cached);
            if (cached.Width != sourceDesc.Width || cached.Height != sourceDesc.Height
                || cached.Format != sourceDesc.Format) {
                sourceDesc.ArraySize = 1;
                sourceDesc.Usage = D3D11_USAGE_DEFAULT;
                sourceDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                sourceDesc.CPUAccessFlags = sourceDesc.MiscFlags = 0;
                Microsoft::WRL::ComPtr<ID3D11Texture2D> replacement;
                if (FAILED(device_->CreateTexture2D(&sourceDesc, nullptr, replacement.GetAddressOf()))) return {};
                vcs_placebo_d3d11_release_input(nativeHdrPreview_, &input);
                sampleableCopy = std::move(replacement);
                if (traceMode || tracePlaybackStages()) qInfo("VCS_HDR_GPU_COPY_ALLOC %ux%u", sourceDesc.Width, sourceDesc.Height);
            }
            // The renderer and decoder serialize commands on the same context.
            // Reuse one sampleable texture per decoder and retain frame side data.
            queries_.begin(immediateContext_.Get(), profile::hdrGpu, profile::worker);
            const auto copyStart = profile::start();
            immediateContext_->CopySubresourceRegion(sampleableCopy.Get(), 0, 0, 0, 0,
                decoderTexture, static_cast<UINT>(slice), nullptr);
            profile::elapsed(profile::copyCpu, copyStart);
            queries_.copied(immediateContext_.Get());
            profile::count(profile::copyCommands);
            copyFrame = *frame;
            copyFrame.data[0] = reinterpret_cast<uint8_t*>(sampleableCopy.Get());
            copyFrame.data[1] = nullptr;
            frame = &copyFrame;
        } else {
            queries_.begin(immediateContext_.Get(), profile::hdrGpu, profile::worker);
        }
        const auto renderStart = profile::start();
        ok = vcs_placebo_d3d11_render_cached_roi(nativeHdrPreview_, cacheInput || upload422 ? &input : nullptr,
                                                 frame, cacheInput ? &target->nativeOutput : nullptr,
                                                 target->texture.Get(), authored, vivid, toneMapMode,
                                                 referenceSdr, &vividStatisticsUsed, &decision,
                                                 cropX, cropY, cropW, cropH);
        profile::elapsed(profile::hdrCpu, renderStart);
        queries_.end(immediateContext_.Get());
    }
    if (trace) {
        const auto totalUs = timer.nsecsElapsed() / 1000;
        if (lockUs >= 3000 || totalUs - lockUs >= 5000) qInfo("VCS_PLACEBO_SLOW lock_us=%lld call_us=%lld",
            static_cast<long long>(lockUs), static_cast<long long>(totalUs - lockUs));
    }
    if (!ok) return {};
    auto* view = target->view.Get();
    return {std::move(target), view};
#else
    Q_UNUSED(frame);
    Q_UNUSED(width);
    Q_UNUSED(height);
    Q_UNUSED(input);
    Q_UNUSED(sampleableCopy);
    Q_UNUSED(toneMapMode);
    Q_UNUSED(referenceSdr);
    Q_UNUSED(decision);
    Q_UNUSED(cropX);
    Q_UNUSED(cropY);
    Q_UNUSED(cropW);
    Q_UNUSED(cropH);
    return {};
#endif
}

void D3D11Context::releaseNativeHdrInput(VcsPlaceboInput*& input)
{
#ifdef VCS_HAVE_NATIVE_PLACEBO_D3D11
    if (!input) return;
    const std::lock_guard lock(immediateContextMutex_);
    profile::Owner owner{profile::releaseHold, profile::worker};
    profile::Timer hold{profile::releaseHold};
    vcs_placebo_d3d11_release_input(nativeHdrPreview_, &input);
#else
    Q_UNUSED(input);
#endif
}

void D3D11Context::releaseHardwareDeviceContext()
{
#ifdef VCS_HAVE_NATIVE_PLACEBO_D3D11
    const std::lock_guard lock(immediateContextMutex_);
    for (const auto& target : previewTargets_) {
        vcs_placebo_d3d11_release_output(nativeHdrPreview_, &target->nativeOutput);
    }
    vcs_placebo_d3d11_destroy(nativeHdrPreview_);
    nativeHdrPreview_ = nullptr;
    previewTargets_.clear();
#endif
    if (ffmpegHardwareDeviceContext_) {
        av_buffer_unref(&ffmpegHardwareDeviceContext_);
    }
}

bool D3D11Context::initialize()
{
    releaseHardwareDeviceContext();
    queries_ = {};
    device_.Reset();
    immediateContext_.Reset();
    errorString_.clear();
    adapterVendorId_ = 0;
    adapterDeviceId_ = 0;
    vividViewport_ = false;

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

    // Use DXGI's hardware preference order without favoring a manufacturer.
    Microsoft::WRL::ComPtr<IDXGIFactory1> dxgiFactory;
    HRESULT result = E_FAIL;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&dxgiFactory)))) {
        Microsoft::WRL::ComPtr<IDXGIFactory6> gpuFactory;
        dxgiFactory.As(&gpuFactory);
        for (UINT adapterIndex = 0;; ++adapterIndex) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
            const HRESULT enumResult = gpuFactory
                ? gpuFactory->EnumAdapterByGpuPreference(adapterIndex, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                    IID_PPV_ARGS(candidate.GetAddressOf()))
                : dxgiFactory->EnumAdapters1(adapterIndex, candidate.GetAddressOf());
            if (FAILED(enumResult)) break;

            DXGI_ADAPTER_DESC1 description{};
            if (FAILED(candidate->GetDesc1(&description))
                || (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
                continue;
            }
            result = createDevice(candidate.Get(), D3D_DRIVER_TYPE_UNKNOWN);
            if (SUCCEEDED(result)) break;
            device_.Reset();
            immediateContext_.Reset();
        }
    }

    if (FAILED(result)) {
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
        profile::adapter(adapterDescription.Description, adapterDescription.VendorId, adapterDescription.DeviceId);
        adapterVendorId_ = adapterDescription.VendorId;
        adapterDeviceId_ = adapterDescription.DeviceId;
        const auto viewport = qgetenv("VCS_VIVID_VIEWPORT");
        vividViewport_ = viewport == "1" || (viewport.isEmpty()
            && adapterVendorId_ == 0x8086 && adapterDeviceId_ == 0x46d4);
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
    const QByteArray shaderSurfaces = qgetenv("VCS_D3D11_SHADER_SURFACES");
    if (shaderSurfaces == "1"
        || (shaderSurfaces.isEmpty() && adapterVendorId_ == 0x10DE && nativeHdrPreviewEnabled())) {
        d3d11Context->BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    }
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

QString D3D11Context::displayHdrInfo(bool* hdrAvailable, HMONITOR monitor) const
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
    const auto findOutput = [monitor](IDXGIAdapter* owner) {
        Microsoft::WRL::ComPtr<IDXGIOutput> candidate;
        for (UINT index = 0; SUCCEEDED(owner->EnumOutputs(index, candidate.ReleaseAndGetAddressOf())); ++index) {
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(candidate->GetDesc(&desc)) && desc.AttachedToDesktop
                && (!monitor || desc.Monitor == monitor)) return candidate;
        }
        return Microsoft::WRL::ComPtr<IDXGIOutput>{};
    };
    auto output = findOutput(adapter.Get());
    if (!output && monitor) {
        // On hybrid graphics the monitor can belong to another adapter.
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> owner;
            for (UINT index = 0; !output && SUCCEEDED(factory->EnumAdapters1(
                     index, owner.ReleaseAndGetAddressOf())); ++index) {
                output = findOutput(owner.Get());
            }
        }
    }
    if (!output) return QStringLiteral("Display: no matching attached output");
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
