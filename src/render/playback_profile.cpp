#include "render/playback_profile.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <thread>

namespace vcs::profile {
thread_local int worker = global;
using namespace std::chrono;
Tick now() { return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count(); }

namespace {
constexpr auto names = std::to_array<const char*>({
    "decodeWait","decodeHold","hdrWait","hdrHold","tileWait","tileHold","gridRetryDelay","gridHold",
    "releaseHold","poolAcquire","bridgeInit","copyCpu","hdrCpu","gridCpu","tileCpu","hudCpu","controlsCpu",
    "copyGpu","hdrGpu","gridGpu","tileGpu","presentCpu","uiGap","uiTick","ptsGap","queueWait",
    "hwFrames","swFrames","transferAttempts","mapped","rpu","fallback","copyCommands","targetAlloc",
    "queueDrops","mappedDrops","taken","presented","synthesized","gridRetries","gridOk","tileOk",
    "presentBusy","presentError","gpuInvalid","gpuSkipped","hudDraw","directP010","processor",
    "gridRequests","gridClaims","workerYields","vividUsed","gridDeferred","pacingFallback"
});
static_assert(names.size() == metricCount);
using Counter = std::atomic<Tick>;
constexpr auto relaxed = std::memory_order_relaxed;

// 16 buckets per octave. Quantiles report upper bounds, maximum is unrounded.
struct Histogram {
    std::array<Counter, 576> bins{};
    Counter total{}, maximum{};
    void add(Tick ns) {
        const auto shift = std::max(0, int(std::bit_width(uint64_t(ns))) - 5);
        const auto index = std::min<size_t>(bins.size()-1, shift*16 + (ns >> shift));
        bins[index].fetch_add(1, relaxed);
        total.fetch_add(ns, relaxed);
        auto old = maximum.load(relaxed);
        while (old < ns && !maximum.compare_exchange_weak(old, ns, relaxed)) {}
    }
    QJsonObject snapshot() const {
        const auto maxNs = maximum.load(relaxed);
        if (!maxNs) return {};
        std::array<Tick, 576> values{};
        Tick n = 0;
        for (size_t i = 0; i < bins.size(); ++i) n += values[i] = bins[i].load(relaxed);
        if (!n) return {};
        auto percentile = [&](int percent) {
            Tick accumulated = 0;
            for (int i = 0; i < int(values.size()); ++i) {
                accumulated += values[i];
                if (accumulated * 100 >= n * percent) {
                    const auto shift = std::max(0, i/16 - 1);
                    const Tick upper = (Tick(i - shift*16 + 1) << shift) - 1;
                    return std::min(maxNs, upper) / 1000.;
                }
            }
            return maxNs / 1000.;
        };
        return {{"n", n}, {"mean", total.load(relaxed) / (1000.*n)}, {"max", maxNs/1000.},
                {"p50", percentile(50)}, {"p95", percentile(95)}, {"p99", percentile(99)}};
    }
};
struct Stats {
    std::array<Histogram, firstCount> durations{};
    std::array<Counter, metricCount-firstCount> counts{};
    Counter flags{}, format{}, slices{}, source{}, target{}, viewport{};
    QJsonObject snapshot(double seconds) const {
        QJsonObject obj;
        for (int i = 0; i < firstCount; ++i) {
            auto h = durations[i].snapshot();
            if (!h.isEmpty()) obj.insert(names[i], h);
        }
        for (int i = firstCount; i < metricCount; ++i) {
            const auto value = counts[i-firstCount].load(relaxed);
            if (value) obj.insert(names[i], value);
        }
        if (obj.isEmpty()) return obj;
        if (source.load(relaxed)) {
            obj.insert("bindFlags", flags.load(relaxed));
            obj.insert("format", format.load(relaxed));
            obj.insert("slices", slices.load(relaxed));
        }
        auto size = [&](const char* key, Tick packed) {
            if (packed) obj.insert(key, QStringLiteral("%1x%2").arg(packed >> 32).arg(packed & 0xffffffff));
        };
        size("pool", source.load(relaxed));
        size("target", target.load(relaxed));
        size("viewport", viewport.load(relaxed));
        const double dropped = obj.value("queueDrops").toDouble();
        const double consumed = obj.value("taken").toDouble() + dropped;
        if (consumed) obj.insert("queueDropPct", 100.*dropped/consumed);
        if (seconds > 0) obj.insert("fps", obj.value("presented").toDouble()/seconds);
        return obj;
    }
};
constexpr Tick warmup = 3000000000LL;
struct Report {
    Tick origin = now();
    std::array<Stats, global+1> cold{}, steady{};
    std::array<Tick, global> lastPts{}, lastChange{}; // GUI only
    Counter heartbeat{}, owner{};
    QString fileName;
    QJsonObject device;
    std::mutex mutex;
    std::condition_variable wake;
    bool quitting = false;
    std::thread writer;
    auto& phase(Tick time) { return time-origin < warmup ? cold : steady; }
    void writeLoop() {
        QFile file(fileName);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) return;
        for (;;) {
            std::unique_lock lock(mutex);
            const bool done = wake.wait_for(lock, seconds(2), [this] { return quitting; });
            QJsonObject obj = device;
            lock.unlock();
            const Tick current = now();
            const Tick age = current-origin;
            const auto beat = heartbeat.load(relaxed);
            if (beat) obj.insert("uiAgeMs", (current-beat)/1.e6);
            const auto held = owner.load(relaxed);
            if (held) {
                obj.insert("lockOwner", names[(held >> 4) & 255]);
                if ((held & 15) < global) obj.insert("ownerSlot", (held & 15)+1);
                obj.insert("heldMs", std::max<Tick>(0, age/1000-(held >> 12))/1000.);
            }
            auto read = [&](const auto& rows, Tick duration) {
                QJsonObject phaseData{{"seconds", duration/1.e9}};
                for (int i=0; i<=global; ++i) {
                    auto row = rows[i].snapshot(duration/1.e9);
                    if (!row.isEmpty()) phaseData.insert(i == global ? QStringLiteral("all") : QString::number(i+1), row);
                }
                return phaseData;
            };
            obj.insert("cold", read(cold, std::min(age, warmup)));
            if (age > warmup) obj.insert("steady", read(steady, age-warmup));
            obj.insert("final", done);
            file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
            file.flush();
            if (done) return;
        }
    }
};
std::unique_ptr<Report> report;
Tick pack(UINT w, UINT h) { return (Tick(w)<<32) | h; }
}

