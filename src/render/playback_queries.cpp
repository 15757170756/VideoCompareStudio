#include "render/playback_profile.h"

namespace vcs::profile {

void Queries::poll(ID3D11DeviceContext* context)
{
    if (!pending_) return;
    auto& item = ring_[head_];
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
    UINT64 begin = 0, copy = 0, end = 0;
    HRESULT hr = S_OK;
    auto read = [&](ID3D11Query* query, auto& value) {
        if (hr == S_OK) hr = context->GetData(query, &value, sizeof(value), D3D11_ASYNC_GETDATA_DONOTFLUSH);
    };
    read(item.clock.Get(), clock);
    read(item.first.Get(), begin);
    if (item.copied) read(item.split.Get(), copy);
    else copy = begin;
    read(item.last.Get(), end);
    if (hr == S_FALSE) return; // One attempt, no flush and no spinning.
    if (hr == S_OK && !clock.Disjoint && clock.Frequency && begin <= copy && copy <= end) {
        const double ns = 1.e9 / clock.Frequency;
        if (item.copied) record(copyGpu, item.slot, Tick((copy-begin)*ns));
        record(item.metric, item.slot, Tick((end-copy)*ns));
    } else {
        count(gpuInvalid, item.slot);
    }
    head_ = (head_+1) % ring_.size();
    --pending_;
}

void Queries::begin(ID3D11DeviceContext* context, Metric metric, int slot)
{
    if (!enabled || unsigned(slot)>global || unavailable_) return;
    static const bool gpu = qgetenv("VCS_PROFILE_GPU") != "0";
    if (!gpu) return;
    // Keep sampling independent per decoder and per presentation stream.
    auto& serial = serial_[slot + (metric == hdrGpu ? 0 : global+1)];
    poll(context);
    if (serial++ % 16 != unsigned(slot)) return;
    if (pending_ == ring_.size()) {
        count(gpuSkipped, slot);
        return;
    }
    auto& item = ring_[(head_+pending_) % ring_.size()];
    if (!item.clock) {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        D3D11_QUERY_DESC stamp{D3D11_QUERY_TIMESTAMP,0}, clock{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        if (FAILED(device->CreateQuery(&clock, &item.clock)) ||
            FAILED(device->CreateQuery(&stamp, &item.first)) ||
            FAILED(device->CreateQuery(&stamp, &item.split)) ||
            FAILED(device->CreateQuery(&stamp, &item.last))) {
            unavailable_ = true;
            count(gpuInvalid, slot);
            return;
        }
    }
    item.metric = metric;
    item.slot = slot;
    item.copied = false;
    context->Begin(item.clock.Get());
    context->End(item.first.Get());
    active_ = &item;
}

void Queries::copied(ID3D11DeviceContext* context)
{
    if (!active_) return;
    context->End(active_->split.Get());
    active_->copied = true;
}

void Queries::end(ID3D11DeviceContext* context)
{
    if (!active_) return;
    context->End(active_->last.Get());
    context->End(active_->clock.Get());
    active_ = nullptr;
    ++pending_;
}
} // namespace vcs::profile
