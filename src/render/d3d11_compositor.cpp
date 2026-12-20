#include "render/d3d11_compositor.h"

#include <d3dcompiler.h>

#include <cstring>

namespace vcs {
namespace {

void bindTriangleRasterizer(ID3D11DeviceContext* context)
{
    // libplacebo leaves the shared context's scissor set to its preview target.
    // Each compositor pass clips to its own viewport.
    context->RSSetState(nullptr);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

constexpr char kCompositorShader[] = R"(
struct VSOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

Texture2D referenceTexture : register(t0);
Texture2D candidateTexture : register(t1);
Texture2DArray decoderLuma : register(t2);
Texture2DArray decoderChroma : register(t3);
SamplerState linearSampler : register(s0);

cbuffer CompositeParams : register(b0) {
    float splitPosition;
    float overlayOpacity;
    float differenceGain;
    int mode;
    int blinkCandidate;
    float3 padding;
    float4 referenceCrop;
    float4 candidateCrop;
};

float3 SrgbToLinear(float3 c) {
    float3 lo = c / 12.92;
    float3 hi = pow(max((c + 0.055) / 1.055, 0.0), 2.4);
    return lerp(lo, hi, step(0.04045, c));
}

float3 LinearToSrgb(float3 c) {
    c = max(c, 0.0);
    float3 lo = c * 12.92;
    float3 hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return lerp(lo, hi, step(0.0031308, c));
}

cbuffer GridParams : register(b1) {
    float4 gridCrop;
    float4 decoderGeometry;
};

float4 PSGrid(VSOutput input) : SV_TARGET {
    float2 uv = gridCrop.xy + input.uv * gridCrop.zw;
    return referenceTexture.Sample(linearSampler, uv);
}

float4 PSComposite(VSOutput input) : SV_TARGET {
    float4 a = referenceTexture.Sample(linearSampler, referenceCrop.xy + input.uv * referenceCrop.zw);
    float4 b = candidateTexture.Sample(linearSampler, candidateCrop.xy + input.uv * candidateCrop.zw);
    if (mode == 0 || mode == 1) {
        return input.uv.x < splitPosition ? a : b;
    }
    if (mode == 2) {
        return lerp(a, b, saturate(overlayOpacity));
    }
    if (mode == 3) {
        return blinkCandidate != 0 ? b : a;
    }
    float3 diff = abs(SrgbToLinear(a.rgb) - SrgbToLinear(b.rgb)) * differenceGain;
    return float4(LinearToSrgb(diff), 1.0);
}

VSOutput VSMain(uint vertexId : SV_VertexID) {
    const float2 positions[3] = {
        float2(-1.0, -1.0),
        float2(-1.0,  3.0),
        float2( 3.0, -1.0)
    };
    const float2 texCoords[3] = {
        float2(0.0, 1.0),
        float2(0.0, -1.0),
        float2(2.0, 1.0)
    };
    VSOutput output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    output.uv = texCoords[vertexId];
    return output;
}

cbuffer BorderParams : register(b2) {
    float4 edgeRects[8];
};

float4 VSBorder(uint vertex : SV_VertexID, uint edge : SV_InstanceID) : SV_POSITION {
    const float2 corner[6] = {
        float2(0, 0), float2(1, 0), float2(0, 1),
        float2(0, 1), float2(1, 0), float2(1, 1)
    };
    float2 p = lerp(edgeRects[edge].xy, edgeRects[edge].zw, corner[vertex]);
    return float4(2 * p.x - 1, 1 - 2 * p.y, 0, 1);
}

float4 PSBorder() : SV_TARGET {
    return float4(0.76, 0.31, 0.34, 1);
}

float3 Nv12ToRgb(float y, float2 uv) {
    const float yy = (y - 16.0 / 255.0) * (255.0 / 219.0);
    const float u = (uv.x - 128.0 / 255.0) * (255.0 / 224.0);
    const float v = (uv.y - 128.0 / 255.0) * (255.0 / 224.0);
    const float r = yy + 1.5748 * v;
    const float g = yy - 0.1873 * u - 0.4681 * v;
    const float b = yy + 1.8556 * u;
    return saturate(float3(r, g, b));
}

float4 PSNv12Grid(VSOutput input) : SV_TARGET {
    float2 uv = gridCrop.xy + input.uv * gridCrop.zw;
    const float luma = referenceTexture.Sample(linearSampler, uv).r;
    const float2 chroma = candidateTexture.Sample(linearSampler, uv).rg;
    return float4(Nv12ToRgb(luma, chroma), 1.0);
}

float4 PSP010Grid(VSOutput input) : SV_TARGET {
    const float2 pos = (gridCrop.xy + input.uv * gridCrop.zw) * decoderGeometry.xy;
    const float2 texel = decoderGeometry.zw;
    const float2 lumaPos = clamp(pos, 0.5 * texel, decoderGeometry.xy - 0.5 * texel);
    const float2 chromaPos = clamp(pos + float2(0.5 * texel.x, 0),
                                  texel, decoderGeometry.xy - texel);
    const float y = decoderLuma.Sample(linearSampler, float3(lumaPos, 0)).r * (65535.0 / 64.0);
    const float2 c = decoderChroma.Sample(linearSampler, float3(chromaPos, 0)).rg * (65535.0 / 64.0);
    const float yy = (y - 64.0) / 876.0;
    const float2 uv = (c - 512.0) / 896.0;
    return float4(saturate(float3(yy + 1.5748 * uv.y,
                                 yy - 0.187324 * uv.x - 0.468124 * uv.y,
                                 yy + 1.8556 * uv.x)), 1);
}

float4 PSOverlay(VSOutput input) : SV_TARGET {
    return referenceTexture.Sample(linearSampler, input.uv);
}

float4 PSWipe(VSOutput input) : SV_TARGET {
    if (input.uv.x < splitPosition) {
        return referenceTexture.Sample(linearSampler, input.uv);
    }
    return candidateTexture.Sample(linearSampler, input.uv);
})";

QString hresultText(HRESULT result)
{
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
            | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(result), 0,
        reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    QString text;
    if (length && buffer) {
        text = QString::fromWCharArray(buffer, static_cast<int>(length)).trimmed();
    }
    if (buffer) {
        LocalFree(buffer);
    }
    if (text.isEmpty()) {
        text = QStringLiteral("HRESULT 0x%1").arg(static_cast<quint32>(result), 8, 16, QLatin1Char('0'));
    }
    return text;
}

} // namespace

D3D11Compositor::~D3D11Compositor() = default;

D3D11Compositor::Mode D3D11Compositor::fromCompareMode(int compareMode)
{
    switch (compareMode) {
    case 2: return Mode::Wipe;
    case 1: return Mode::Split;
    case 3: return Mode::Overlay;
    case 4: return Mode::Blink;
    case 5: return Mode::Difference;
    default: return Mode::Overlay;
    }
}

bool D3D11Compositor::initialize(ID3D11Device* device, QString* error)
{
    if (!device) {
        if (error) *error = QStringLiteral("No D3D11 device");
        return false;
    }
    device_ = device;
    return createShaders(error);
}

bool D3D11Compositor::createShaders(QString* error)
{
    Microsoft::WRL::ComPtr<ID3DBlob> vertexByteCode;
    Microsoft::WRL::ComPtr<ID3DBlob> pixelByteCode;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;

    HRESULT result = D3DCompile(
        kCompositorShader, sizeof(kCompositorShader) - 1, "Composite.hlsl", nullptr, nullptr,
        "VSMain", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        vertexByteCode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)) {
        if (error) *error = QStringLiteral("Vertex shader: %1").arg(hresultText(result));
        return false;
    }
    errors.Reset();
    result = D3DCompile(
        kCompositorShader, sizeof(kCompositorShader) - 1, "Composite.hlsl", nullptr, nullptr,
        "PSComposite", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        pixelByteCode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)) {
        if (error) {
            *error = errors ? QString::fromLocal8Bit(
                static_cast<const char*>(errors->GetBufferPointer()),
                static_cast<int>(errors->GetBufferSize()))
                            : QStringLiteral("Pixel shader: %1").arg(hresultText(result));
        }
        return false;
    }
    result = device_->CreateVertexShader(
        vertexByteCode->GetBufferPointer(), vertexByteCode->GetBufferSize(),
        nullptr, vertexShader_.GetAddressOf());
    if (SUCCEEDED(result)) {
        result = device_->CreatePixelShader(
            pixelByteCode->GetBufferPointer(), pixelByteCode->GetBufferSize(),
            nullptr, wipeShader_.GetAddressOf());
    }
    if (FAILED(result)) {
        if (error) *error = QStringLiteral("Create shaders: %1").arg(hresultText(result));
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> gridByteCode;
    errors.Reset();
    result = D3DCompile(
        kCompositorShader, sizeof(kCompositorShader) - 1, "Composite.hlsl", nullptr, nullptr,
        "PSGrid", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        gridByteCode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)
        || FAILED(device_->CreatePixelShader(
            gridByteCode->GetBufferPointer(), gridByteCode->GetBufferSize(),
            nullptr, gridShader_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("Create grid shader failed");
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> nv12ByteCode;
    errors.Reset();
    result = D3DCompile(
        kCompositorShader, sizeof(kCompositorShader) - 1, "Composite.hlsl", nullptr, nullptr,
        "PSNv12Grid", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        nv12ByteCode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)
        || FAILED(device_->CreatePixelShader(
            nv12ByteCode->GetBufferPointer(), nv12ByteCode->GetBufferSize(),
            nullptr, nv12GridShader_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("Create NV12 grid shader failed");
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> overlayByteCode;
    Microsoft::WRL::ComPtr<ID3DBlob> planarByteCode;
    errors.Reset();
    result = D3DCompile(
        kCompositorShader, sizeof(kCompositorShader) - 1, "Composite.hlsl", nullptr, nullptr,
        "PSP010Grid", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        planarByteCode.GetAddressOf(), errors.GetAddressOf());
    if (SUCCEEDED(result)) {
        device_->CreatePixelShader(planarByteCode->GetBufferPointer(), planarByteCode->GetBufferSize(),
                                   nullptr, planarGridShader_.GetAddressOf());
    }
    errors.Reset();
    result = D3DCompile(
        kCompositorShader, sizeof(kCompositorShader) - 1, "Composite.hlsl", nullptr, nullptr,
        "PSOverlay", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        overlayByteCode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)
        || FAILED(device_->CreatePixelShader(
            overlayByteCode->GetBufferPointer(), overlayByteCode->GetBufferSize(),
            nullptr, overlayShader_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("Create overlay shader failed");
        return false;
    }
    D3D11_BLEND_DESC blendDescription{};
    auto& blendTarget = blendDescription.RenderTarget[0];
    blendTarget.BlendEnable = TRUE;
    blendTarget.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendTarget.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendTarget.BlendOp = D3D11_BLEND_OP_ADD;
    blendTarget.SrcBlendAlpha = D3D11_BLEND_ONE;
    blendTarget.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blendTarget.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendTarget.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device_->CreateBlendState(
            &blendDescription, overlayBlendState_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("Create overlay blend state failed");
        return false;
    }

    D3D11_SAMPLER_DESC samplerDescription{};
    samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device_->CreateSamplerState(&samplerDescription, sampler_.GetAddressOf()))) {
        if (error) *error = QStringLiteral("Create sampler failed");
        return false;
    }

    D3D11_BUFFER_DESC constantDescription{};
    constantDescription.ByteWidth = 64;
    constantDescription.Usage = D3D11_USAGE_DYNAMIC;
    constantDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constantDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(
            &constantDescription, nullptr, constants_.GetAddressOf()))) {
        return false;
    }
    D3D11_BUFFER_DESC gridDescription = constantDescription;
    gridDescription.ByteWidth = 32;
    if (FAILED(device_->CreateBuffer(&gridDescription, nullptr, gridConstants_.GetAddressOf()))) return false;
    if (!createBorderShaders()) qWarning("Video comparison border shaders unavailable; using rectangle clears");
    return true;
}

bool D3D11Compositor::createBorderShaders()
{
    Microsoft::WRL::ComPtr<ID3DBlob> vertex, pixel;
    const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
    if (FAILED(D3DCompile(kCompositorShader, sizeof(kCompositorShader) - 1, nullptr,
                          nullptr, nullptr, "VSBorder", "vs_4_0", flags, 0, vertex.GetAddressOf(), nullptr))
        || FAILED(D3DCompile(kCompositorShader, sizeof(kCompositorShader) - 1, nullptr,
                             nullptr, nullptr, "PSBorder", "ps_4_0", flags, 0, pixel.GetAddressOf(), nullptr))
        || FAILED(device_->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(),
                                              nullptr, borderVertexShader_.ReleaseAndGetAddressOf()))
        || FAILED(device_->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(),
                                             nullptr, borderPixelShader_.ReleaseAndGetAddressOf()))) return false;
    D3D11_BUFFER_DESC description{};
    description.ByteWidth = sizeof(normalizedBorders_);
    description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device_->CreateBuffer(&description, nullptr, borderConstants_.GetAddressOf()))) return false;
    normalizedBorders_ = {};
    return true;
}

