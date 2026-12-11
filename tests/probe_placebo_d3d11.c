// Standalone interop probe: decode the first video frame and sample both
// D3D11VA planes on the same device. No CPU frame transfer is performed.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/mastering_display_metadata.h>
#include "render/placebo_d3d11_input.h"

static enum AVPixelFormat choose_format(AVCodecContext *ctx, const enum AVPixelFormat *formats)
{
    (void) ctx;
    for (; *formats != AV_PIX_FMT_NONE; ++formats)
        if (*formats == AV_PIX_FMT_D3D11)
            return *formats;
    return AV_PIX_FMT_NONE;
}

// A successful receive drains one frame before another packet is submitted.
// On demux EOF, send a single flush packet to release reordered frames.
static int receive_next(AVFormatContext *input, AVCodecContext *decoder,
                        int stream, AVPacket *packet, AVFrame *frame, bool *flushing)
{
    av_frame_unref(frame);
    for (;;) {
        int result = avcodec_receive_frame(decoder, frame);
        if (result != AVERROR(EAGAIN) || *flushing) return result;
        do {
            result = av_read_frame(input, packet);
            if (result < 0) break;
            if (packet->stream_index == stream) break;
            av_packet_unref(packet);
        } while (true);
        if (result == AVERROR_EOF) {
            *flushing = true;
            result = avcodec_send_packet(decoder, NULL);
        } else if (result >= 0) {
            result = avcodec_send_packet(decoder, packet);
            av_packet_unref(packet);
        }
        if (result < 0) return result;
    }
}

static bool read_rgb(ID3D11DeviceContext *ctx, ID3D11Texture2D *rgb,
                     ID3D11Texture2D *staging, unsigned width, unsigned height,
                     uint64_t *sum, unsigned *minimum, unsigned *maximum)
{
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *) staging, (ID3D11Resource *) rgb);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ctx->lpVtbl->Map(ctx, (ID3D11Resource *) staging, 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
    *sum = 0;
    unsigned min = 765, max = 0;
    for (unsigned y = 0; y < height; ++y) {
        const unsigned char *row = (const unsigned char *) mapped.pData + y * mapped.RowPitch;
        for (unsigned x = 0; x < width; ++x) {
            const unsigned value = row[4*x] + row[4*x+1] + row[4*x+2];
            *sum += value;
            if (value < min) min = value;
            if (value > max) max = value;
        }
    }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *) staging, 0);
    if (minimum) *minimum = min;
    if (maximum) *maximum = max;
    return true;
}

static bool dump_rgb(ID3D11DeviceContext *ctx, ID3D11Texture2D *staging,
                     const D3D11_TEXTURE2D_DESC *desc, const char *path)
{
    FILE *file = NULL;
    if (fopen_s(&file, path, "wb") != 0) return false;
    D3D11_MAPPED_SUBRESOURCE mapped;
    bool ok = SUCCEEDED(ctx->lpVtbl->Map(ctx, (ID3D11Resource *) staging, 0, D3D11_MAP_READ, 0, &mapped));
    if (ok) {
        for (unsigned y = 0; y < desc->Height && ok; ++y) {
            const unsigned char *row = (const unsigned char *) mapped.pData + y * mapped.RowPitch;
            ok = fwrite(row, 4, desc->Width, file) == desc->Width;
        }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *) staging, 0);
    }
    return fclose(file) == 0 && ok;
}

