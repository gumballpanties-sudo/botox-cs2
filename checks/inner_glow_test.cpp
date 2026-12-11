// Built by inner_glow_test.py with the production shaders.
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "shaders.h"

using Microsoft::WRL::ComPtr;
constexpr UINT width = 64, height = 40;
using pixel = std::array<float, 4>;
using pixels = std::array<pixel, width * height>;

void check(bool pass, const char* message) {
    if (!pass) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

ComPtr<ID3DBlob> compile(const std::string& code, const char* profile) {
    ComPtr<ID3DBlob> blob, errors;
    HRESULT hr = D3DCompile(code.data(), code.size(), nullptr, nullptr, nullptr, "main", profile,
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &errors);
    check(SUCCEEDED(hr), errors ? static_cast<char*>(errors->GetBufferPointer()) : "compile failed");
    return blob;
}

int main() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                      D3D11_SDK_VERSION, &device, nullptr, &ctx)), "WARP device");

    pixels mask{};
    for (UINT y = 8; y < 32; ++y) {
        for (UINT x = 4; x < 36; ++x) mask[y * width + x][0] = 1;
        for (UINT x = 49; x < 57; ++x) mask[y * width + x][1] = 1;
    }
    mask[36 * width + 60][0] = 1;
    mask[13 * width + 27][0] = 0; // concave edge inside the wide shape
    for (auto& sample : mask) sample[3] = sample[0] + sample[1];
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{mask.data(), width * sizeof(pixel), 0};
    ComPtr<ID3D11Texture2D> texture[4], staging;
    ComPtr<ID3D11ShaderResourceView> source[4];
    ComPtr<ID3D11RenderTargetView> target[4];
    for (int i = 0; i < 4; ++i) {
        check(SUCCEEDED(device->CreateTexture2D(&desc, i == 0 ? &data : nullptr, &texture[i])), "texture");
        check(SUCCEEDED(device->CreateShaderResourceView(texture[i].Get(), nullptr, &source[i])), "source");
        check(SUCCEEDED(device->CreateRenderTargetView(texture[i].Get(), nullptr, &target[i])), "target");
    }
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "readback texture");

    auto vertex = compile(k_vertex, "vs_5_0");
    ComPtr<ID3D11VertexShader> vs;
    check(SUCCEEDED(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vs)), "vertex shader");
    ctx->VSSetShader(vs.Get(), nullptr, 0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    ctx->RSSetViewports(1, &viewport);
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    ComPtr<ID3D11SamplerState> linear;
    check(SUCCEEDED(device->CreateSamplerState(&sampler, &linear)), "sampler");
    ctx->PSSetSamplers(0, 1, linear.GetAddressOf());

    pixel constants[32]{};
    constants[0] = {1.f / width, 1.f / height, 0, 0};
    constants[1] = {0, 0, 1, 1};
    constants[7] = {1, 0, 6, 1};
    constants[10] = {1, 0, 0, 0.8f};
    constants[11] = {0, 0, 1, 0.6f};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(constants);
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    data = {constants, 0, 0};
    ComPtr<ID3D11Buffer> buffer;
    check(SUCCEEDED(device->CreateBuffer(&cb, &data, &buffer)), "constants");
    ctx->PSSetConstantBuffers(0, 1, buffer.GetAddressOf());

    auto read = [&](int index, UINT x, UINT y) {
        ctx->CopyResource(staging.Get(), texture[index].Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "readback");
        auto row = static_cast<const char*>(mapped.pData) + y * mapped.RowPitch;
        pixel value = reinterpret_cast<const pixel*>(row)[x];
        ctx->Unmap(staging.Get(), 0);
        return value;
    };
    auto render = [&] {
        const char* passes[]{k_erode_shader, k_blur_shader, k_inner_shader};
        for (int i = 0; i < 3; ++i) {
            auto bytecode = compile(std::string(k_prelude) + passes[i], "ps_5_0");
            ComPtr<ID3D11PixelShader> ps;
            check(SUCCEEDED(device->CreatePixelShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(), nullptr, &ps)), "pixel shader");
            ctx->PSSetShader(ps.Get(), nullptr, 0);
            ctx->OMSetRenderTargets(1, target[i + 1].GetAddressOf(), nullptr);
            ID3D11ShaderResourceView* inputs[]{source[i].Get(), source[0].Get()};
            ctx->PSSetShaderResources(0, 2, inputs);
            ctx->Draw(3, 0);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        }
    };
    render();

    auto seed = [&](UINT x, UINT y) { return read(1, x, y)[0]; };
    float left = seed(4, 20), top = seed(20, 8);
    check(top < .25f && std::abs(left - top) < .001f, "equal erosion at side and top");
    check(std::abs(top - seed(20, 31)) < .001f, "equal erosion at feet");
    check(seed(20, 9) > top && seed(20, 9) < seed(20, 12), "soft inward edge");
    check(seed(26, 14) < .5f && seed(27, 13) == 0, "diagonal erosion at concave edge");
    check(seed(20, 20) == 1 && seed(41, 20) == 0, "solid center and open gap");
    check(seed(60, 36) > 0 && seed(60, 36) < .25f, "faint single-pixel limb");
    auto center = read(3, 20, 20), other = read(3, 52, 20);
    check(center[0] > .99f && center[2] == 0 && std::abs(center[3] - .8f) < .001f, "center tint or alpha");
    check(other[2] > .99f && other[0] == 0 && other[3] > .4f && other[3] <= .601f, "second tint or alpha");
    check(read(3, 6, 20)[3] > 0 && read(3, 6, 20)[3] < read(3, 8, 20)[3], "horizontal feather");
    check(read(3, 20, 6)[3] > 0 && read(3, 20, 6)[3] < read(3, 20, 8)[3], "vertical feather");
    check(read(3, 41, 20)[3] < 1.f / 255 && read(3, 42, 20)[3] == 0, "clear gap beyond blur reach");
    constants[6] = {1, 0.3125f, 0, 0};
    ctx->UpdateSubresource(buffer.Get(), 0, nullptr, constants, 0, 0);
    render();
    check(read(3, 19, 20)[0] > .99f && read(3, 20, 20)[2] > .99f, "preview split tint");
    check(std::abs(read(3, 14, 20)[3] - center[3]) < .001f, "preview opacity");
    check(read(3, 42, 20)[3] == 0 && std::abs(seed(20, 8) - top) < .001f, "preview alpha mask");
    constants[7][0] = 1.5f;
    ctx->UpdateSubresource(buffer.Get(), 0, nullptr, constants, 0, 0);
    render();
    float bright = read(3, 14, 20)[3];
    check(bright > center[3] && bright < .99f, "default intensity must keep model detail visible");
    std::puts("WARP passed: round erosion, concave edge, thin limb, two-axis blur, tint, opacity, preview split");
}
