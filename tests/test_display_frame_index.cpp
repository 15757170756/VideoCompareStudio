#include "media/decoder_session.h"
#include "media/display_frame_index.h"
#include "media/media_probe.h"

#include <QCoreApplication>
#include <QStringList>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {
void require(bool success, const char* label)
{
    if (success) return;
    std::cerr << "FAIL: " << label << '\n';
    std::exit(1);
}

void checkIndex()
{
    vcs::DisplayFrameIndex index;
    index.observe(1, 11, false); // Gap cannot start an index.
    require(!index.lookup(0), "gap does not create a landing");
    index.observe(0, -3, false);
    index.observe(1, 4, false);
    const auto landing = index.lookup(0);
    require(landing && landing->targetPts == -3 && landing->nextPts == 4,
            "raw ticks and successor are preserved");
    require(!index.lookup(1), "unverified tail is not available");
    require(index.ordinalForPts(-3) == 0, "verified PTS maps to the absolute frame");
    require(!index.ordinalForPts(4) && !index.ordinalForPts(5), "unverified or missing PTS has no ordinal");
    index.observe(2, 13, false);
    index.observe(3, 13, false);
    require(!index.lookup(2) && !index.lookup(3), "duplicate timestamp is unsafe");
    require(index.lookup(0).has_value(), "earlier safe prefix survives ambiguity");

    for (const bool synthesized : {false, true}) {
        vcs::DisplayFrameIndex invalid;
        invalid.observe(0, 10, false);
        invalid.observe(1, 20, false);
        invalid.observe(2, synthesized ? 30 : 15, synthesized);
        require(!invalid.lookup(1), "synthesized or descending timestamps cannot seed a landing");
    }
}

vcs::DecodedFramePtr waitForFrame(vcs::DecoderSession& decoder)
{
    for (int retries = 0; retries < 3000; ++retries) {
        vcs::DecodedFramePtr frame;
        if (decoder.tryTakeNextFrame(frame)) return frame;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::cerr << decoder.statusMessage().toStdString() << '\n';
    require(false, "timed out waiting for a decoded frame");
    return {};
}

void checkMedia(const QString& path, qint64 ordinal)
{
    const auto media = vcs::MediaProbe{}.probe(path);
    require(media.ok, "probe input file");
    vcs::DecoderSession decoder;
    require(decoder.start(media.metadata, nullptr), "start software decoder");
    auto initial = waitForFrame(decoder);
    require(initial->displayOrdinal == 0, "first displayed frame is numbered one");
    initial.reset();

    decoder.seek(static_cast<qint64>(media.metadata.durationSeconds * 500000.0));
    const auto jumped = waitForFrame(decoder);
    require(jumped->timelinePtsUs > 0 && jumped->displayOrdinal == -1,
            "an unindexed time seek must not show a made-up absolute frame number");

    decoder.seekToFrameIndex(ordinal);
    const auto scan = waitForFrame(decoder);
    require(scan->decodeOrdinal == ordinal && !scan->softwarePreview.isNull(), "scan positions at requested frame");

    decoder.seekToFrameIndex(ordinal);
    const auto fast = waitForFrame(decoder);
    require(scan->displayOrdinal == ordinal && fast->displayOrdinal == ordinal,
            "exact seeks expose absolute frame numbers");
    require(fast->decodeOrdinal == ordinal && fast->sourcePts == scan->sourcePts
                && fast->softwarePreview == scan->softwarePreview,
            "indexed seek matches the sequential scan exactly");
    for (int retries = 0; retries < 100; ++retries) {
        if (decoder.statusMessage().contains(QStringLiteral("(indexed)"))) {
            decoder.seek(qMax<qint64>(0, fast->timelinePtsUs - 1));
            const auto jumpedBack = waitForFrame(decoder);
            require(jumpedBack->sourcePts == fast->sourcePts && jumpedBack->displayOrdinal == ordinal,
                    "time seek into the verified prefix restores the absolute frame number");
            std::cout << "PASS: indexed frame " << ordinal << " at " << fast->timelinePtsUs << " us\n";
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(false, "second seek uses the index rather than another scan");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    checkIndex();
    const QStringList args = app.arguments();
    if (args.size() >= 3) checkMedia(args[1], args[2].toLongLong());
    return 0;
}
