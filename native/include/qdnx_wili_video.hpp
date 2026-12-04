#pragma once

#include <mpv/client.h>
#include <mpv/render.h>

namespace qdnx {

// MPVCore::init at wiliwili 88e5876: use the profile only on client API 2.2+.
// The Deko3D port in this NRO is API 2.1. These affect local output work,
// not the dimensions/bitrate of the original file or the chosen cloud stream.
template<class Set>
int wiliFastOutput(unsigned long api, Set set) {
    if (api >= MPV_MAKE_VERSION(2, 2)) return set("profile", "fast");
    constexpr const char* legacy[][2] = {
        {"scale", "bilinear"}, {"dscale", "bilinear"}, {"dither", "no"},
        {"correct-downscaling", "no"}, {"linear-downscaling", "no"}, {"sigmoid-upscaling", "no"},
        {"hdr-compute-peak", "no"}, {"allow-delayed-peak-detect", "yes"}
    };
    for (const auto& pair : legacy) {
        const int rc = set(pair[0], pair[1]);
        if (rc < 0) return rc;
    }
    return 0;
}

// Diagnostics only; do not gate wiliwili's direct-to-swapchain draw on this flag.
constexpr bool newMoviePicture(bool pending, bool known, const mpv_render_frame_info& info) {
    return pending && known && (info.flags & MPV_RENDER_FRAME_INFO_PRESENT) &&
           !(info.flags & (MPV_RENDER_FRAME_INFO_REDRAW | MPV_RENDER_FRAME_INFO_REPEAT));
}

}