Session::Session() {
    const auto dir = qEnvironmentVariable("VCS_PROFILE_DIR");
    if (dir.isEmpty() || !QDir().mkpath(dir)) return;
    report = std::make_unique<Report>();
    report->fileName = QDir(dir).filePath(QStringLiteral("gpu-%1.jsonl").arg(QCoreApplication::applicationPid()));
    enabled = true;
    report->writer = std::thread([] { report->writeLoop(); });
}
Session::~Session() {
    if (!enabled) return;
    enabled = false;
    { std::lock_guard lock(report->mutex); report->quitting = true; }
    report->wake.notify_one();
    report->writer.join();
    report.reset();
}
void adapter(const wchar_t* name, UINT vendor, UINT device) {
    if (!enabled) return;
    std::lock_guard lock(report->mutex);
    report->device = {{"adapter", QString::fromWCharArray(name)}, {"vendor", int(vendor)}, {"device", int(device)}};
}
void record(Metric metric, int slot, Tick value) {
    if (!enabled || slot < 0 || slot > global) return;
    auto& stats = report->phase(now())[slot];
    if (metric < firstCount) stats.durations[metric].add(std::max<Tick>(1, value));
    else stats.counts[metric-firstCount].fetch_add(value, relaxed);
}
void surface(int slot, const D3D11_TEXTURE2D_DESC& desc) {
    if (!enabled || unsigned(slot) >= global) return;
    auto& row = report->phase(now())[slot];
    row.flags.store(desc.BindFlags, relaxed);
    row.format.store(desc.Format, relaxed);
    row.slices.store(desc.ArraySize, relaxed);
    row.source.store(pack(desc.Width, desc.Height), relaxed);
}
void dimensions(int slot, UINT w, UINT h, bool target) {
    if (!enabled || unsigned(slot) > global) return;
    auto& row = report->phase(now())[slot];
    (target ? row.target : row.viewport).store(pack(w,h), relaxed);
}
void accepted(int slot, Tick pts, bool synthetic) {
    if (!enabled || unsigned(slot) >= global) return;
    if (synthetic) { count(synthesized, slot); return; }
    auto& last = report->lastChange[slot];
    if (last && report->lastPts[slot] == pts) return;
    elapsed(ptsGap, last, slot);
    last = now();
    report->lastPts[slot] = pts;
    count(presented, slot);
}
void presentResult(HRESULT hr, bool grid, Tick began, int slot) {
    if (!enabled) return;
    elapsed(presentCpu, began, slot);
    count(hr == S_OK ? (grid ? gridOk : tileOk) :
        hr == DXGI_ERROR_WAS_STILL_DRAWING ? presentBusy : presentError, slot);
}
// One packed atomic snapshot so a stuck UI cannot prevent a progress report.
// Keep the outermost owner if FFmpeg re-enters from an existing critical section.
thread_local unsigned ownerDepth = 0;
void setOwner(Metric metric, int slot) {
    if (ownerDepth++ == 0)
        report->owner.store((((now()-report->origin)/1000) << 12) | (int(metric)<<4) | (slot & 15), relaxed);
}
void clearOwner() {
    if (--ownerDepth == 0) report->owner.store(0, relaxed);
}
void uiHeartbeat() {
    if (!enabled) return;
    elapsed(uiGap, report->heartbeat.exchange(now(), relaxed));
}
} // namespace vcs::profile
