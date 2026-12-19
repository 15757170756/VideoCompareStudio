#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <QString>

namespace vcs::profile {

// Set up once before decoder threads start. Shutdown follows all device users.
constexpr int global = 8;
extern thread_local int worker;
enum Metric {
    decodeWait, decodeHold, hdrWait, hdrHold, tileWait, tileHold, gridRetryDelay, gridHold,
    releaseHold, poolAcquire, bridgeInit, copyCpu, hdrCpu, gridCpu, tileCpu, hudCpu, controlsCpu,
    copyGpu, hdrGpu, gridGpu, tileGpu, presentCpu, uiGap, uiTick, ptsGap, queueWait,
    firstCount, hwFrames = firstCount, swFrames, transferAttempts, mapped, rpu, fallback,
    copyCommands, targetAlloc, queueDrops, mappedDrops, taken, presented, synthesized,
    gridRetries, gridOk, tileOk, presentBusy, presentError, gpuInvalid, gpuSkipped,
    hudDraw, directP010, processor, gridRequests, gridClaims, workerYields, vividUsed, gridDeferred, pacingFallback, metricCount
};
using Tick = std::int64_t;
inline bool enabled = false;
Tick now();
inline Tick start() { return enabled ? now() : 0; }
void record(Metric metric, int slot, Tick value);
inline void count(Metric metric, int slot = worker) {
    if (enabled) record(metric, slot, 1);
}
inline void elapsed(Metric metric, Tick began, int slot = worker) {
    if (began) record(metric, slot, now() - began);
}
struct Timer {
    Metric metric;
    int slot = worker;
    Tick began = start();
    ~Timer() { elapsed(metric, began, slot); }
};
void surface(int slot, const D3D11_TEXTURE2D_DESC& desc);
void dimensions(int slot, UINT w, UINT h, bool target);
void accepted(int slot, Tick pts, bool synthetic);
void presentResult(HRESULT hr, bool grid, Tick began, int slot = global);
void uiHeartbeat();
void setOwner(Metric metric, int slot);
void clearOwner();
struct Owner {
    Owner(Metric metric, int slot) { if (enabled) setOwner(metric, slot); }
    bool active = enabled;
    void finish() { if (active) clearOwner(); active = false; }
    ~Owner() { finish(); }
};
struct Session {
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session();
    ~Session();
};
void adapter(const wchar_t* name, UINT vendor, UINT device);

// All calls are serialized by D3D11Context's existing immediate-context lock.
// Results contain only scalar timestamps, never a reference to a video surface.
class Queries {
public:
    void begin(ID3D11DeviceContext* context, Metric metric, int slot);
    void copied(ID3D11DeviceContext* context);
    void end(ID3D11DeviceContext* context);
private:
    struct Sample {
        Microsoft::WRL::ComPtr<ID3D11Query> clock, first, split, last;
        Metric metric{};
        int slot = global;
        bool copied = false;
    };
    void poll(ID3D11DeviceContext* context);
    std::array<Sample, 16> ring_{};
    std::array<unsigned, 2 * (global + 1)> serial_{};
    unsigned head_ = 0, pending_ = 0;
    Sample* active_ = nullptr;
    bool unavailable_ = false;
};

} // namespace vcs::profile
