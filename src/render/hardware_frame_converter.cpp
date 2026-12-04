#include "render/hardware_frame_converter.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <d3d11_1.h>

namespace vcs {

HardwareFrameConverter::~HardwareFrameConverter() = default;

void HardwareFrameConverter::reset()
{
    inputViews_.clear();
    inputTexture_.Reset();
    outputShaderView_.Reset();
    outputView_.Reset();
    outputTexture_.Reset();
    processor_.Reset();
    enumerator_.Reset();
    videoContext1_.Reset();
    videoContext_.Reset();
    videoDevice_.Reset();
    sourceSize_ = {};
    outputSize_ = {};
}

bool HardwareFrameConverter::ensureProcessor(
    ID3D11Device* device, QSize sourceSize, QSize outputSize, QString* error)
{
    reset();
    if (!device || sourceSize.isEmpty() || outputSize.isEmpty()) {
        if (error) *error = QStringLiteral("Invalid device or size");
        return false;
    }
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(videoDevice_.GetAddressOf())))
        || !videoDevice_) {
        if (error) *error = QStringLiteral("ID3D11VideoDevice unavailable");
        return false;
    }
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = static_cast<UINT>(sourceSize.width());
    content.InputHeight = static_cast<UINT>(sourceSize.height());
    content.OutputWidth = static_cast<UINT>(outputSize.width());
    content.OutputHeight = static_cast<UINT>(outputSize.height());
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    if (FAILED(videoDevice_->CreateVideoProcessorEnumerator(
            &content, enumerator_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("CreateVideoProcessorEnumerator failed");
        return false;
    }
    if (FAILED(videoDevice_->CreateVideoProcessor(
            enumerator_.Get(), 0, processor_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("CreateVideoProcessor failed");
        return false;
    }

    D3D11_TEXTURE2D_DESC description{};
    description.Width = static_cast<UINT>(outputSize.width());
    description.Height = static_cast<UINT>(outputSize.height());
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(
            &description, nullptr, outputTexture_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("Output texture creation failed");
        return false;
    }
    if (FAILED(device->CreateShaderResourceView(
            outputTexture_.Get(), nullptr, outputShaderView_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("Output SRV creation failed");
        return false;
    }
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDescription{};
    outputDescription.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    outputDescription.Texture2D.MipSlice = 0;
    if (FAILED(videoDevice_->CreateVideoProcessorOutputView(
            outputTexture_.Get(), enumerator_.Get(), &outputDescription,
            outputView_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("Output view creation failed");
        return false;
    }
    sourceSize_ = sourceSize;
    outputSize_ = outputSize;
    return true;
}

bool HardwareFrameConverter::convert(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    const AVFrame* hardwareFrame,
    ID3D11ShaderResourceView** outputView,
    int* width,
    int* height,
    QString* error,
    QSize outputSize)
{
    if (!context || !hardwareFrame || hardwareFrame->format != AV_PIX_FMT_D3D11
        || !hardwareFrame->data[0]) {
        if (error) *error = QStringLiteral("Not a D3D11 hardware frame");
        return false;
    }
    auto* texture = reinterpret_cast<ID3D11Texture2D*>(hardwareFrame->data[0]);
    const auto slice = reinterpret_cast<uintptr_t>(hardwareFrame->data[1]);
    const QSize sourceSize(hardwareFrame->width, hardwareFrame->height);
    if (sourceSize.isEmpty()) {
        if (error) *error = QStringLiteral("Invalid hardware texture");
        return false;
    }
    if (outputSize.isEmpty()) outputSize = sourceSize;
    if (sourceSize != sourceSize_ || outputSize != outputSize_ || !processor_) {
        if (!ensureProcessor(device, sourceSize, outputSize, error)) {
            return false;
        }
    }
    if (!videoContext_) {
        if (FAILED(context->QueryInterface(IID_PPV_ARGS(videoContext_.GetAddressOf())))) {
            if (error) *error = QStringLiteral("ID3D11VideoContext unavailable");
            return false;
        }
        videoContext_.As(&videoContext1_);
    }

    if (texture != inputTexture_.Get()) {
        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);
        inputViews_.clear();
        inputViews_.resize(description.ArraySize);
        inputTexture_ = texture;
    }
    if (slice >= inputViews_.size()) {
        if (error) *error = QStringLiteral("Decoder slice is outside the texture array");
        return false;
    }
    auto& inputView = inputViews_[slice];
    if (!inputView) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDescription{};
        inputDescription.FourCC = 0;
        inputDescription.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        inputDescription.Texture2D.MipSlice = 0;
        inputDescription.Texture2D.ArraySlice = static_cast<UINT>(slice);
        if (FAILED(videoDevice_->CreateVideoProcessorInputView(
                texture, enumerator_.Get(), &inputDescription,
                inputView.GetAddressOf()))) {
            if (error) *error = QStringLiteral("Input view creation failed");
            return false;
        }
    }

    RECT sourceRect{0, 0, sourceSize.width(), sourceSize.height()};
    RECT destinationRect{0, 0, outputSize.width(), outputSize.height()};
    videoContext_->VideoProcessorSetStreamSourceRect(processor_.Get(), 0, TRUE, &sourceRect);
    videoContext_->VideoProcessorSetStreamDestRect(processor_.Get(), 0, TRUE, &destinationRect);
    const bool bt2020 = hardwareFrame->colorspace == AVCOL_SPC_BT2020_NCL
        || hardwareFrame->colorspace == AVCOL_SPC_BT2020_CL;
    const bool bt709 = hardwareFrame->colorspace == AVCOL_SPC_BT709 || bt2020
        || (hardwareFrame->colorspace == AVCOL_SPC_UNSPECIFIED && sourceSize.width() >= 1280);
    const bool fullRange = hardwareFrame->color_range == AVCOL_RANGE_JPEG;
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE legacyColorSpace{};
    legacyColorSpace.YCbCr_Matrix = bt709;
    legacyColorSpace.Nominal_Range = fullRange ? 1 : 2;
    videoContext_->VideoProcessorSetStreamColorSpace(processor_.Get(), 0, &legacyColorSpace);
    if (videoContext1_) {
        auto inputColorSpace = fullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601
                                         : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601;
        if (bt2020) {
            inputColorSpace = fullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020
                                        : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P2020;
            if (hardwareFrame->color_trc == AVCOL_TRC_SMPTE2084) {
                inputColorSpace = DXGI_COLOR_SPACE_YCBCR_STUDIO_G2084_LEFT_P2020;
            } else if (hardwareFrame->color_trc == AVCOL_TRC_ARIB_STD_B67) {
                inputColorSpace = fullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_GHLG_TOPLEFT_P2020
                                            : DXGI_COLOR_SPACE_YCBCR_STUDIO_GHLG_TOPLEFT_P2020;
            }
        } else if (bt709) {
            inputColorSpace = fullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709
                                        : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
        }
        videoContext1_->VideoProcessorSetStreamColorSpace1(processor_.Get(), 0, inputColorSpace);
        videoContext1_->VideoProcessorSetOutputColorSpace1(processor_.Get(), DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    }
    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.OutputIndex = 0;
    stream.InputFrameOrField = 0;
    stream.pInputSurface = inputView.Get();
    const HRESULT result = videoContext_->VideoProcessorBlt(
        processor_.Get(), outputView_.Get(), 0, 1, &stream);
    if (FAILED(result)) {
        if (error) {
            *error = QStringLiteral("VideoProcessorBlt failed: 0x%1")
                         .arg(static_cast<quint32>(result), 8, 16, QLatin1Char('0'));
        }
        return false;
    }
    if (outputView) *outputView = outputShaderView_.Get();
    if (width) *width = outputSize.width();
    if (height) *height = outputSize.height();
    return true;
}

} // namespace vcs
