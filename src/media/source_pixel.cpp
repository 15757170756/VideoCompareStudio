#include "media/source_pixel.h"

#include <QtGlobal>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vcs {
namespace {

bool knownMatrix(int matrix)
{
    return matrix >= 0 && matrix != AVCOL_SPC_UNSPECIFIED && matrix != AVCOL_SPC_RESERVED;
}

bool knownRange(int range)
{
    return range == AVCOL_RANGE_MPEG || range == AVCOL_RANGE_JPEG;
}

bool knownTransfer(int transfer)
{
    return transfer >= 0 && transfer != AVCOL_TRC_UNSPECIFIED && transfer != AVCOL_TRC_RESERVED
        && transfer != AVCOL_TRC_RESERVED0;
}

bool knownPrimaries(int primaries)
{
    return primaries >= 0 && primaries != AVCOL_PRI_UNSPECIFIED && primaries != AVCOL_PRI_RESERVED
        && primaries != AVCOL_PRI_RESERVED0;
}

int componentCode(const AVFrame& frame, const AVPixFmtDescriptor& desc, int component, int x, int y)
{
    if (component < 0 || component >= desc.nb_components) return -1;
    const AVComponentDescriptor& c = desc.comp[component];
    if (c.plane < 0 || c.plane >= 4 || !frame.data[c.plane]) return -1;
    // AVComponentDescriptor stores byte steps for non-bitstream formats.
    int cx = x;
    int cy = y;
    if (component > 0 && !(desc.flags & AV_PIX_FMT_FLAG_RGB)) {
        cx >>= desc.log2_chroma_w;
        cy >>= desc.log2_chroma_h;
    }
    const int bits = c.depth + c.shift;
    int bytes = qMax(1, (bits + 7) / 8);
    if (c.step > 0) bytes = qMin(bytes, c.step);
    if (bytes > 4) return -1;
    const uint8_t* p = frame.data[c.plane]
        + static_cast<qint64>(cy) * frame.linesize[c.plane]
        + static_cast<qint64>(cx) * c.step + c.offset;
    quint32 raw = 0;
    if (desc.flags & AV_PIX_FMT_FLAG_BE) {
        for (int i = 0; i < bytes; ++i) raw = (raw << 8) | p[i];
    } else {
        for (int i = 0; i < bytes; ++i) raw |= static_cast<quint32>(p[i]) << (8 * i);
    }
    const quint64 mask = c.depth >= 32 ? 0xffffffffull : ((1ull << c.depth) - 1);
    return static_cast<int>((raw >> c.shift) & mask);
}

bool isYuvjFormat(int format)
{
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(format));
    return desc && desc->name && QString::fromLatin1(desc->name).startsWith(QStringLiteral("yuvj"));
}

} // namespace

bool sourcePixelIsHdrTransfer(int transfer)
{
    return transfer == AVCOL_TRC_SMPTE2084 || transfer == AVCOL_TRC_ARIB_STD_B67;
}

bool sourcePixelMatrixSupported(int matrix)
{
    switch (matrix) {
    case AVCOL_SPC_BT709:
    case AVCOL_SPC_FCC:
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
    case AVCOL_SPC_SMPTE240M:
    case AVCOL_SPC_BT2020_NCL:
        return true;
    default:
        return false;
    }
}

SourcePixelRgb convertYuvToRgb(int y, int u, int v, int bitDepth, int matrix, int range)
{
    SourcePixelRgb out;
    if (bitDepth < 8 || bitDepth > 16 || !sourcePixelMatrixSupported(matrix)) return out;
    const double maxValue = static_cast<double>((1u << bitDepth) - 1);
    const double scale = static_cast<double>(1u << (bitDepth - 8));
    const double mid = static_cast<double>(1u << (bitDepth - 1));
    double luma = 0.0;
    double cb = 0.0;
    double cr = 0.0;
    if (range == AVCOL_RANGE_JPEG) {
        luma = y / maxValue;
        cb = (u - mid) / maxValue;
        cr = (v - mid) / maxValue;
    } else {
        luma = (y - 16.0 * scale) / (219.0 * scale);
        cb = (u - 128.0 * scale) / (224.0 * scale);
        cr = (v - 128.0 * scale) / (224.0 * scale);
    }
    double kr = 0.2126;
    double kb = 0.0722;
    switch (matrix) {
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
        kr = 0.299; kb = 0.114; break;
    case AVCOL_SPC_FCC:
        kr = 0.30; kb = 0.11; break;
    case AVCOL_SPC_SMPTE240M:
        kr = 0.212; kb = 0.087; break;
    case AVCOL_SPC_BT2020_NCL:
        kr = 0.2627; kb = 0.0593; break;
    default:
        break;
    }
    const double kg = 1.0 - kr - kb;
    const double r = luma + 2.0 * (1.0 - kr) * cr;
    const double b = luma + 2.0 * (1.0 - kb) * cb;
    const double g = (luma - kr * r - kb * b) / kg;
    const auto encode = [maxValue](double value) {
        return static_cast<int>(std::lround(std::clamp(value, 0.0, 1.0) * maxValue));
    };
    out.r = encode(r);
    out.g = encode(g);
    out.b = encode(b);
    return out;
}

