#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "stratum.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

class GpuMiner {
public:
    static constexpr uint32_t MaxBatch = 65536;

    struct Device {
        std::wstring name;
        unsigned index;
    };

    struct Hit {
        uint32_t nonce;
        stratum::Hash hash;
    };

    struct ScanResult {
        stratum::Hash best{};
        std::vector<Hit> hits;
    };

    static std::vector<Device> devices() {
        auto adapters = capableAdapters();
        std::vector<Device> result;
        result.reserve(adapters.size());
        for (const auto& adapter : adapters) {
            std::wstring name = adapter.name;
            const size_t sameNameCount = static_cast<size_t>(std::count_if(
                adapters.begin(), adapters.end(), [&adapter](const Adapter& candidate) {
                    return candidate.name == adapter.name;
                }));
            if (sameNameCount > 1)
                name += L" (DXGI adapter " + std::to_wstring(adapter.index) + L")";
            result.push_back({std::move(name), adapter.index});
        }
        return result;
    }

    explicit GpuMiner(unsigned adapterIndex) {
        auto adapters = capableAdapters();
        const auto selected = std::find_if(adapters.begin(), adapters.end(),
            [adapterIndex](const Adapter& adapter) { return adapter.index == adapterIndex; });
        if (selected == adapters.end())
            throw std::runtime_error("No DirectCompute-capable hardware adapter at index " +
                                     std::to_string(adapterIndex));

        checkHr(D3D11CreateDevice(selected->adapter.Get(),
                                  D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                                  &featureLevel11, 1, D3D11_SDK_VERSION,
                                  device_.GetAddressOf(), &featureLevel_,
                                  context_.GetAddressOf()),
                "D3D11CreateDevice");
        if (featureLevel_ < D3D_FEATURE_LEVEL_11_0)
            throw std::runtime_error("Selected adapter does not support D3D feature level 11.0");

        compileShader();
        createBuffers();
        selfTest();
    }

    std::vector<stratum::Hash> hash(const std::array<uint8_t, 80>& header,
                                    uint32_t firstNonce, uint32_t count) {
        std::vector<stratum::Hash> out;
        hash(header, firstNonce, count, out);
        return out;
    }

    void hash(const std::array<uint8_t, 80>& header,
              uint32_t firstNonce, uint32_t count, std::vector<stratum::Hash>& out) {
        if (count == 0)
            throw std::invalid_argument("GPU hash batch must not be empty");
        if (count > maxBatch)
            throw std::invalid_argument("GPU hash batch exceeds 65536 candidates");
        if (count - 1 > std::numeric_limits<uint32_t>::max() - firstNonce)
            throw std::invalid_argument("GPU nonce range would wrap uint32_t");

        Constants constants{};
        Sha256d80Context hashContext{};
        initSha256d80Context(header.data(), hashContext);
        std::memcpy(constants.midstate, hashContext.midstate, sizeof(constants.midstate));
        for (size_t i = 0; i < sizeof(hashContext.tail); ++i)
            constants.tail[i / 4] |= static_cast<uint32_t>(hashContext.tail[i]) << ((i % 4) * 8);
        constants.firstNonce = firstNonce;
        constants.count = count;

        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &constants, 0, 0);
        ID3D11Buffer* constantBuffer = constants_.Get();
        context_->CSSetConstantBuffers(0, 1, &constantBuffer);
        ID3D11UnorderedAccessView* uav = outputView_.Get();
        context_->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        context_->CSSetShader(shader_.Get(), nullptr, 0);
        context_->Dispatch((count + threadsPerGroup - 1) / threadsPerGroup, 1, 1);
        context_->CSSetShader(nullptr, nullptr, 0);
        ID3D11UnorderedAccessView* nullView = nullptr;
        context_->CSSetUnorderedAccessViews(0, 1, &nullView, nullptr);
        ID3D11Buffer* nullBuffer = nullptr;
        context_->CSSetConstantBuffers(0, 1, &nullBuffer);
        D3D11_BOX resultRange{0, 0, 0, count * 32, 1, 1};
        context_->CopySubresourceRegion(readback_.Get(), 0, 0, 0, 0, output_.Get(), 0, &resultRange);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        checkHr(context_->Map(readback_.Get(), 0, D3D11_MAP_READ, 0, &mapped), "ID3D11DeviceContext::Map");
        out.resize(count);
        const auto* bytes = static_cast<const uint8_t*>(mapped.pData);
        for (uint32_t i = 0; i < count; ++i)
            std::memcpy(out[i].data(), bytes + static_cast<size_t>(i) * 32, 32);
        context_->Unmap(readback_.Get(), 0);
    }

    ScanResult scan(const std::array<uint8_t, 80>& header, uint32_t firstNonce, uint32_t count,
                    const stratum::Hash& shareTarget, const stratum::Hash& networkTarget) {
        if (count == 0 || count > maxBatch || count - 1 > std::numeric_limits<uint32_t>::max() - firstNonce)
            throw std::invalid_argument("Invalid GPU scan nonce range");
        return scanRange(header, firstNonce, count, std::max(shareTarget, networkTarget));
    }

