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
    inputView_.Reset();
    outputShaderView_.Reset();
    outputView_.Reset();
    outputRenderTarget_.Reset();
    outputTexture_.Reset();
    processor_.Reset();
    enumerator_.Reset();
    videoContext_.Reset();
    videoDevice_.Reset();
    inputTexture_ = nullptr;
    inputSlice_ = 0;
    width_ = 0;
    height_ = 0;
}

bool HardwareFrameConverter::ensureProcessor(
    ID3D11Device* device, int width, int height, QString* error)
{
    reset();
    if (!device || width <= 0 || height <= 0) {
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
    content.InputWidth = static_cast<UINT>(width);
    content.InputHeight = static_cast<UINT>(height);
    content.OutputWidth = static_cast<UINT>(width);
    content.OutputHeight = static_cast<UINT>(height);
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
    description.Width = static_cast<UINT>(width);
    description.Height = static_cast<UINT>(height);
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
    width_ = width;
    height_ = height;
    return true;
}

bool HardwareFrameConverter::convert(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    const AVFrame* hardwareFrame,
    ID3D11ShaderResourceView** outputView,
    int* width,
    int* height,
    QString* error)
{
    if (!hardwareFrame || hardwareFrame->format != AV_PIX_FMT_D3D11
        || !hardwareFrame->data[0]) {
        if (error) *error = QStringLiteral("Not a D3D11 hardware frame");
        return false;
    }
    return convert(device, context,
                   reinterpret_cast<ID3D11Texture2D*>(hardwareFrame->data[0]),
                   static_cast<unsigned int>(
                       reinterpret_cast<uintptr_t>(hardwareFrame->data[1])),
                   hardwareFrame->width, hardwareFrame->height,
                   outputView, width, height, error);
}

bool HardwareFrameConverter::convert(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    ID3D11Texture2D* texture,
    unsigned int slice,
    int frameWidth,
    int frameHeight,
    ID3D11ShaderResourceView** outputView,
    int* width,
    int* height,
    QString* error)
{
    if (!texture || frameWidth <= 0 || frameHeight <= 0) {
        if (error) *error = QStringLiteral("Invalid hardware texture");
        return false;
    }
    if (frameWidth != width_ || frameHeight != height_ || !processor_) {
        if (!ensureProcessor(device, frameWidth, frameHeight, error)) {
            return false;
        }
    }
    if (!videoContext_) {
        if (FAILED(context->QueryInterface(IID_PPV_ARGS(videoContext_.GetAddressOf())))) {
            if (error) *error = QStringLiteral("ID3D11VideoContext unavailable");
            return false;
        }
    }

    if (!inputView_ || texture != inputTexture_ || slice != inputSlice_) {
        inputView_.Reset();
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDescription{};
        inputDescription.FourCC = 0;
        inputDescription.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        inputDescription.Texture2D.MipSlice = 0;
        inputDescription.Texture2D.ArraySlice = slice;
        if (FAILED(videoDevice_->CreateVideoProcessorInputView(
                texture, enumerator_.Get(), &inputDescription,
                inputView_.GetAddressOf()))) {
            if (error) *error = QStringLiteral("Input view creation failed");
            return false;
        }
        inputTexture_ = texture;
        inputSlice_ = slice;
    }

    RECT sourceRect{0, 0, frameWidth, frameHeight};
    RECT destinationRect{0, 0, width_, height_};
    videoContext_->VideoProcessorSetStreamSourceRect(processor_.Get(), 0, TRUE, &sourceRect);
    videoContext_->VideoProcessorSetStreamDestRect(processor_.Get(), 0, TRUE, &destinationRect);
    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.OutputIndex = 0;
    stream.InputFrameOrField = 0;
    stream.pInputSurface = inputView_.Get();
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
    if (width) *width = width_;
    if (height) *height = height_;
    return true;
}

} // namespace vcs
