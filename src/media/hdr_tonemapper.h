#pragma once

#include "hdr/metadata/hdr_metadata.h"
#include "hdr/pipeline/hdr_processing_policy.h"

#include <QString>

#include <deque>
#include <vector>

struct AVFrame;
struct AVFilterGraph;
struct AVFilterContext;

namespace vcs {

// Describes one decoded HDR source format. Colour fields use the FFmpeg
// AVColor* enums so this module stays close to the decoder boundary.
struct HdrSourceFormat {
    int width = 0;
    int height = 0;
    int pixelFormat = -1;   // AVPixelFormat of the decoded (system memory) frame
    int colorSpace = -1;    // AVColorSpace
    int colorPrimaries = -1;
    int colorTransfer = -1;
    int colorRange = -1;
    int chromaLocation = -1;  // AVChromaLocation; -1 leaves it unspecified
    int timeBaseNum = 0;    // stream time base: preserved through the graph
    int timeBaseDen = 1;

    bool isValid() const
    {
        return width > 0 && height > 0 && pixelFormat >= 0 && timeBaseDen > 0;
    }
};

// Wraps a small FFmpeg filter graph: buffer -> libplacebo -> buffersink.
//
// The graph converts an HDR (PQ / HLG, including a Dolby Vision Profile 8 HLG
// base layer) decoded frame to an SDR BT.709 BGRA frame using libplacebo's
// BT.2390 tone mapping by default. FFmpeg/libplacebo applies decoder-provided
// Dolby Vision metadata unless the fixed SDR comparison policy disables it.
//
// One instance belongs to exactly one decoder session and is only touched from
// that session's worker thread. Frame PTS are carried by the filter graph, so
// every output frame is stamped with the PTS of its input frame; a buffering
// filter (outputs lagging inputs) is handled by the caller draining at EOS.
class HdrToneMapper {
public:
    HdrToneMapper();
    ~HdrToneMapper();

    HdrToneMapper(const HdrToneMapper&) = delete;
    HdrToneMapper& operator=(const HdrToneMapper&) = delete;

    // PQ (SMPTE ST 2084) and HLG (ARIB STD-B67) are the transfers that need a
    // display-referred SDR tone map. SDR BT.709 / BT.601 must not use this.
    static bool isHdrTransfer(int colorTransfer);

    bool configure(const HdrSourceFormat& format, QString& error);
    bool isConfigured() const;
    bool matches(const HdrSourceFormat& format) const;

    // Output target: SDR BT.709 8-bit BGRA (preview) or HDR10 PQ BT.2020
    // 10-bit (X2RGB10LE). Changing it releases the graph.
    enum class OutputTarget { SdrBt709 = 0, Hdr10Pq = 1 };
    void setOutputTarget(OutputTarget target);

    // Selects the libplacebo tone-mapping function (bt.2390, bt.2446a, hable,
    // mobius, auto). Changing it releases the graph; the next process() rebuilds
    // it from the retained format.
    void setTonemapping(const QString& tonemapping, float gamma = 1.0f);
    void setFixedSdr(bool fixed);

    struct FrameRecord {
        HdrFrameMetadata source;
        VcsHdrDecision decision{};
    };

    // Sends one decoded frame through the graph and collects everything the
    // filter emits. `outputs` receives caller-owned frames (av_frame_free).
    // An empty output list is not an error: libplacebo is frame-synchronous in
    // practice, but a buffering filter is still drained correctly at EOS.
    bool process(const AVFrame* input, std::vector<AVFrame*>& outputs, QString& error,
                 std::vector<FrameRecord>* records = nullptr, VcsHdrDecision decision = {});

    // Signals end-of-stream, drains remaining frames, then releases the graph.
    // The next process() call rebuilds the graph from the retained format.
    bool flush(std::vector<AVFrame*>& outputs, QString& error, std::vector<FrameRecord>* records = nullptr);

    // Prepares for a decoder seek. libplacebo's frame queue assumes increasing
    // timestamps, so a backward seek requires a fresh graph; a forward seek just
    // forgets inputs that are still in flight.
    void prepareForSeek(qint64 targetPts);

    // Releases the graph and forgets the configured format.
    void reset();

    QString failureReason() const { return failureReason_; }
    qint64 discardedOutputCount() const { return discardedOutputCount_; }

private:
    bool buildGraph(QString& error);
    bool drain(std::vector<AVFrame*>& outputs, QString& error);
    void retainMatchedOutputs(std::vector<AVFrame*>& outputs, std::vector<FrameRecord>* records);
    void destroyGraph();

    HdrSourceFormat format_;
    QString tonemapping_ = QStringLiteral("bt.2390");
    float gamma_ = 1.0f;
    OutputTarget outputTarget_ = OutputTarget::SdrBt709;
    bool hasFormat_ = false;
    AVFilterGraph* graph_ = nullptr;
    AVFilterContext* source_ = nullptr;
    AVFilterContext* sink_ = nullptr;
    // PTS of frames added to the graph whose output has not been claimed yet.
    // libplacebo completes on the GPU asynchronously, so output lags input.
    struct PendingInput {
        qint64 pts;
        FrameRecord record;
    };
    std::deque<PendingInput> pendingInputs_;
    bool fixedSdr_ = false;
    qint64 lastInputPts_ = 0;
    bool hasLastInputPts_ = false;
    // Set once an output PTS matched an input PTS. Until then, outputs are paired
    // in FIFO order: a filter that rewrites timestamps must not freeze the preview.
    bool ptsMatchingVerified_ = false;
    qint64 discardedOutputCount_ = 0;
    QString failureReason_;
};

} // namespace vcs