private:
    static constexpr uint32_t maxBatch = MaxBatch;
    static constexpr uint32_t threadsPerGroup = 64;
    static constexpr uint32_t hitCapacity = 128;
    static constexpr uint32_t resultWords = 10 + hitCapacity * 9;
    static constexpr uint32_t maxGroups = (maxBatch + threadsPerGroup - 1) / threadsPerGroup;

    struct Constants {
        uint32_t midstate[8];
        uint32_t tail[4];
        uint32_t firstNonce;
        uint32_t count;
        uint32_t padding[2];
        uint32_t target[8];
    };

    struct Adapter {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        std::wstring name;
        unsigned index;
        LUID luid;
    };

    inline static const D3D_FEATURE_LEVEL featureLevel11 = D3D_FEATURE_LEVEL_11_0;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> scanShader_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> reduceShader_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> output_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> readback_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> outputView_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> scanOutput_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> scanReadback_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> scanOutputView_;
    D3D_FEATURE_LEVEL featureLevel_ = D3D_FEATURE_LEVEL_9_1;

    static std::string hresultText(HRESULT hr) {
        std::ostringstream out;
        out << "HRESULT 0x" << std::hex << std::uppercase
            << std::setw(8) << std::setfill('0') << static_cast<uint32_t>(hr);
        return out.str();
    }

    static void checkHr(HRESULT hr, const char* operation) {
        if (FAILED(hr))
            throw std::runtime_error(std::string(operation) + " failed (" + hresultText(hr) + ")");
    }

    static std::vector<Adapter> capableAdapters() {
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        checkHr(CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                  reinterpret_cast<void**>(factory.GetAddressOf())),
                "CreateDXGIFactory1");

        std::vector<Adapter> result;
        std::vector<LUID> seenLuids;
        for (UINT i = 0;; ++i) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
            HRESULT hr = factory->EnumAdapters1(i, adapter.GetAddressOf());
            if (hr == DXGI_ERROR_NOT_FOUND) break;
            checkHr(hr, "IDXGIFactory1::EnumAdapters1");

            DXGI_ADAPTER_DESC1 desc{};
            checkHr(adapter->GetDesc1(&desc), "IDXGIAdapter1::GetDesc1");
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            const auto duplicate = std::find_if(seenLuids.begin(), seenLuids.end(),
                [&desc](const LUID& luid) {
                    return luid.HighPart == desc.AdapterLuid.HighPart &&
                           luid.LowPart == desc.AdapterLuid.LowPart;
                });
            if (duplicate != seenLuids.end()) continue;

            Microsoft::WRL::ComPtr<ID3D11Device> probeDevice;
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> probeContext;
            D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_9_1;
            hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                                   &featureLevel11, 1, D3D11_SDK_VERSION,
                                   probeDevice.GetAddressOf(), &level,
                                   probeContext.GetAddressOf());
            if (SUCCEEDED(hr) && level >= D3D_FEATURE_LEVEL_11_0) {
                seenLuids.push_back(desc.AdapterLuid);
                result.push_back({adapter, desc.Description, i, desc.AdapterLuid});
            }
        }
        return result;
    }

    ScanResult scanRange(const std::array<uint8_t, 80>& header, uint32_t firstNonce, uint32_t count,
                         const stratum::Hash& target) {
        Constants constants{};
        Sha256d80Context hashContext{};
        initSha256d80Context(header.data(), hashContext);
        std::memcpy(constants.midstate, hashContext.midstate, sizeof(constants.midstate));
        for (size_t i = 0; i < sizeof(hashContext.tail); ++i)
            constants.tail[i / 4] |= static_cast<uint32_t>(hashContext.tail[i]) << ((i % 4) * 8);
        constants.firstNonce = firstNonce;
        constants.count = count;
        for (size_t i = 0; i < target.size(); ++i)
            constants.target[i / 4] |= static_cast<uint32_t>(target[i]) << (24 - (i % 4) * 8);

        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &constants, 0, 0);
        const UINT zero[4] = {};
        context_->ClearUnorderedAccessViewUint(scanOutputView_.Get(), zero);
        ID3D11Buffer* constantBuffer = constants_.Get();
        ID3D11UnorderedAccessView* output = scanOutputView_.Get();
        context_->CSSetConstantBuffers(0, 1, &constantBuffer);
        context_->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
        context_->CSSetShader(scanShader_.Get(), nullptr, 0);
        context_->Dispatch((count + threadsPerGroup - 1) / threadsPerGroup, 1, 1);
        context_->CSSetShader(reduceShader_.Get(), nullptr, 0);
        context_->Dispatch(1, 1, 1);
        context_->CSSetShader(nullptr, nullptr, 0);
        ID3D11UnorderedAccessView* nullView = nullptr;
        context_->CSSetUnorderedAccessViews(0, 1, &nullView, nullptr);
        ID3D11Buffer* nullBuffer = nullptr;
        context_->CSSetConstantBuffers(0, 1, &nullBuffer);
        D3D11_BOX range{0, 0, 0, static_cast<UINT>(resultWords * sizeof(uint32_t)), 1, 1};
        context_->CopySubresourceRegion(scanReadback_.Get(), 0, 0, 0, 0, scanOutput_.Get(), 0, &range);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        checkHr(context_->Map(scanReadback_.Get(), 0, D3D11_MAP_READ, 0, &mapped), "GPU scan readback");
        std::array<uint32_t, resultWords> words{};
        std::memcpy(words.data(), mapped.pData, words.size() * sizeof(uint32_t));
        context_->Unmap(scanReadback_.Get(), 0);

        uint32_t hitCount = words[0];
        if (hitCount > count) throw std::runtime_error("GPU scan returned an invalid candidate count");
        if (hitCount > hitCapacity) {
            uint32_t leftCount = count / 2;
            auto left = scanRange(header, firstNonce, leftCount, target);
            auto right = scanRange(header, firstNonce + leftCount, count - leftCount, target);
            left.best = std::min(left.best, right.best);
            left.hits.insert(left.hits.end(), right.hits.begin(), right.hits.end());
            return left;
        }

        ScanResult result;
        uint32_t bestNonce = words[1];
        if (bestNonce < firstNonce || static_cast<uint64_t>(bestNonce) >= static_cast<uint64_t>(firstNonce) + count)
            throw std::runtime_error("GPU scan returned a best nonce outside its batch");
        std::memcpy(result.best.data(), words.data() + 2, result.best.size());
        if (result.best != cpuReversed(header, bestNonce))
            throw std::runtime_error("GPU best hash failed CPU verification; mining stopped");
        result.hits.reserve(hitCount);
        for (uint32_t i = 0; i < hitCount; ++i) {
            size_t offset = 10 + static_cast<size_t>(i) * 9;
            Hit hit{};
            hit.nonce = words[offset];
            if (hit.nonce < firstNonce || static_cast<uint64_t>(hit.nonce) >= static_cast<uint64_t>(firstNonce) + count)
                throw std::runtime_error("GPU scan returned a candidate outside its batch");
            std::memcpy(hit.hash.data(), words.data() + offset + 1, hit.hash.size());
            result.hits.push_back(hit);
        }
        return result;
    }

    void compileShader() {
        static const char source[] = R"hlsl(
cbuffer Params : register(b0) {
    uint4 Midstate[2];
    uint4 Tail;
    uint FirstNonce;
    uint Count;
    uint Padding0;
    uint Padding1;
    uint4 Target[2];
};
RWStructuredBuffer<uint> Output : register(u0);
groupshared uint SharedHash[512];
groupshared uint SharedNonce[64];
groupshared uint SharedValid[64];
static const uint K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};
uint R(uint x, uint n) { return (x >> n) | (x << (32 - n)); }
void Compress(inout uint H[8], uint B[16]) {
    uint W[64];
    [unroll] for (uint t = 0; t < 16; ++t) W[t] = B[t];
    [unroll] for (uint t = 16; t < 64; ++t) {
        uint x = W[t - 15], y = W[t - 2];
        uint s0 = R(x,7) ^ R(x,18) ^ (x >> 3);
        uint s1 = R(y,17) ^ R(y,19) ^ (y >> 10);
        W[t] = W[t - 16] + s0 + W[t - 7] + s1;
    }
    uint a=H[0], b=H[1], c=H[2], d=H[3], e=H[4], f=H[5], g=H[6], h=H[7];
    [unroll] for (uint i = 0; i < 64; ++i) {
        uint s1 = R(e,6) ^ R(e,11) ^ R(e,25);
        uint ch = (e & f) ^ (~e & g);
        uint t1 = h + s1 + ch + K[i] + W[i];
        uint s0 = R(a,2) ^ R(a,13) ^ R(a,22);
        uint maj = (a & b) ^ (a & c) ^ (b & c);
        uint t2 = s0 + maj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    H[0]+=a; H[1]+=b; H[2]+=c; H[3]+=d;
    H[4]+=e; H[5]+=f; H[6]+=g; H[7]+=h;
}
uint Swap(uint x) { return ((x & 0x000000ff) << 24) | ((x & 0x0000ff00) << 8) | ((x & 0x00ff0000) >> 8) | ((x & 0xff000000) >> 24); }
void HashNonce(uint nonce, out uint J[8]) {
    uint H[8];
    [unroll] for (uint i = 0; i < 8; ++i) H[i] = Midstate[i >> 2][i & 3];
    uint B[16];
    B[0]=Swap(Tail[0]); B[1]=Swap(Tail[1]); B[2]=Swap(Tail[2]);
    B[3]=Swap(nonce); B[4]=0x80000000;
    [unroll] for (uint i = 5; i < 15; ++i) B[i]=0;
    B[15]=640;
    Compress(H, B);
    [unroll] for (uint i = 0; i < 16; ++i) B[i]=0;
    [unroll] for (uint i = 0; i < 8; ++i) B[i]=H[i];
    B[8]=0x80000000; B[15]=256;
    J[0]=0x6a09e667; J[1]=0xbb67ae85; J[2]=0x3c6ef372; J[3]=0xa54ff53a;
    J[4]=0x510e527f; J[5]=0x9b05688c; J[6]=0x1f83d9ab; J[7]=0x5be0cd19;
    Compress(J, B);
}
[numthreads(64,1,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= Count) return;
    uint J[8];
    HashNonce(FirstNonce + id.x, J);
    uint base = id.x * 8;
    [unroll] for (uint i = 0; i < 8; ++i) Output[base + i] = J[7 - i];
}
bool AtOrBelowTarget(uint J[8]) {
    [unroll] for (uint i = 0; i < 8; ++i) {
        uint word = Swap(J[7 - i]);
        uint limit = Target[i >> 2][i & 3];
        if (word < limit) return true;
        if (word > limit) return false;
    }
    return true;
}
bool SharedLess(uint a, uint b) {
    [unroll] for (uint i = 0; i < 8; ++i) {
        uint x = Swap(SharedHash[a * 8 + i]);
        uint y = Swap(SharedHash[b * 8 + i]);
        if (x < y) return true;
        if (x > y) return false;
    }
    return false;
}
void ReduceShared(uint lane) {
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint step = 32; step > 0; step >>= 1) {
        if (lane < step) {
            uint other = lane + step;
            if (SharedValid[other] != 0) {
                bool take = SharedValid[lane] == 0;
                if (!take) take = SharedLess(other, lane);
                if (take) {
                    [unroll] for (uint i = 0; i < 8; ++i)
                        SharedHash[lane * 8 + i] = SharedHash[other * 8 + i];
                    SharedNonce[lane] = SharedNonce[other];
                    SharedValid[lane] = 1;
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }
}
[numthreads(64,1,1)]
void scan(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    bool valid = id.x < Count;
    SharedValid[lane] = valid ? 1 : 0;
    if (valid) {
        uint J[8];
        uint nonce = FirstNonce + id.x;
        HashNonce(nonce, J);
        SharedNonce[lane] = nonce;
        [unroll] for (uint i = 0; i < 8; ++i) SharedHash[lane * 8 + i] = J[7 - i];
        if (AtOrBelowTarget(J)) {
            uint slot;
            InterlockedAdd(Output[0], 1, slot);
            if (slot < 128) {
                uint offset = 10 + slot * 9;
                Output[offset] = nonce;
                [unroll] for (uint i = 0; i < 8; ++i) Output[offset + 1 + i] = J[7 - i];
            }
        }
    }
    ReduceShared(lane);
    if (lane == 0) {
        uint offset = 10 + 128 * 9 + group.x * 9;
        Output[offset] = SharedNonce[0];
        [unroll] for (uint i = 0; i < 8; ++i) Output[offset + 1 + i] = SharedHash[i];
    }
}
[numthreads(64,1,1)]
void reduce(uint lane : SV_GroupIndex) {
    SharedValid[lane] = 0;
    uint groups = (Count + 63) / 64;
    for (uint group = lane; group < groups; group += 64) {
        uint offset = 10 + 128 * 9 + group * 9;
        uint candidate[8];
        [unroll] for (uint i = 0; i < 8; ++i) candidate[i] = Output[offset + 1 + i];
        bool smaller = SharedValid[lane] == 0;
        if (!smaller) {
            [unroll] for (uint i = 0; i < 8; ++i) {
                uint x = Swap(candidate[i]);
                uint y = Swap(SharedHash[lane * 8 + i]);
                if (x < y) { smaller = true; break; }
                if (x > y) break;
            }
        }
        if (smaller) {
            SharedNonce[lane] = Output[offset];
            [unroll] for (uint i = 0; i < 8; ++i) SharedHash[lane * 8 + i] = candidate[i];
            SharedValid[lane] = 1;
        }
    }
    ReduceShared(lane);
    if (lane == 0) {
        Output[1] = SharedNonce[0];
        [unroll] for (uint i = 0; i < 8; ++i) Output[2 + i] = SharedHash[i];
    }
}
)hlsl";
        auto compile = [&](const char* entry, Microsoft::WRL::ComPtr<ID3D11ComputeShader>& shader) {
            Microsoft::WRL::ComPtr<ID3DBlob> bytecode;
            Microsoft::WRL::ComPtr<ID3DBlob> diagnostics;
            HRESULT hr = D3DCompile(source, sizeof(source) - 1, "gpu_miner.hlsl", nullptr, nullptr,
                                    entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                    bytecode.GetAddressOf(), diagnostics.GetAddressOf());
            if (FAILED(hr)) {
                std::string message = std::string("D3DCompile(") + entry + ") failed (" + hresultText(hr) + ")";
                if (diagnostics && diagnostics->GetBufferPointer())
                    message += ": " + std::string(static_cast<const char*>(diagnostics->GetBufferPointer()),
                                                   diagnostics->GetBufferSize());
                throw std::runtime_error(message);
            }
            checkHr(device_->CreateComputeShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(),
                                                 nullptr, shader.GetAddressOf()),
                    "ID3D11Device::CreateComputeShader");
        };
        compile("main", shader_);
        compile("scan", scanShader_);
        compile("reduce", reduceShader_);
    }

    void createBuffers() {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(Constants);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        checkHr(device_->CreateBuffer(&desc, nullptr, constants_.GetAddressOf()),
                "CreateBuffer(constants)");

        desc = {};
        desc.ByteWidth = maxBatch * 32;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = sizeof(uint32_t);
        checkHr(device_->CreateBuffer(&desc, nullptr, output_.GetAddressOf()),
                "CreateBuffer(output)");

        D3D11_UNORDERED_ACCESS_VIEW_DESC viewDesc{};
        viewDesc.Format = DXGI_FORMAT_UNKNOWN;
        viewDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        viewDesc.Buffer.NumElements = maxBatch * 8;
        checkHr(device_->CreateUnorderedAccessView(output_.Get(), &viewDesc,
                                                   outputView_.GetAddressOf()),
                "CreateUnorderedAccessView(output)");

        desc = {};
        desc.ByteWidth = maxBatch * 32;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        checkHr(device_->CreateBuffer(&desc, nullptr, readback_.GetAddressOf()),
                "CreateBuffer(readback)");

        desc = {};
        desc.ByteWidth = (resultWords + maxGroups * 9) * sizeof(uint32_t);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = sizeof(uint32_t);
        checkHr(device_->CreateBuffer(&desc, nullptr, scanOutput_.GetAddressOf()),
                "CreateBuffer(scan output)");
        viewDesc.Buffer.NumElements = resultWords + maxGroups * 9;
        checkHr(device_->CreateUnorderedAccessView(scanOutput_.Get(), &viewDesc,
                                                   scanOutputView_.GetAddressOf()),
                "CreateUnorderedAccessView(scan output)");
        desc = {};
        desc.ByteWidth = resultWords * sizeof(uint32_t);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        checkHr(device_->CreateBuffer(&desc, nullptr, scanReadback_.GetAddressOf()),
                "CreateBuffer(scan readback)");
    }

    static stratum::Hash cpuReversed(const std::array<uint8_t, 80>& header, uint32_t nonce) {
        auto candidate = header;
        candidate[76] = static_cast<uint8_t>(nonce);
        candidate[77] = static_cast<uint8_t>(nonce >> 8);
        candidate[78] = static_cast<uint8_t>(nonce >> 16);
        candidate[79] = static_cast<uint8_t>(nonce >> 24);
        auto digest = stratum::doubleHash(candidate.data(), candidate.size());
        std::reverse(digest.begin(), digest.end());
        return digest;
    }

    static uint8_t hexNibble(char c) {
        if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
        return static_cast<uint8_t>(c - 'a' + 10);
    }

    static std::array<uint8_t, 80> genesisHeader() {
        static const char hex[] =
            "010000000000000000000000000000000000000000000000000000000000000000000000"
            "3ba3edfd7a7b12b27ac72c3e67768f617fc81bc3888a51323a9fb8aa4b1e5e4a"
            "29ab5f49ffff001d1dac2b7c";
        std::array<uint8_t, 80> header{};
        for (size_t i = 0; i < header.size(); ++i)
            header[i] = static_cast<uint8_t>((hexNibble(hex[2 * i]) << 4) | hexNibble(hex[2 * i + 1]));
        return header;
    }

    void selfTest() {
        const auto genesis = genesisHeader();
        const auto genesisResult = hash(genesis, 2083236893U, 1);
        static const uint8_t expected[32] = {
            0x00,0x00,0x00,0x00,0x00,0x19,0xd6,0x68,0x9c,0x08,0x5a,0xe1,0x65,0x83,0x1e,0x93,
            0x4f,0xf7,0x63,0xae,0x46,0xa2,0xa6,0xc1,0x72,0xb3,0xf1,0xb6,0x0a,0x8c,0xe2,0x6f
        };
        if (!std::equal(genesisResult[0].begin(), genesisResult[0].end(), expected)) {
            std::ostringstream message;
            message << "DirectCompute SHA256d genesis self-test failed; GPU returned ";
            for (uint8_t byte : genesisResult[0])
                message << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
            throw std::runtime_error(message.str());
        }

        std::array<uint8_t, 80> diverse{};
        uint32_t state = 0x6d2b79f5U;
        for (size_t i = 0; i < diverse.size(); ++i) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            diverse[i] = static_cast<uint8_t>(state >> 11);
        }
        const uint32_t start = 0x10203040U;
        const auto results = hash(diverse, start, 7);
        for (uint32_t i = 0; i < 7; ++i)
            if (results[i] != cpuReversed(diverse, start + i))
                throw std::runtime_error("DirectCompute SHA256d diverse-vector self-test failed");

        stratum::Hash target{};
        std::copy(std::begin(expected), std::end(expected), target.begin());
        const auto genesisScan = scan(genesis, 2083236893U, 1, target, target);
        if (genesisScan.best != target || genesisScan.hits.size() != 1 ||
            genesisScan.hits[0].nonce != 2083236893U || genesisScan.hits[0].hash != target)
            throw std::runtime_error("DirectCompute filtered genesis self-test failed");
        target.fill(0xff);
        const auto diverseScan = scan(diverse, start, 7, target, target);
        if (diverseScan.hits.size() != results.size())
            throw std::runtime_error("DirectCompute filtered candidate self-test failed");
        stratum::Hash best = results[0];
        std::array<bool, 7> seen{};
        for (const auto& hit : diverseScan.hits) {
            if (hit.nonce < start || hit.nonce >= start + results.size() ||
                hit.hash != results[hit.nonce - start])
                throw std::runtime_error("DirectCompute filtered candidate self-test failed");
            if (seen[hit.nonce - start])
                throw std::runtime_error("DirectCompute returned a duplicate candidate");
            seen[hit.nonce - start] = true;
            best = std::min(best, hit.hash);
        }
        if (diverseScan.best != best)
            throw std::runtime_error("DirectCompute filtered best-hash self-test failed");
    }
};