int main(int argc, char **argv)
{
    const bool dump_calibrated = argc == 5 && strcmp(argv[3], "--dump-calibrated") == 0;
    const bool dump_p84 = argc == 5 && strcmp(argv[3], "--dump-p84-highlights") == 0;
    const bool dump_vivid = argc == 5 && strcmp(argv[3], "--dump-vivid-statistics") == 0;
    const bool dump_hlg = argc == 5 && strcmp(argv[3], "--dump-auto-hlg") == 0;
    const bool dump_reference = dump_calibrated || dump_p84 || dump_vivid || dump_hlg ||
        (argc == 5 && strcmp(argv[3], "--dump-reference") == 0);
    if (argc < 2 || (argc > 4 && !dump_reference)) return 2;
    const bool require_authored = argc == 4 && strcmp(argv[3], "--require-authored-curve") == 0;
    const bool require_vivid = argc == 4 && strcmp(argv[3], "--require-vivid-statistics") == 0;
    const bool require_rpu = argc == 4 && strcmp(argv[3], "--require-rpu") == 0;
    const bool require_chroma = argc == 4 && strcmp(argv[3], "--require-chroma-siting") == 0;
    if (argc == 4 && !require_authored && !require_vivid && !require_rpu && !require_chroma) return 2;
    bool verified_authored = false;
    char *end = NULL;
    const long frame_count = argc >= 3 ? strtol(argv[2], &end, 10) : 32;
    if ((end && *end) || frame_count < 1 || frame_count > 10000) return 2;
    int result = 1;
    const char *stage = "input";
    AVFormatContext *input = NULL;
    AVCodecContext *decoder = NULL;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    AVBufferRef *device = NULL;
    struct VcsPlaceboD3D11 *bridge = NULL;
    ID3D11Texture2D *rgb = NULL, *staging = NULL;
    if (!packet || !frame || avformat_open_input(&input, argv[1], NULL, NULL) < 0 ||
        avformat_find_stream_info(input, NULL) < 0) goto done;
    const AVCodec *codec = NULL;
    int stream = av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (stream < 0) goto done;
    stage = "D3D11VA decoder initialization";
    if (av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_D3D11VA, NULL, NULL, 0) < 0)
        goto done;
    AVD3D11VADeviceContext *dev = ((AVHWDeviceContext *) device->data)->hwctx;
    dev->BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    decoder = avcodec_alloc_context3(codec);
    if (!decoder || avcodec_parameters_to_context(decoder, input->streams[stream]->codecpar) < 0)
        goto done;
    decoder->get_format = choose_format;
    decoder->hw_device_ctx = av_buffer_ref(device);
    if (!decoder->hw_device_ctx || avcodec_open2(decoder, codec, NULL) < 0) goto done;
    stage = "first hardware frame";
    bool flushing = false;
    if (receive_next(input, decoder, stream, packet, frame, &flushing) < 0) goto done;
    if (frame->format != AV_PIX_FMT_D3D11 || !frame->data[0]) goto done;
    ID3D11Texture2D *texture = (ID3D11Texture2D *) frame->data[0];
    D3D11_TEXTURE2D_DESC desc;
    texture->lpVtbl->GetDesc(texture, &desc);
    const int p010 = desc.Format == DXGI_FORMAT_P010;
    if (!p010 && desc.Format != DXGI_FORMAT_NV12) goto done;
    printf("%s %dx%d, slice %d/%u, bind flags 0x%x\n", p010 ? "P010" : "NV12",
           frame->width, frame->height, (int)(intptr_t) frame->data[1], desc.ArraySize, desc.BindFlags);
    stage = "create caller-owned target";
    bridge = vcs_placebo_d3d11_create(dev->device);
    D3D11_TEXTURE2D_DESC output = {
        .Width = 640, .Height = 360, .MipLevels = 1, .ArraySize = 1,
        .Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc = {.Count = 1},
        .Usage = D3D11_USAGE_DEFAULT,
        .BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
    };
    if (!bridge || FAILED(dev->device->lpVtbl->CreateTexture2D(dev->device, &output, NULL, &rgb)))
        goto done;
    stage = "render consecutive frames into caller-owned target";

    for (int i = 0; i < frame_count; ++i) {
        if (i && receive_next(input, decoder, stream, packet, frame, &flushing) < 0)
            goto done;
        if ((!dump_reference || i == frame_count - 1)
            && !vcs_placebo_d3d11_render(bridge, frame, rgb, false, false, NULL)) {
            fprintf(stderr, "Frame %d failed\n", i + 1);
            goto done;
        }
    }

    // Read back only the finished RGB target for verification.
    stage = "rendered RGB readback";
    output.Usage = D3D11_USAGE_STAGING;
    output.BindFlags = 0;
    output.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->device->lpVtbl->CreateTexture2D(dev->device, &output, NULL, &staging))) goto done;
    ID3D11DeviceContext *ctx = dev->device_context;
    unsigned min, max;
    uint64_t original = 0;
    if (!read_rgb(ctx, rgb, staging, output.Width, output.Height, &original, &min, &max))
        goto done;
    uint64_t sdr_reference = 0;
    if (require_rpu || dump_calibrated) {
        stage = "P8.4 HLG base-layer SDR output";
        if (!vcs_placebo_d3d11_render_cached(bridge, NULL, frame, NULL, rgb, false, false, 5, true, NULL, NULL)
            || !read_rgb(ctx, rgb, staging, output.Width, output.Height, &sdr_reference, NULL, NULL)
            || sdr_reference == original || sdr_reference == 0) goto done;
        printf("SDR reference RGB sum: %llu vs default %llu\n",
               (unsigned long long) sdr_reference, (unsigned long long) original);
    }
    if (dump_p84 || require_rpu) {
        stage = "P8.4 highlight-preserving SDR with RPU";
        VcsHdrDecision decision = {0};
        uint64_t p84 = 0;
        if (!vcs_placebo_d3d11_render_cached(bridge, NULL, frame, NULL, rgb, false, false,
                                             VCS_HDR_TONE_P84_SDR, false, NULL, &decision) ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &p84, NULL, NULL) ||
            p84 == 0 || p84 >= original || decision.metadata != VCS_HDR_METADATA_DOLBY_VISION ||
            decision.tone_map_mode != VCS_HDR_TONE_P84_SDR) goto done;
        printf("P8.4 highlight SDR RGB sum: %llu vs BT.2390 %llu\n",
               (unsigned long long) p84, (unsigned long long) original);
    }
    if (dump_hlg) {
        stage = "automatic HLG SDR render";
        uint64_t hlg_sum = 0;
        if (!vcs_placebo_d3d11_render_cached(bridge, NULL, frame, NULL, rgb, false, true,
                                             VCS_HDR_TONE_HLG_SDR, false, NULL, NULL) ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &hlg_sum, NULL, NULL) ||
            hlg_sum == 0 || hlg_sum >= original) goto done;
    }
    if (dump_reference && !dump_vivid && !dump_rgb(ctx, staging, &output, argv[4])) goto done;
    if (require_rpu) {
        stage = "repeated native SDR operator changes";
        const int modes[] = {4, 2, 0, 3, 1, 2, 4, 0, 1};
        for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
            uint64_t sum = 0;
            const int mode = modes[i];
            if (!vcs_placebo_d3d11_render_cached(bridge, NULL, frame, NULL, rgb,
                                                 false, false, mode, false, NULL, NULL)
                || !read_rgb(ctx, rgb, staging, output.Width, output.Height, &sum, NULL, NULL)
                || !sum || ((mode <= 1) != (sum == original))) goto done;
        }
        puts("PASS: repeated GPU operator changes and BT.2390 restoration");
    }
    printf("RGB sum range: %u..%u\n", min, max);
    if (max == min) goto done;
    printf("PASS: rendered %ld consecutive hardware frames; last RGB output is non-uniform\n", frame_count);
    const bool has_vivid = av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_VIVID) != NULL;
    if ((require_vivid || dump_vivid) && !has_vivid) {
        stage = "expected CUVA side data in the bitstream";
        goto done;
    }
    if (has_vivid) {
        stage = "bitstream CUVA statistics change output";
        uint64_t adapted = 0;
        bool vivid_used = false;
        if (!vcs_placebo_d3d11_render(bridge, frame, rgb, false, true, &vivid_used) || !vivid_used ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &adapted, NULL, NULL))
            goto done;
        printf("Bitstream CUVA RGB sums: %llu with statistics vs %llu without\n",
               (unsigned long long) adapted, (unsigned long long) original);
        if (adapted == original) goto done;
        if (dump_vivid && !dump_rgb(ctx, staging, &output, argv[4])) goto done;
    }
    if (av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS)) {
        const AVFrameSideData *sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
        if (sd->size >= sizeof(AVDynamicHDRPlus)) {
            AVDynamicHDRPlus *metadata = (AVDynamicHDRPlus *) sd->data;
            AVHDRPlusColorTransformParams *window = &metadata->params[0];
            if (window->tone_mapping_flag && window->num_bezier_curve_anchors > 0) {
                stage = "bitstream HDR10+ authored curve affects output";
                uint64_t curve[2] = {0, 0};
                const AVRational knee = window->knee_point_y;
                for (int i = 0; i < 2; ++i) {
                    if (i) window->knee_point_y = (AVRational) {1, 4};
                    if (!vcs_placebo_d3d11_render(bridge, frame, rgb, true, false, NULL) ||
                        !read_rgb(ctx, rgb, staging, output.Width, output.Height, &curve[i], NULL, NULL))
                        goto done;
                }
                window->knee_point_y = knee;
                printf("Bitstream HDR10+ authored curve RGB sums: %llu vs %llu with modified knee\n",
                       (unsigned long long) curve[0], (unsigned long long) curve[1]);
                if (curve[0] == curve[1]) goto done;
                verified_authored = true;
            }
        }
        stage = "bitstream HDR10+ metadata changes output";
        av_frame_remove_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
        uint64_t stripped = 0;
        if (!vcs_placebo_d3d11_render(bridge, frame, rgb, false, false, NULL) ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &stripped, NULL, NULL))
            goto done;
        printf("Bitstream HDR10+ RGB sums: %llu vs %llu without metadata\n",
               (unsigned long long) original, (unsigned long long) stripped);
        if (original == stripped) goto done;
    }
    if (require_authored && !verified_authored) {
        stage = "expected a verified authored HDR10+ curve in the bitstream";
        goto done;
    }
    const bool has_rpu = av_frame_get_side_data(frame, AV_FRAME_DATA_DOVI_METADATA) != NULL;
    if (require_rpu && !has_rpu) {
        stage = "expected parsed Dolby Vision RPU in the bitstream";
        goto done;
    }
    if (has_rpu) {
        stage = "Dolby Vision RPU changes output";
        uint64_t with_rpu = 0, without_rpu = 0;
        if (!vcs_placebo_d3d11_render(bridge, frame, rgb, false, false, NULL) ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &with_rpu, NULL, NULL)) goto done;
        av_frame_remove_side_data(frame, AV_FRAME_DATA_DOVI_METADATA);
        if (!vcs_placebo_d3d11_render(bridge, frame, rgb, false, false, NULL) ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &without_rpu, NULL, NULL)) goto done;
        printf("Dolby Vision RGB sums: %llu with RPU vs %llu without\n",
               (unsigned long long) with_rpu, (unsigned long long) without_rpu);
        if (with_rpu == without_rpu) goto done;
        if (sdr_reference) {
            stage = "P8.4 HLG base-layer SDR output is independent of RPU";
            uint64_t stripped_reference = 0;
            if (!vcs_placebo_d3d11_render_cached(bridge, NULL, frame, NULL, rgb, false, false, 5, true, NULL, NULL)
                || !read_rgb(ctx, rgb, staging, output.Width, output.Height, &stripped_reference, NULL, NULL)
                || stripped_reference != sdr_reference) goto done;
        }
    }
    // Controlled PQ input: hold pixel codes constant and vary only synthetic
    // ST 2094-40 scene metadata. This is not a real HDR10+ conformance sample.
    stage = "synthetic HDR10+ metadata changes output";
    frame->color_trc = AVCOL_TRC_SMPTE2084;
    av_frame_remove_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
    AVDynamicHDRPlus *plus = av_dynamic_hdr_plus_create_side_data(frame);
    if (!plus) goto done;
    plus->num_windows = 1;
    plus->params[0].average_maxrgb = (AVRational) {100, 10000};
    uint64_t sums[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
        for (int c = 0; c < 3; ++c) plus->params[0].maxscl[c] = (AVRational) {i ? 4000 : 400, 10000};
        if (!vcs_placebo_d3d11_render(bridge, frame, rgb, false, false, NULL)) goto done;
        if (!read_rgb(ctx, rgb, staging, output.Width, output.Height, &sums[i], NULL, NULL))
            goto done;
    }
    printf("Synthetic HDR10+ RGB sums: %llu vs %llu\n",
           (unsigned long long) sums[0], (unsigned long long) sums[1]);
    if (sums[0] == sums[1]) goto done;

    // Keep the same decoded texture, vary only its signal-range tag.
    stage = "decoded HDR signal range changes output";
    av_frame_remove_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
    for (int i = 0; i < 2; ++i) {
        frame->color_range = i ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
        if (!vcs_placebo_d3d11_render(bridge, frame, rgb, false, false, NULL) ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &sums[i], NULL, NULL))
            goto done;
    }
    printf("HDR range RGB sums: %llu limited vs %llu full\n",
           (unsigned long long) sums[0], (unsigned long long) sums[1]);
    if (sums[0] == sums[1]) goto done;
    stage = "static mastering luminance changes output";
    frame->color_range = AVCOL_RANGE_MPEG;
    av_frame_remove_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_remove_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    AVMasteringDisplayMetadata *mastering = av_mastering_display_metadata_create_side_data(frame);
    if (!mastering) goto done;
    mastering->has_luminance = 1;
    mastering->min_luminance = (AVRational) {1, 1000};
    for (int i = 0; i < 2; ++i) {
        mastering->max_luminance = (AVRational) {i ? 4000 : 400, 1};
        if (!vcs_placebo_d3d11_render(bridge, frame, rgb, false, false, NULL) ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &sums[i], NULL, NULL))
            goto done;
    }
    printf("Static mastering RGB sums: %llu at 400 nits vs %llu at 4000 nits\n",
           (unsigned long long) sums[0], (unsigned long long) sums[1]);
    if (sums[0] == sums[1]) goto done;
    stage = "chroma siting changes output";
    for (int i = 0; i < 2; ++i) {
        frame->chroma_location = i ? AVCHROMA_LOC_CENTER : AVCHROMA_LOC_TOPLEFT;
        if (!vcs_placebo_d3d11_render(bridge, frame, rgb, false, false, NULL) ||
            !read_rgb(ctx, rgb, staging, output.Width, output.Height, &sums[i], NULL, NULL))
            goto done;
    }
    printf("Chroma siting RGB sums: %llu top-left vs %llu center\n",
           (unsigned long long) sums[0], (unsigned long long) sums[1]);
    // Neutral frames need not respond to chroma siting. Assert only on a
    // designated fixture with enough chroma variation.
    if (require_chroma && sums[0] == sums[1]) goto done;
    result = 0;
done:
    if (result) fprintf(stderr, "FAIL: %s\n", stage);
    if (staging) staging->lpVtbl->Release(staging);
    if (rgb) rgb->lpVtbl->Release(rgb);
    vcs_placebo_d3d11_destroy(bridge);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder);
    av_buffer_unref(&device);
    avformat_close_input(&input);
    return result;
}
