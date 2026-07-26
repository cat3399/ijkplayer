/*
 * ijk_dolby_vision.h
 *
 * Dolby Vision stream signalling helpers for Android MediaCodec.
 *
 * This file is part of ijkPlayer.
 */

#ifndef IJKPLAYER_ANDROID_PIPELINE__IJK_DOLBY_VISION_H
#define IJKPLAYER_ANDROID_PIPELINE__IJK_DOLBY_VISION_H

#include <stdbool.h>

#include "libavcodec/codec_par.h"

#define IJK_DOVI_FLAG_RPU_PRESENT 0x01
#define IJK_DOVI_FLAG_EL_PRESENT  0x02
#define IJK_DOVI_FLAG_BL_PRESENT  0x04

typedef struct IJKDolbyVisionConfig {
    int version_major;
    int version_minor;
    int profile;
    int level;
    int android_profile;
    int android_level;
    int flags;
    int bl_compatibility_id;
    int metadata_compression;
    bool supported_hevc_profile;
    bool base_layer_compatible;
    char codecs[16];
} IJKDolbyVisionConfig;

/*
 * Returns 1 when valid Dolby Vision configuration side data was found,
 * 0 when the stream is not signalled as Dolby Vision, and -1 for malformed
 * Dolby Vision side data.
 */
int ijk_dovi_config_from_codecpar(const AVCodecParameters *codecpar,
                                  IJKDolbyVisionConfig *config);

int ijk_dovi_profile_to_android(int profile);
int ijk_dovi_level_to_android(int level);
bool ijk_dovi_is_supported_hevc_profile(int profile);
bool ijk_dovi_is_base_layer_compatible(const IJKDolbyVisionConfig *config);

#endif