bool D3D11Compositor::drawBorders(
    ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
    const QSize& size, const D3D11_RECT* edges, UINT count)
{
    if (size.isEmpty() || count == 0 || count > normalizedBorders_.size()) return false;
    if (!borderConstants_) return false;
    decltype(normalizedBorders_) normalized{};
    const float w = static_cast<float>(size.width()), h = static_cast<float>(size.height());
    for (UINT edge = 0; edge < count; ++edge) {
        const auto& rect = edges[edge];
        normalized[edge] = {rect.left / w, rect.top / h, rect.right / w, rect.bottom / h};
    }
    if (normalized != normalizedBorders_) {
        context->UpdateSubresource(borderConstants_.Get(), 0, nullptr, normalized.data(), 0, 0);
        normalizedBorders_ = normalized;
    }
    D3D11_VIEWPORT viewport{0.f, 0.f, w, h, 0.f, 1.f};
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetBlendState(nullptr, nullptr, D3D11_DEFAULT_SAMPLE_MASK);
    bindTriangleRasterizer(context);
    context->VSSetShader(borderVertexShader_.Get(), nullptr, 0);
    context->VSSetConstantBuffers(2, 1, borderConstants_.GetAddressOf());
    context->PSSetShader(borderPixelShader_.Get(), nullptr, 0);
    context->DrawInstanced(6, count, 0, 0);
    return true;
}

