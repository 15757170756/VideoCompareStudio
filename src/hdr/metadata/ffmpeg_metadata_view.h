#pragma once

#include <libavutil/ambient_viewing_environment.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/frame.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/hdr_dynamic_vivid_metadata.h>
#include <libavutil/mastering_display_metadata.h>
#include <stdbool.h>

static inline bool vcs_hdr_has_size(const AVFrameSideData *side, size_t size)
{
    return side && side->data && side->size >= size;
}

// Shared by the native renderer and the snapshot extractor. Only side data
// owned by the decoded frame is borrowed here, never packet or pixel buffers.
static inline const AVFrameSideData *vcs_hdr_side_data(
    const AVFrame *frame, enum AVFrameSideDataType type, size_t size)
{
    const AVFrameSideData *side = frame ? av_frame_get_side_data(frame, type) : NULL;
    return vcs_hdr_has_size(side, size) ? side : NULL;
}
