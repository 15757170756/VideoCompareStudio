#include "media/source_pixel.h"
#include "render/view_geometry.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

struct Frame {
    AVFrame* frame = av_frame_alloc();
    Frame(AVPixelFormat format, int width, int height)
    {
        require(frame != nullptr, "could not allocate AVFrame");
        frame->format = format;
        frame->width = width;
        frame->height = height;
        require(av_frame_get_buffer(frame, 0) == 0, "could not allocate AVFrame buffers");
    }
    ~Frame() { av_frame_free(&frame); }
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
};

vcs::SourcePixelTags tags(int matrix, int range, int transfer = AVCOL_TRC_BT709)
{
    vcs::SourcePixelTags value;
    value.matrix = matrix;
    value.range = range;
    value.transfer = transfer;
    value.primaries = AVCOL_PRI_BT709;
    return value;
}

void testYuv420pOnlySharesChroma()
{
    Frame image(AV_PIX_FMT_YUV420P, 4, 4);
    for (int y = 0; y < 4; ++y) std::memset(image.frame->data[0] + y * image.frame->linesize[0], 126, 4);
    for (int y = 0; y < 2; ++y) {
        std::memset(image.frame->data[1] + y * image.frame->linesize[1], 144, 2);
        std::memset(image.frame->data[2] + y * image.frame->linesize[2], 110, 2);
    }
    const auto sample = vcs::sampleSourcePixel(*image.frame, 1, 1,
        tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    require(sample.valid && sample.hasYuv && sample.hasRgb && sample.yuv, "YUV420P sample missing");
    require(sample.rawY == 126 && sample.rawU == 144 && sample.rawV == 110, "YUV420P raw codes changed");
    require(sample.bitDepth == 8 && sample.formatName == QStringLiteral("YUV420P"),
            "YUV420P metadata changed");
    require(sample.r == 96 && sample.g == 134 && sample.b == 162,
            "BT.709 limited RGB conversion does not match the pixel readout");
    require(!sample.hdr, "SDR sample was marked as HDR");

    const auto sameChroma = vcs::sampleSourcePixel(*image.frame, 3, 1,
        tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    const auto otherChroma = vcs::sampleSourcePixel(*image.frame, 2, 1,
        tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    require(otherChroma.rawU == sameChroma.rawU && otherChroma.rawV == sameChroma.rawV,
            "YUV420P chroma should be shared by a 2x2 block");
}

void testPlanar422And444ChromaSharing()
{
    Frame image422(AV_PIX_FMT_YUV422P, 4, 2);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) image422.frame->data[0][y * image422.frame->linesize[0] + x] = uint8_t(10 + x);
        image422.frame->data[1][y * image422.frame->linesize[1]] = 100;
        image422.frame->data[1][y * image422.frame->linesize[1] + 1] = 150;
        image422.frame->data[2][y * image422.frame->linesize[2]] = 200;
        image422.frame->data[2][y * image422.frame->linesize[2] + 1] = 250;
    }
    const auto a = vcs::sampleSourcePixel(*image422.frame, 0, 1, tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    const auto b = vcs::sampleSourcePixel(*image422.frame, 1, 1, tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    const auto c = vcs::sampleSourcePixel(*image422.frame, 2, 1, tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    require(a.rawY != b.rawY && a.rawU == b.rawU && a.rawV == b.rawV,
            "YUV422P should share chroma across two horizontal pixels only");
    require(c.rawU == 150 && c.rawV == 250 && c.rawU != b.rawU, "YUV422P chroma x mapping is wrong");

    Frame image444(AV_PIX_FMT_YUV444P, 4, 2);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) {
            image444.frame->data[0][y * image444.frame->linesize[0] + x] = uint8_t(20 + x);
            image444.frame->data[1][y * image444.frame->linesize[1] + x] = uint8_t(60 + x);
            image444.frame->data[2][y * image444.frame->linesize[2] + x] = uint8_t(80 + x);
        }
    }
    const auto p1 = vcs::sampleSourcePixel(*image444.frame, 1, 0, tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    const auto p2 = vcs::sampleSourcePixel(*image444.frame, 2, 0, tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    require(p1.rawU == 61 && p2.rawU == 62 && p1.rawV == 81 && p2.rawV == 82,
            "YUV444P should not share chroma between adjacent pixels");
}

void testTenBitCodesAndP010()
{
    Frame image(AV_PIX_FMT_YUV420P10LE, 4, 2);
    auto* yPlane = reinterpret_cast<uint16_t*>(image.frame->data[0]);
    auto* uPlane = reinterpret_cast<uint16_t*>(image.frame->data[1]);
    auto* vPlane = reinterpret_cast<uint16_t*>(image.frame->data[2]);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) yPlane[y * image.frame->linesize[0] / 2 + x] = uint16_t(512 + x);
    }
    for (int x = 0; x < 2; ++x) {
        uPlane[x] = 512;
        vPlane[x] = 512;
    }
    const auto ten = vcs::sampleSourcePixel(*image.frame, 2, 0,
        tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    require(ten.valid && ten.bitDepth == 10, "10-bit sample depth is wrong");
    require(ten.rawY == 514 && ten.rawU == 512 && ten.rawV == 512,
            "10-bit raw codes were scaled to 8-bit or truncated");
    require(ten.r == 526 && ten.g == 526 && ten.b == 526,
            "10-bit limited-neutral RGB was not scaled to 0..1023");
    require(ten.r > 255, "10-bit RGB was reduced to 0..255");

    const auto gray = vcs::sampleSourcePixel(*image.frame, 0, 0,
        tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    require(gray.rawY == 512 && gray.r == 523 && gray.g == 523 && gray.b == 523,
            "10-bit neutral sample conversion differs");

    Frame p010(AV_PIX_FMT_P010LE, 4, 2);
    auto* py = reinterpret_cast<uint16_t*>(p010.frame->data[0]);
    auto* puv = reinterpret_cast<uint16_t*>(p010.frame->data[1]);
    for (int x = 0; x < 4; ++x) py[x] = uint16_t(600 << 6);
    puv[0] = uint16_t(600 << 6);
    puv[1] = uint16_t(400 << 6);
    const auto hwStyle = vcs::sampleSourcePixel(*p010.frame, 1, 0,
        tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    require(hwStyle.valid && hwStyle.bitDepth == 10 && hwStyle.formatName == QStringLiteral("P010LE"),
            "P010LE format was not identified as 10-bit");
    require(hwStyle.rawY == 600 && hwStyle.rawU == 600 && hwStyle.rawV == 400,
            "P010 upper-bit storage was not decoded to 0..1023 codes");

    Frame p010Full(AV_PIX_FMT_P010LE, 2, 2);
    auto* pfy = reinterpret_cast<uint16_t*>(p010Full.frame->data[0]);
    auto* pfuv = reinterpret_cast<uint16_t*>(p010Full.frame->data[1]);
    for (int i = 0; i < 4; ++i) pfy[i] = uint16_t((512 + i * 40) << 6);
    pfuv[0] = uint16_t(512 << 6);
    pfuv[1] = uint16_t(512 << 6);
    const auto full = vcs::sampleSourcePixel(*p010Full.frame, 1, 0,
        tags(AVCOL_SPC_BT709, AVCOL_RANGE_JPEG));
    require(full.fullRange && full.rawY == 552 && full.r == 552 && full.g == 552 && full.b == 552,
            "P010 full-range neutral sample conversion is wrong");
}

void testNv12RgbAndFallbacks()
{
    Frame nv12(AV_PIX_FMT_NV12, 4, 2);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 4; ++x) nv12.frame->data[0][y * nv12.frame->linesize[0] + x] = 126;
        nv12.frame->data[1][y * nv12.frame->linesize[1]] = 144;
        nv12.frame->data[1][y * nv12.frame->linesize[1] + 1] = 110;
    }
    const auto n = vcs::sampleSourcePixel(*nv12.frame, 1, 1, tags(AVCOL_SPC_BT709, AVCOL_RANGE_MPEG));
    require(n.valid && n.rawY == 126 && n.rawU == 144 && n.rawV == 110 && n.r == 96 && n.g == 134 && n.b == 162,
            "NV12 sample did not match its planar equivalent");

    Frame rgb(AV_PIX_FMT_RGB24, 2, 1);
    rgb.frame->data[0][0] = 10; rgb.frame->data[0][1] = 20; rgb.frame->data[0][2] = 30;
    rgb.frame->data[0][3] = 40; rgb.frame->data[0][4] = 50; rgb.frame->data[0][5] = 60;
    const auto r = vcs::sampleSourcePixel(*rgb.frame, 1, 0, tags(AVCOL_SPC_RGB, AVCOL_RANGE_JPEG));
    require(r.valid && !r.yuv && r.hasRgb && !r.hasYuv && r.r == 40 && r.g == 50 && r.b == 60,
            "RGB24 source was not read directly with the correct channel order");

    const auto outOfRange = vcs::sampleSourcePixel(*rgb.frame, 2, 0, {});
    require(!outOfRange.valid, "out-of-range sample must be rejected");

    const auto resolved = vcs::resolveSourcePixelTags(
        {AVCOL_SPC_UNSPECIFIED, AVCOL_RANGE_UNSPECIFIED, AVCOL_PRI_UNSPECIFIED, AVCOL_TRC_UNSPECIFIED},
        {}, AV_PIX_FMT_YUV420P10LE, 3840, 2160);
    require(resolved.matrix == AVCOL_SPC_BT709 && resolved.range == AVCOL_RANGE_MPEG
                && resolved.transfer == AVCOL_TRC_BT709 && resolved.primaries == AVCOL_PRI_BT709,
            "SDR fallback tags did not resolve to BT.709 limited");
    const auto hdrResolved = vcs::resolveSourcePixelTags(
        {AVCOL_SPC_UNSPECIFIED, AVCOL_RANGE_UNSPECIFIED, AVCOL_PRI_UNSPECIFIED, AVCOL_TRC_SMPTE2084},
        {}, AV_PIX_FMT_YUV420P10LE, 3840, 2160);
    require(hdrResolved.matrix == AVCOL_SPC_BT2020_NCL && hdrResolved.primaries == AVCOL_PRI_BT2020,
            "PQ fallback tags did not resolve to BT.2020 NCL");
}

void testPointerToSourceMapping()
{
    int x = -1, y = -1;
    const QSize source(3840, 2160);
    vcs::ViewTransform view;
    require(vcs::mapViewPointToSourcePixel(QPointF(480, 270), QSizeF(960, 540),
                                           source, view, false, &x, &y)
                && x == 1920 && y == 1080,
            "identity view should map the tile centre to the source centre");
    require(vcs::mapViewPointToSourcePixel(QPointF(959.999, 539.999), QSizeF(960, 540),
                                           source, view, false, &x, &y)
                && x == 3839 && y == 2159,
            "identity view right/bottom edge should clamp to the last source pixel");

    view.scale = 2.0;
    require(vcs::mapViewPointToSourcePixel(QPointF(480, 270), QSizeF(960, 540),
                                           source, view, false, &x, &y)
                && x == 1920 && y == 1080,
            "centred 2x zoom should still map the centre to the centre");
    require(vcs::mapViewPointToSourcePixel(QPointF(0, 0), QSizeF(960, 540),
                                           source, view, false, &x, &y)
                && x == 960 && y == 540,
            "2x zoom top-left should map to the 25% crop origin");

    // A 16:9 video inside a 960x600 cell is letterboxed to 960x540 at y=30.
    require(!vcs::mapViewPointToSourcePixel(QPointF(480, 10), QSizeF(960, 600),
                                            source, vcs::ViewTransform{}, false, &x, &y),
            "letterbox bar must not produce a source pixel");
    require(vcs::mapViewPointToSourcePixel(QPointF(480, 300), QSizeF(960, 600),
                                           source, vcs::ViewTransform{}, false, &x, &y)
                && x == 1920 && y == 1080,
            "letterboxed video centre should map to the source centre");
    // Fill-crop for a 16:9 source in a 16:10 cell trims 5% from both sides.
    const bool fillLeft = vcs::mapViewPointToSourcePixel(
        QPointF(0, 0), QSizeF(960, 600), source, vcs::ViewTransform{}, true, &x, &y);
    require(fillLeft && x == 192 && y == 0,
            "fill mode should map the left edge to the cropped source origin");
    require(vcs::mapViewPointToSourcePixel(QPointF(959.999, 300), QSizeF(960, 600),
                                           source, vcs::ViewTransform{}, true, &x, &y)
                && x == 3647 && y == 1080,
            "fill mode should trim the right edge equally");
}

} // namespace

int main()
{
    try {
        testYuv420pOnlySharesChroma();
        testPlanar422And444ChromaSharing();
        testTenBitCodesAndP010();
        testNv12RgbAndFallbacks();
        testPointerToSourceMapping();
        std::cout << "PASS: source pixel samples keep raw 8/10-bit YUV/RGB codes and use matrix/range conversion\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