bool D3D11Compositor::drawOverlay(
    ID3D11DeviceContext* context,
    ID3D11ShaderResourceView* texture,
    ID3D11RenderTargetView* target,
    int x,
    int y,
    int width,
    int height)
{
    if (!context || !texture || !target || !overlayShader_ || !overlayBlendState_
        || width <= 0 || height <= 0) {
        return false;
    }
    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = static_cast<float>(x);
    viewport.TopLeftY = static_cast<float>(y);
    viewport.Width = static_cast<float>(width);
    viewport.Height = static_cast<float>(height);
    viewport.MaxDepth = 1.0f;
    context->RSSetViewports(1, &viewport);
    bindTriangleRasterizer(context);
    context->OMSetRenderTargets(1, &target, nullptr);
    const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    context->OMSetBlendState(overlayBlendState_.Get(), blendFactor, 0xFFFFFFFF);
    context->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context->PSSetShader(overlayShader_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* view = texture;
    context->PSSetShaderResources(0, 1, &view);
    ID3D11SamplerState* sampler = sampler_.Get();
    context->PSSetSamplers(0, 1, &sampler);
    context->Draw(3, 0);
    context->OMSetBlendState(nullptr, blendFactor, 0xFFFFFFFF);
    ID3D11ShaderResourceView* nullView = nullptr;
    context->PSSetShaderResources(0, 1, &nullView);
    return true;
}

QRect D3D11Compositor::gridCellRect(const QSize& target, int columns, int rows, int slot)
{
    const int column = slot % columns;
    const int row = slot / columns;
    const int x = column * target.width() / columns;
    const int y = row * target.height() / rows;
    return QRect(x, y, (column + 1) * target.width() / columns - x,
                 (row + 1) * target.height() / rows - y);
}

bool D3D11Compositor::composeGrid(
    ID3D11DeviceContext* context,
    const std::vector<TileInput>& tiles,
    int columns,
    int rows,
    ID3D11RenderTargetView* target,
    int targetWidth,
    int targetHeight,
    bool fill,
    int targetOffsetX,
    int targetOffsetY)
{
    if (!context || !target || !gridShader_ || columns <= 0 || rows <= 0
        || targetWidth <= 0 || targetHeight <= 0) {
        return false;
    }
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetBlendState(nullptr, nullptr, D3D11_DEFAULT_SAMPLE_MASK);
    bindTriangleRasterizer(context);
    context->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context->PSSetShader(gridShader_.Get(), nullptr, 0);
    ID3D11SamplerState* sampler = sampler_.Get();
    context->PSSetSamplers(0, 1, &sampler);

    const auto count = qMin(tiles.size(), static_cast<std::size_t>(columns * rows));
    for (std::size_t index = 0; index < count; ++index) {
        const TileInput& tile = tiles[index];
        if (!tile.view) {
            continue;
        }
        const QRect cell = gridCellRect(QSize(targetWidth, targetHeight), columns, rows, static_cast<int>(index));
        if (cell.isEmpty()) continue;
        int cellX = cell.x() + targetOffsetX;
        int cellY = cell.y() + targetOffsetY;
        const int cellWidth = cell.width();
        const int cellHeight = cell.height();
        int viewportWidth = cellWidth;
        int viewportHeight = cellHeight;
        float cropWidth = 1.0f / qMax(1.0f, tile.scale);
        float cropHeight = cropWidth;
        if (tile.width > 0 && tile.height > 0) {
            const double aspect = static_cast<double>(tile.width) / tile.height;
            const double cellAspect = static_cast<double>(cellWidth) / cellHeight;
            if (fill) {
                if (aspect > cellAspect) cropWidth *= static_cast<float>(cellAspect / aspect);
                else cropHeight *= static_cast<float>(aspect / cellAspect);
            } else if (cellAspect > aspect) {
                viewportWidth = qRound(cellHeight * aspect);
                cellX += (cellWidth - viewportWidth) / 2;
            } else {
                viewportHeight = qRound(cellWidth / aspect);
                cellY += (cellHeight - viewportHeight) / 2;
            }
        }
        D3D11_VIEWPORT viewport{};
        viewport.TopLeftX = static_cast<float>(cellX);
        viewport.TopLeftY = static_cast<float>(cellY);
        viewport.Width = static_cast<float>(qMax(1, viewportWidth));
        viewport.Height = static_cast<float>(qMax(1, viewportHeight));
        viewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &viewport);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context->Map(
                gridConstants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            const QSize texture = tile.textureSize;
            const float crop[8]{
                qBound(0.0f, 0.5f + tile.panX - cropWidth / 2.0f, 1.0f - cropWidth),
                qBound(0.0f, 0.5f + tile.panY - cropHeight / 2.0f, 1.0f - cropHeight),
                cropWidth, cropHeight,
                texture.isEmpty() ? 1.0f : static_cast<float>(tile.width) / texture.width(),
                texture.isEmpty() ? 1.0f : static_cast<float>(tile.height) / texture.height(),
                texture.isEmpty() ? 0.0f : 1.0f / texture.width(),
                texture.isEmpty() ? 0.0f : 1.0f / texture.height()};
            std::memcpy(mapped.pData, crop, sizeof(crop));
            context->Unmap(gridConstants_.Get(), 0);
        }
        ID3D11Buffer* gridBuffer = gridConstants_.Get();
        context->PSSetConstantBuffers(1, 1, &gridBuffer);
        if (!tile.textureSize.isEmpty() && tile.chromaView && planarGridShader_) {
            context->PSSetShader(planarGridShader_.Get(), nullptr, 0);
            ID3D11ShaderResourceView* planes[2] = {tile.view, tile.chromaView};
            context->PSSetShaderResources(2, 2, planes);
        } else if (tile.nv12 && tile.chromaView && nv12GridShader_) {
            context->PSSetShader(nv12GridShader_.Get(), nullptr, 0);
            ID3D11ShaderResourceView* nv12Views[2] = {tile.view, tile.chromaView};
            context->PSSetShaderResources(0, 2, nv12Views);
        } else {
            context->PSSetShader(gridShader_.Get(), nullptr, 0);
            ID3D11ShaderResourceView* view = tile.view;
            context->PSSetShaderResources(0, 1, &view);
        }
        context->Draw(3, 0);
    }
    ID3D11ShaderResourceView* nullViews[4]{};
    context->PSSetShaderResources(0, 4, nullViews);
    D3D11_VIEWPORT full{};
    full.Width = static_cast<float>(targetWidth);
    full.Height = static_cast<float>(targetHeight);
    full.MaxDepth = 1.0f;
    context->RSSetViewports(1, &full);
    return true;
}

