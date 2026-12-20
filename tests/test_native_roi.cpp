#include "compare/compare_engine.h"
#include "media/decoder_session.h"
#include "media/media_probe.h"
#include "render/d3d11_context.h"

#include <QCoreApplication>
#include <QFile>
#include <QStringList>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

vcs::DecodedFramePtr takeFrame(vcs::DecoderSession& decoder)
{
    for (int i = 0; i < 3000; ++i) {
        vcs::DecodedFramePtr frame;
        if (decoder.tryTakeNextFrame(frame)) return frame;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    throw std::runtime_error(decoder.statusMessage().toStdString());
}

void dumpPqFrame(const AVFrame* pq, const QString& dumpPath)
{
    QFile dump(dumpPath);
    require(dump.open(QIODevice::WriteOnly), "could not open the HDR10 dump path");
    const qint64 bytesPerRow = static_cast<qint64>(pq->width) * 4;
    for (int y = 0; y < pq->height; ++y) {
        require(dump.write(reinterpret_cast<const char*>(pq->data[0])
                           + static_cast<qint64>(y) * pq->linesize[0], bytesPerRow) == bytesPerRow,
                "could not write complete HDR10 frame");
    }
}

void checkHardwareHdr(const vcs::MediaMetadata& media, const QString& dumpPath)
{
    vcs::D3D11Context context;
    require(context.initialize(), "could not create D3D11 device for HDR test");
    vcs::DecoderSession decoder;
    decoder.setHdrOutputTarget(1);
    require(decoder.start(media, &context), "could not start HDR hardware decoder");
    const auto frame = takeFrame(decoder);
    require(decoder.activeMode() == vcs::DecodeMode::HardwareD3D11VA,
            "HDR numeric test fell back to software decode");
    require(frame->toneMappedHdr10 && frame->nativeFrame
                && frame->nativeFrame->format == AV_PIX_FMT_X2RGB10LE,
            "HDR hardware preview did not produce 10-bit PQ output");
    dumpPqFrame(frame->nativeFrame.get(), dumpPath);
    std::cout << "PASS: D3D11VA decoded HDR and produced a 10-bit PQ dump\n";
}

// Verification readback only; the production decoder path has no CPU preview.
QImage readPixels(vcs::D3D11Context& context, const vcs::DecodedFramePtr& frame)
{
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    frame->nativeSdrPreview->GetResource(resource.GetAddressOf());
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture, staging;
    require(SUCCEEDED(resource.As(&texture)), "could not get the preview texture for verification");
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    require(desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM, "unexpected native preview format");
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    require(SUCCEEDED(context.device()->CreateTexture2D(&desc, nullptr, staging.GetAddressOf())),
            "could not allocate staging texture for verification");
    QImage image(desc.Width, desc.Height, QImage::Format_RGBA8888);
    require(!image.isNull(), "could not allocate verification image");
    std::lock_guard lock(context.immediateContextMutex());
    auto* immediate = context.immediateContext();
    immediate->CopyResource(staging.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(SUCCEEDED(immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)),
            "could not map staging texture for verification");
    for (int y = 0; y < image.height(); ++y) {
        std::memcpy(image.scanLine(y), static_cast<const char*>(mapped.pData) + y * mapped.RowPitch,
                    static_cast<size_t>(image.bytesPerLine()));
    }
    immediate->Unmap(staging.Get(), 0);
    return image;
}

void checkVividViewport(const vcs::MediaMetadata& media)
{
    // Compare the ROI viewport against the full-frame reference with the same
    // quality filter. The N150 fast profile (bilinear) is intentionally
    // different from the mpv-default Lanczos/Bicubic quality path; without
    // this override that filter difference alone is ~4.2 MAE and would hide
    // the geometry being checked here.
    qputenv("VCS_VIVID_SCALER", "mpv");
    const QSize source(media.width, media.height);
    const QSize viewport = source / 2;
    QImage reference, referenceFull;
    qint64 pts = 0;
    for (bool fast : {false, true}) {
        qputenv("VCS_VIVID_VIEWPORT", fast ? "1" : "0");
        vcs::D3D11Context context;
        require(context.initialize() && context.vividViewportEnabled() == fast, "viewport policy mismatch");
        vcs::DecoderSession decoder;
        decoder.setNativePreviewTargetSize(viewport);
        require(decoder.start(media, &context), "could not start Vivid decoder");
        const auto initial = takeFrame(decoder);
        require(initial->vividStatisticsUsed && initial->nativeSdrPreview && !initial->nativeFrame
                && initial->softwarePreview.isNull() && initial->nativeSdrPreviewSize == viewport,
                "Vivid viewport lost metadata, retained a surface or took a CPU path");
        const auto preview = readPixels(context, initial);
        decoder.setFullResolutionPreview(true);
        decoder.seek(initial->timelinePtsUs);
        const auto full = takeFrame(decoder);
        std::cout << "Vivid PTS " << initial->sourcePts << " -> " << full->sourcePts
                  << ", time " << initial->timelinePtsUs << " -> " << full->timelinePtsUs
                  << ", width " << full->nativeSdrPreviewSize.width() << ", cuva " << full->vividStatisticsUsed
                  << ", original flags " << initial->sourceColor.present << " -> " << full->sourceColor.present << '\n';
        require(full->sourcePts == initial->sourcePts && full->nativeSdrPreviewSize == source
                && full->nativeSdrPreview && full->vividStatisticsUsed, "Vivid ROI did not restore the source");
        if (!fast) {
            pts = initial->sourcePts;
            reference = preview;
            referenceFull = readPixels(context, full);
            continue;
        }
        require(initial->sourcePts == pts && preview.size() == reference.size(), "Vivid PTS or size mismatch");
        require(readPixels(context, full) == referenceFull, "viewport optimization changed native ROI pixels");
        qint64 error = 0;
        for (int y = 0; y < preview.height(); ++y) {
            const auto* a = reference.constScanLine(y);
            const auto* b = preview.constScanLine(y);
            for (int x = 0; x < preview.width(); ++x)
                for (int c = 0; c < 3; ++c) error += std::abs(a[4*x+c] - b[4*x+c]);
        }
        const double mae = double(error) / (3.0 * preview.width() * preview.height());
        std::cout << "Vivid viewport RGB MAE (8-bit): " << mae << ", native ROI identical\n";
        require(mae < 4.0, "unexpectedly large viewport difference on Vivid fixture");

        // Zoomed Vivid previews sample the visible source ROI directly into the
        // display-sized target. Verify it is the same pixels as the centre of
        // the source-resolution preview, not the full downscaled frame.
        decoder.setFullResolutionPreview(false);
        require(decoder.setNativePreviewCrop(0.25f, 0.25f, 0.5f, 0.5f), "Vivid crop did not change");
        require(!decoder.setNativePreviewCrop(0.25f, 0.25f, 0.5f, 0.5f), "Vivid crop changed on duplicate");
        decoder.seek(initial->timelinePtsUs);
        const auto cropped = takeFrame(decoder);
        require(cropped->sourcePts == initial->sourcePts && cropped->nativeSdrPreviewCropped
                    && cropped->nativeSdrPreview && cropped->nativeSdrPreviewSize == viewport
                    && cropped->vividStatisticsUsed && cropped->softwarePreview.isNull(),
                "zoomed Vivid crop lost its display-sized native preview");
        const QImage cropPreview = readPixels(context, cropped);
        const QImage expectedCrop = referenceFull.copy(
            (referenceFull.width() - viewport.width()) / 2,
            (referenceFull.height() - viewport.height()) / 2,
            viewport.width(), viewport.height());
        require(cropPreview.size() == expectedCrop.size()
                    && cropPreview.format() == QImage::Format_RGBA8888
                    && expectedCrop.format() == QImage::Format_RGBA8888,
                "Vivid crop reference format mismatch");
        qint64 cropError = 0;
        int cropWorst = 0;
        for (int y = 0; y < cropPreview.height(); ++y) {
            const auto* a = cropPreview.constScanLine(y);
            const auto* b = expectedCrop.constScanLine(y);
            for (int x = 0; x < cropPreview.width(); ++x) {
                for (int c = 0; c < 3; ++c) {
                    const int difference = qAbs(int(a[4 * x + c]) - int(b[4 * x + c]));
                    cropError += difference;
                    cropWorst = qMax(cropWorst, difference);
                }
            }
        }
        const double cropMae = double(cropError) / (3.0 * cropPreview.width() * cropPreview.height());
        std::cout << "Vivid zoom ROI RGB MAE (8-bit): " << cropMae << ", worst " << cropWorst
                  << ", target " << cropped->nativeSdrPreviewSize.width() << 'x'
                  << cropped->nativeSdrPreviewSize.height() << '\n';
        require(cropMae < 4.0, "zoomed Vivid crop differs from the source ROI reference");
        require(decoder.setNativePreviewCrop(0.0f, 0.0f, 0.0f, 0.0f), "Vivid crop did not clear");
        decoder.seek(initial->timelinePtsUs);
        const auto restored = takeFrame(decoder);
        require(restored->sourcePts == initial->sourcePts && !restored->nativeSdrPreviewCropped
                    && restored->nativeSdrPreviewSize == viewport,
                "clearing the zoom crop did not restore the full Vivid viewport");
        require(readPixels(context, restored) == preview, "clearing the zoom crop changed viewport pixels");
    }
}

void checkNativePq422Upload(const vcs::MediaMetadata& media)
{
    require(media.isHdr && media.isHevc422TenBit() && media.colorTransfer == AVCOL_TRC_SMPTE2084,
            "expected a 10-bit 4:2:2 HEVC PQ source");
    require(qgetenv("VCS_SOFTWARE_422_GPU") != QByteArrayLiteral("0"),
            "the native 4:2:2 upload test cannot run with the upload disabled");
    // The default PQ path lets the filter enable adaptive peak detection while
    // the native renderer does not keep peak history. Fix both to the same
    // deterministic BT.2390 curve so this test checks the upload and mapping,
    // not that pre-existing tone-map policy difference.
    qputenv("VCS_HDR_FIXED_SDR", "1");

    // The existing software libplacebo filter is the colour reference. It
    // keeps the source raster, so no resampling is hidden by this comparison.
    QImage reference;
    qint64 referencePts = 0;
    {
        vcs::DecoderSession software;
        require(software.start(media, nullptr), "could not start the 4:2:2 filter reference decoder");
        const auto filtered = takeFrame(software);
        require(filtered->hdrDecision.path == VCS_HDR_FILTER_SDR && filtered->toneMapped
                    && !filtered->nativeSdrPreview
                    && filtered->softwarePreview.size() == QSize(media.width, media.height),
                "4:2:2 PQ software reference path changed");
        reference = filtered->softwarePreview.convertToFormat(QImage::Format_RGBA8888);
        referencePts = filtered->sourcePts;
    }

    vcs::D3D11Context context;
    require(context.initialize(), "could not create a D3D11 device for the 4:2:2 upload");
    vcs::DecoderSession decoder;
    // A viewport hint must not shrink the uploaded source raster.
    decoder.setNativePreviewTargetSize(QSize(media.width / 2, media.height / 2));
    require(decoder.start(media, &context), "could not start the native 4:2:2 upload decoder");
    const auto frame = takeFrame(decoder);
    require(decoder.activeMode() == vcs::DecodeMode::Software,
            "4:2:2 upload test unexpectedly used hardware decoding");
    require(frame->sourcePts == referencePts, "4:2:2 upload and reference reached different frames");
    require(frame->nativeSdrPreview && frame->softwarePreview.isNull() && !frame->nativeFrame,
            "4:2:2 PQ did not stay on the native GPU preview path");
    require(frame->nativeSdrPreviewSize == QSize(media.width, media.height),
            "4:2:2 upload path shrank the source raster");
    require(frame->hdrDecision.path == VCS_HDR_NATIVE_SDR && !frame->hdrDecision.fallback
                && frame->hdrDecision.cpu_pixel_transfer
                && frame->hdrDecision.fixed_sdr
                && frame->hdrDecision.metadata == VCS_HDR_METADATA_NONE,
            "4:2:2 PQ frame was not uploaded for native tone mapping");

    const QImage preview = readPixels(context, frame);
    require(preview.size() == reference.size(), "4:2:2 upload preview and reference differ in size");
    qint64 error = 0;
    int worst = 0;
    for (int y = 0; y < preview.height(); ++y) {
        const auto* a = preview.constScanLine(y);
        const auto* b = reference.constScanLine(y);
        for (int x = 0; x < preview.width(); ++x) {
            for (int c = 0; c < 3; ++c) {
                const int difference = qAbs(int(a[4 * x + c]) - int(b[4 * x + c]));
                error += difference;
                worst = qMax(worst, difference);
            }
        }
    }
    const double mae = double(error) / (3.0 * preview.width() * preview.height());
    std::cout << "4:2:2 PQ native upload RGB MAE (8-bit, fixed BT.2390): " << mae
              << ", worst channel difference " << worst
              << ", source " << frame->nativeSdrPreviewSize.width() << 'x'
              << frame->nativeSdrPreviewSize.height() << '\n';
    require(mae < 4.0, "4:2:2 upload differs from the libplacebo filter reference");
    std::cout << "PASS: 4:2:2 PQ uploads its original planes once and matches the filter reference\n";
}

void checkNativeHdrRoi(const vcs::MediaMetadata& media)
{
    vcs::D3D11Context context;
    require(context.initialize(), "could not create D3D11 device for native HDR ROI");
    vcs::DecoderSession decoder;
    require(decoder.start(media, &context), "could not start native HDR ROI decoder");
    const auto validateGpuFrame = [](const vcs::DecodedFramePtr& frame, QSize expected) {
        require(frame->nativeSdrPreview && frame->softwarePreview.isNull(), "HDR ROI used a CPU preview");
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        frame->nativeSdrPreview->GetResource(resource.GetAddressOf());
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        require(SUCCEEDED(resource.As(&texture)), "HDR ROI preview was not a 2D texture");
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        require(QSize(desc.Width, desc.Height) == expected && frame->nativeSdrPreviewSize == expected,
                "unexpected HDR ROI texture size");
    };
    takeFrame(decoder);
    const qint64 target = qMin<qint64>(2'000'000, qRound64(media.durationSeconds * 500'000));
    require(target > 0, "native HDR ROI fixture must have a usable duration");
    decoder.seek(target);
    const auto initial = takeFrame(decoder);
    require(initial->timelinePtsUs >= target, "native HDR seek did not reach the requested time");
    const QSize sourceSize(media.width, media.height);
    validateGpuFrame(initial, sourceSize);
    decoder.setFullResolutionPreview(true);
    decoder.seek(initial->timelinePtsUs);
    const auto full = takeFrame(decoder);
    validateGpuFrame(full, QSize(media.width, media.height));
    require(full->sourcePts == initial->sourcePts, "HDR ROI changed the paused frame");
    require(full->nativeSdrPreview.get() != initial->nativeSdrPreview.get(),
            "HDR texture pool reused a target that was still leased by the previous frame");
    require(!full->nativeFrame, "native RGB preview still pins its decoder surface");
    decoder.setFullResolutionPreview(false);
    decoder.seek(initial->timelinePtsUs);
    const auto restored = takeFrame(decoder);
    validateGpuFrame(restored, sourceSize);
    require(restored->sourcePts == initial->sourcePts, "restoring HDR ROI changed the paused frame");
    std::cout << "PASS: native HDR ROI keeps the source raster at the same PTS\n";
    constexpr qint64 ordinal = 42;
    decoder.seekToFrameIndex(ordinal);
    const auto scanned = takeFrame(decoder);
    validateGpuFrame(scanned, sourceSize);
    require(scanned->displayOrdinal == ordinal, "native HDR scan returned the wrong frame ordinal");
    decoder.seekToFrameIndex(ordinal);
    const auto indexed = takeFrame(decoder);
    validateGpuFrame(indexed, sourceSize);
    require(indexed->displayOrdinal == ordinal && indexed->sourcePts == scanned->sourcePts,
            "native HDR indexed seek did not match the scan");
    require(readPixels(context, indexed) == readPixels(context, scanned), "native HDR indexed seek changed preview pixels");
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (decoder.statusMessage().contains(QStringLiteral("(indexed)"))) {
            decoder.setPlaying(true);
            for (qint64 expected = ordinal + 1; expected <= ordinal + 4; ++expected) {
                const auto following = takeFrame(decoder);
                require(following->displayOrdinal == expected, "absolute frame number lost after indexed seek");
            }
            decoder.setPlaying(false);
            constexpr qint64 warmedOrdinal = ordinal + 3;
            decoder.seekToFrameIndex(warmedOrdinal);
            const auto warmed = takeFrame(decoder);
            require(warmed->displayOrdinal == warmedOrdinal, "warmed index returned the wrong ordinal");
            const QString warmedStatus = QStringLiteral("frame %1 (indexed)").arg(warmedOrdinal);
            bool usedWarmedIndex = false;
            for (int retry = 0; retry < 100; ++retry) {
                if (decoder.statusMessage().contains(warmedStatus)) {
                    usedWarmedIndex = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            require(usedWarmedIndex, "playback after seek did not extend the index");
            std::cout << "PASS: native HDR indexed seek matches frame 42 at " << indexed->timelinePtsUs
                      << " us and preserves subsequent frame numbering\n";
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(false, "native HDR repeated seek did not use the index");
}

void checkSoftware(const vcs::MediaMetadata& media, const QString& dumpPath = QString())
{
    vcs::DecoderSession decoder;
    require(decoder.start(media, nullptr), "could not start software decoder");
    const auto preview = takeFrame(decoder);
    require(!preview->hardwareFrame && !preview->softwarePreview.isNull(), "expected a software preview");
    require(preview->softwarePreview.size() == QSize(media.width, media.height),
            "software playback resized the source before presentation");
    decoder.setFullResolutionPreview(true);
    decoder.seek(preview->timelinePtsUs);
    const auto native = takeFrame(decoder);
    require(native->sourcePts == preview->sourcePts, "refresh changed the paused frame");
    require(native->softwarePreview.size() == QSize(media.width, media.height), "software ROI lost source pixels");
    decoder.setFullResolutionPreview(false);
    decoder.seek(preview->timelinePtsUs);
    const auto restored = takeFrame(decoder);
    require(restored->sourcePts == preview->sourcePts
                && restored->softwarePreview.size() == preview->softwarePreview.size(),
            "standard preview size or position did not restore");
    if (media.isHdr) {
        // Recreating a GPU filter graph on seek can change dithering; the ROI
        // test is about sampling size and preserving the HDR→SDR path.
        require(preview->toneMapped && native->toneMapped && restored->toneMapped,
                "native ROI bypassed HDR tone mapping");
    } else {
        require(restored->softwarePreview == preview->softwarePreview,
                "standard SDR preview pixels did not restore");
    }
    decoder.setAnalysisPreviewRequired(true);
    decoder.seek(preview->timelinePtsUs);
    if (media.isHdr) {
        // Tone-mapped HDR frames are 8-bit; no true-depth analysis may be claimed.
        const auto frame = takeFrame(decoder);
        require(frame->analysisPreview.isNull() && !frame->analysisTrueDepth,
                "tone-mapped HDR must not report true-depth analysis");
        if (media.fileName.contains(QStringLiteral("dji_export"), Qt::CaseInsensitive)) {
            require(media.dvProfile == 8 && media.dvLevel > 0,
                    "Dolby Vision configuration was not parsed into metadata");
            require(decoder.statusMessage().contains(QStringLiteral("DV P8")),
                    "Dolby Vision Profile 8 was not reported");
            const QImage bt2390 = frame->softwarePreview;
            decoder.setHdrToneMapAlgorithm(3); // hable
            decoder.seek(frame->timelinePtsUs);
            vcs::DecodedFramePtr hable;
            for (int i = 0; i < 20; ++i) {
                hable = takeFrame(decoder);
                if (hable && hable->sourcePts == frame->sourcePts) break;
            }
            require(hable && hable->softwarePreview != bt2390,
                    "Hable tone mapping did not change the preview");
            decoder.setHdrToneMapAlgorithm(1); // bt.2390
            decoder.seek(frame->timelinePtsUs);
            vcs::DecodedFramePtr restoredToneMap;
            for (int i = 0; i < 20; ++i) {
                restoredToneMap = takeFrame(decoder);
                if (restoredToneMap && restoredToneMap->sourcePts == frame->sourcePts) break;
            }
            require(restoredToneMap && restoredToneMap->softwarePreview != hable->softwarePreview,
                    "restoring BT.2390 did not change the preview");

            decoder.setHdrOutputTarget(1); // HDR10 PQ / X2RGB10LE
            decoder.seek(frame->timelinePtsUs);
            vcs::DecodedFramePtr hdr10;
            for (int i = 0; i < 20; ++i) {
                hdr10 = takeFrame(decoder);
                if (hdr10 && hdr10->nativeFrame
                    && hdr10->nativeFrame->format == AV_PIX_FMT_X2RGB10LE) {
                    break;
                }
            }
            require(hdr10 && hdr10->nativeFrame
                        && hdr10->nativeFrame->format == AV_PIX_FMT_X2RGB10LE,
                    "HDR10 target did not produce a 10-bit PQ frame");
            require(hdr10->nativeFrame->width == media.width
                        && hdr10->nativeFrame->height == media.height,
                    "HDR10 frame size does not match the source");
            if (!dumpPath.isEmpty()) {
                QFile dump(dumpPath);
                require(dump.open(QIODevice::WriteOnly), "could not open the HDR10 dump path");
                const AVFrame* pq = hdr10->nativeFrame.get();
                for (int y = 0; y < pq->height; ++y) {
                    dump.write(reinterpret_cast<const char*>(pq->data[0])
                                   + static_cast<qint64>(y) * pq->linesize[0],
                               static_cast<qint64>(pq->width) * 4);
                }
                dump.close();
                std::cout << "Dumped HDR10 frame " << pq->width << 'x' << pq->height
                          << " to " << dumpPath.toStdString() << '\n';
            }
            decoder.setHdrOutputTarget(0);
        }
    } else {
        // The queue may still hold frames decoded before the analysis flag was set.
        vcs::DecodedFramePtr analysis;
        for (int attempt = 0; attempt < 10; ++attempt) {
            analysis = takeFrame(decoder);
            if (analysis && !analysis->analysisPreview.isNull()) break;
        }
        require(analysis && !analysis->analysisPreview.isNull(),
                "16-bit analysis preview missing");
        require(analysis->analysisPreview.format() == QImage::Format_RGBA64
                    && analysis->analysisPreview.size() == analysis->softwarePreview.size(),
                "16-bit analysis preview has the wrong format or size");
        require(analysis->analysisTrueDepth, "SDR analysis must report true depth");
    }
    std::cout << "PASS: software ROI " << preview->softwarePreview.width() << 'x' << preview->softwarePreview.height()
              << " -> " << native->softwarePreview.width() << 'x' << native->softwarePreview.height() << '\n';
}

void checkHardware(const vcs::MediaMetadata& media)
{
    vcs::D3D11Context context;
    require(context.initialize(), "could not create D3D11 device");
    vcs::DecoderSession decoder;
    require(decoder.start(media, &context), "could not start hardware decoder");
    const auto direct = takeFrame(decoder);
    require(direct->hardwareFrame && direct->softwarePreview.isNull(), "grid ROI forced a GPU readback");
    decoder.setPreviewRequired(true);
    decoder.seek(direct->timelinePtsUs);
    const auto comparison = takeFrame(decoder);
    require(comparison->hardwareFrame && comparison->sourcePts == direct->sourcePts, "comparison refresh lost the GPU frame");
    require(comparison->softwarePreview.size() == QSize(media.width, media.height), "comparison ROI lost source pixels");
    std::cout << "PASS: D3D11VA grid did not read back; selected comparison read back "
              << comparison->softwarePreview.width() << 'x' << comparison->softwarePreview.height() << '\n';
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() < 2) {
        std::cerr << "Usage: test_native_roi <software clip> [D3D11VA clip]\n";
        return 2;
    }
    try {
        if (args[1] == QStringLiteral("--difference-rgb16") && args.size() == 4) {
            const auto decode = [](const QString& path) {
                const auto media = vcs::MediaProbe{}.probe(path);
                require(media.ok, "could not probe Difference fixture");
                vcs::DecoderSession decoder;
                decoder.setAnalysisPreviewRequired(true);
                require(decoder.start(media.metadata, nullptr), "could not start Difference decoder");
                const auto frame = takeFrame(decoder);
                require(frame->analysisTrueDepth && frame->analysisPreview.format() == QImage::Format_RGBA64,
                        "real-time decoder did not produce a 16-bit analysis frame");
                return frame->analysisPreview;
            };
            const auto a = decode(args[2]);
            const auto b = decode(args[3]);
            const auto center = a.rect().center();
            const auto ca = a.pixelColor(center).rgba64();
            const auto cb = b.pixelColor(center).rgba64();
            require(ca.red() > 32000 && ca.red() < 33500 && ca.green() == cb.green() && ca.blue() == cb.blue(),
                    "unexpected RGBA64 midpoint or non-red change");
            require(cb.red() > ca.red() && cb.red() - ca.red() < 128, "10-bit red delta was not preserved in native byte order");
            vcs::CompareEngine::DifferenceStats stats;
            const auto diff = vcs::CompareEngine::composeLinearDifference16(a, b, 4.0, {}, {}, &stats);
            require(stats.valid && !diff.isNull(), "16-bit Difference did not produce metrics and pixels");
            const auto pixel = diff.pixelColor(center);
            require(pixel.red() > 0 && pixel.green() == 0 && pixel.blue() == 0, "unexpected live Difference pixel");
            std::cout << "Live Difference RGB " << pixel.red() << ',' << pixel.green() << ',' << pixel.blue() << '\n';
            return 0;
        }
        if (args[1] == QStringLiteral("--reject-p5-without-rpu") && args.size() == 3) {
            const auto source = vcs::MediaProbe{}.probe(args[2]);
            require(source.ok && source.metadata.isHdr, "expected an HDR fixture");
            vcs::DecoderSession decoder;
            require(decoder.start(source.metadata, nullptr), "could not launch decoder");
            for (int attempt = 0; attempt < 500; ++attempt) {
                vcs::DecodedFramePtr frame;
                require(!decoder.tryTakeNextFrame(frame), "P5 without RPU produced a visible frame");
                if (decoder.lastError().contains(QStringLiteral("Profile 5 requires RPU tone mapping"))) {
                    std::cout << "PASS: playback rejects the incompatible P5 base layer without RPU\n";
                    return 0;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            throw std::runtime_error(decoder.lastError().toStdString());
        }
        if (args[1] == QStringLiteral("--vivid-viewport") && args.size() == 3) {
            const auto source = vcs::MediaProbe{}.probe(args[2]);
            require(source.ok && source.metadata.isHdr, "expected HDR Vivid");
            checkVividViewport(source.metadata);
            return 0;
        }
        if (args[1] == QStringLiteral("--native-hdr-roi") && args.size() == 3) {
            const auto source = vcs::MediaProbe{}.probe(args[2]);
            require(source.ok && source.metadata.isHdr && source.metadata.width > 1920,
                    "expected a native HDR ROI fixture wider than 1920");
            checkNativeHdrRoi(source.metadata);
            return 0;
        }
        if (args[1] == QStringLiteral("--pq422-upload") && args.size() == 3) {
            const auto source = vcs::MediaProbe{}.probe(args[2]);
            require(source.ok, "could not probe the 4:2:2 PQ fixture");
            checkNativePq422Upload(source.metadata);
            return 0;
        }
        if (args[1] == QStringLiteral("--hdr-hardware") && args.size() == 4) {
            const auto source = vcs::MediaProbe{}.probe(args[2]);
            require(source.ok && source.metadata.isHdr, "could not probe HDR hardware fixture");
            checkHardwareHdr(source.metadata, args[3]);
            return 0;
        }
        const auto software = vcs::MediaProbe{}.probe(args[1]);
        require(software.ok, "could not probe software fixture");
        checkSoftware(software.metadata, args.size() >= 4 ? args[3] : QString());
        if (args.size() >= 5) checkHardwareHdr(software.metadata, args[4]);
        if (args.size() > 2) {
            const auto hardware = vcs::MediaProbe{}.probe(args[2]);
            require(hardware.ok, "could not probe hardware fixture");
            checkHardware(hardware.metadata);
        }
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