SourcePixelTags resolveSourcePixelTags(const SourcePixelTags& frameTags,
                                       const SourcePixelTags& containerTags,
                                       int pixelFormat, int width, int height)
{
    SourcePixelTags out = frameTags;
    if (!knownMatrix(out.matrix)) out.matrix = containerTags.matrix;
    if (!knownRange(out.range)) out.range = containerTags.range;
    if (!knownTransfer(out.transfer)) out.transfer = containerTags.transfer;
    if (!knownPrimaries(out.primaries)) out.primaries = containerTags.primaries;

    const bool hdr = sourcePixelIsHdrTransfer(out.transfer);
    if (!knownTransfer(out.transfer)) out.transfer = AVCOL_TRC_BT709;
    if (!knownMatrix(out.matrix)) {
        out.matrix = hdr ? AVCOL_SPC_BT2020_NCL
                         : (height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M);
    }
    if (!knownRange(out.range)) {
        out.range = isYuvjFormat(pixelFormat) ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    }
    if (!knownPrimaries(out.primaries)) {
        out.primaries = hdr ? AVCOL_PRI_BT2020 : AVCOL_PRI_BT709;
    }
    return out;
}

SourcePixelSample sampleSourcePixel(const AVFrame& frame, int x, int y,
                                    const SourcePixelTags& tags)
{
    SourcePixelSample out;
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame.format));
    if (!desc || !desc->name || !frame.data[0] || frame.width <= 0 || frame.height <= 0
        || x < 0 || y < 0 || x >= frame.width || y >= frame.height) {
        return out;
    }
    if (desc->flags & AV_PIX_FMT_FLAG_HWACCEL) return out; // transfer to planes first
    out.valid = true;
    out.x = x;
    out.y = y;
    out.width = frame.width;
    out.height = frame.height;
    out.formatName = QString::fromLatin1(desc->name).toUpper();
    out.matrix = tags.matrix;
    out.primaries = tags.primaries;
    out.transfer = tags.transfer;
    out.hdr = sourcePixelIsHdrTransfer(tags.transfer);
    out.fullRange = tags.range == AVCOL_RANGE_JPEG;
    out.bitDepth = qBound(8, desc->comp[0].depth, 16);

    const bool rgb = (desc->flags & AV_PIX_FMT_FLAG_RGB) != 0;
    if (rgb || desc->nb_components <= 2) {
        // Packed/planar RGB and grayscale: report the source component codes.
        const int r = componentCode(frame, *desc, 0, x, y);
        const int g = desc->nb_components >= 3 ? componentCode(frame, *desc, 1, x, y) : r;
        const int b = desc->nb_components >= 3 ? componentCode(frame, *desc, 2, x, y) : r;
        if (r < 0 || g < 0 || b < 0) {
            out.valid = false;
            return out;
        }
        out.r = r;
        out.g = g;
        out.b = b;
        out.hasRgb = true;
        out.yuv = false;
        out.bitDepth = qBound(8, desc->comp[0].depth, 16);
        return out;
    }

    out.yuv = true;
    const int cy = componentCode(frame, *desc, 0, x, y);
    const int cu = componentCode(frame, *desc, 1, x, y);
    const int cv = componentCode(frame, *desc, 2, x, y);
    if (cy < 0 || cu < 0 || cv < 0) {
        out.valid = false;
        return out;
    }
    out.rawY = cy;
    out.rawU = cu;
    out.rawV = cv;
    out.hasYuv = true;
    if (sourcePixelMatrixSupported(tags.matrix) && knownRange(tags.range)) {
        const SourcePixelRgb rgbValues =
            convertYuvToRgb(cy, cu, cv, out.bitDepth, tags.matrix, tags.range);
        out.r = rgbValues.r;
        out.g = rgbValues.g;
        out.b = rgbValues.b;
        out.hasRgb = true;
    }
    return out;
}

QString sourcePixelMatrixName(int matrix)
{
    switch (matrix) {
    case AVCOL_SPC_RGB: return QStringLiteral("RGB");
    case AVCOL_SPC_BT709: return QStringLiteral("BT.709");
    case AVCOL_SPC_FCC: return QStringLiteral("FCC");
    case AVCOL_SPC_BT470BG: return QStringLiteral("BT.601 (PAL)");
    case AVCOL_SPC_SMPTE170M: return QStringLiteral("BT.601");
    case AVCOL_SPC_SMPTE240M: return QStringLiteral("SMPTE 240M");
    case AVCOL_SPC_BT2020_NCL: return QStringLiteral("BT.2020 NCL");
    case AVCOL_SPC_BT2020_CL: return QStringLiteral("BT.2020 CL");
    default: return QStringLiteral("unknown matrix");
    }
}

QString sourcePixelRangeName(int range)
{
    if (range == AVCOL_RANGE_JPEG) return QStringLiteral("Full");
    if (range == AVCOL_RANGE_MPEG) return QStringLiteral("Limited");
    return QStringLiteral("unknown range");
}

QString sourcePixelTransferName(int transfer)
{
    switch (transfer) {
    case AVCOL_TRC_SMPTE2084: return QStringLiteral("PQ");
    case AVCOL_TRC_ARIB_STD_B67: return QStringLiteral("HLG");
    case AVCOL_TRC_BT709: return QStringLiteral("BT.709");
    case AVCOL_TRC_IEC61966_2_1: return QStringLiteral("sRGB");
    default: return QStringLiteral("unknown transfer");
    }
}

} // namespace vcs
