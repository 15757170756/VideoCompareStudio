#pragma once

#include <QString>
#include <QSize>
#include <vector>

#include <d3d11_1.h>
#include <wrl/client.h>

struct AVFrame;

namespace vcs {

// Converts a D3D11VA hardware AVFrame (NV12 texture array slice) into a BGRA
// texture using ID3D11VideoProcessor. Keeps decoded frames on the GPU: the
// unified compositor can then sample the BGRA result directly.
class HardwareFrameConverter {
public:
    HardwareFrameConverter() = default;
    ~HardwareFrameConverter();

    HardwareFrameConverter(const HardwareFrameConverter&) = delete;
    HardwareFrameConverter& operator=(const HardwareFrameConverter&) = delete;

    bool convert(
        ID3D11Device* device,
        ID3D11DeviceContext* context,
        const AVFrame* hardwareFrame,
        ID3D11ShaderResourceView** outputView,
        int* width,
        int* height,
        QString* error = nullptr,
        QSize outputSize = {});

    void reset();

private:
    bool ensureProcessor(ID3D11Device* device, QSize sourceSize, QSize outputSize, QString* error);

    Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice_;
    Microsoft::WRL::ComPtr<ID3D11VideoContext> videoContext_;
    Microsoft::WRL::ComPtr<ID3D11VideoContext1> videoContext1_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> enumerator_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> processor_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> outputTexture_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> outputView_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> outputShaderView_;
    std::vector<Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView>> inputViews_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> inputTexture_;
    QSize sourceSize_;
    QSize outputSize_;
};

} // namespace vcs