bool D3D11Compositor::compose(
    ID3D11DeviceContext* context,
    ID3D11ShaderResourceView* reference,
    ID3D11ShaderResourceView* candidate,
    ID3D11RenderTargetView* target,
    const Params& params,
    int viewportX,
    int viewportY,
    int viewportWidth,
    int viewportHeight)
{
    if (!context || !reference || !candidate || !target || !vertexShader_ || !wipeShader_) {
        return false;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(constants_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    struct Constants {
        float split;
        float opacity;
        float gain;
        int mode;
        int blink;
        float padding[3];
        std::array<float, 4> referenceCrop;
        std::array<float, 4> candidateCrop;
    } constants{
        qBound(0.0f, params.wipePosition, 1.0f),
        qBound(0.0f, params.overlayOpacity, 1.0f),
        params.differenceGain,
        static_cast<int>(params.mode),
        params.blinkShowCandidate ? 1 : 0,
        {0.0f, 0.0f, 0.0f}, params.referenceCrop, params.candidateCrop};
    static_assert(sizeof(Constants) == 64);
    std::memcpy(mapped.pData, &constants, sizeof(constants));
    context->Unmap(constants_.Get(), 0);

    D3D11_VIEWPORT viewport{};
    viewport.TopLeftX = static_cast<float>(viewportX);
    viewport.TopLeftY = static_cast<float>(viewportY);
    viewport.Width = static_cast<float>(qMax(1, viewportWidth));
    viewport.Height = static_cast<float>(qMax(1, viewportHeight));
    viewport.MaxDepth = 1.0f;
    context->RSSetViewports(1, &viewport);
    bindTriangleRasterizer(context);
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetBlendState(nullptr, nullptr, D3D11_DEFAULT_SAMPLE_MASK);
    context->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context->PSSetShader(wipeShader_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* views[2] = {reference, candidate};
    context->PSSetShaderResources(0, 2, views);
    ID3D11SamplerState* sampler = sampler_.Get();
    context->PSSetSamplers(0, 1, &sampler);
    ID3D11Buffer* buffer = constants_.Get();
    context->PSSetConstantBuffers(0, 1, &buffer);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* nullViews[2] = {nullptr, nullptr};
    context->PSSetShaderResources(0, 2, nullViews);
    return true;
}

} // namespace vcs
