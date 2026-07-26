/*
 * ijk_dolby_vision.c
 *
 * Dolby Vision stream signalling helpers for Android MediaCodec.
 *
 * This file is part of ijkPlayer.
 */

#include "ijk_dolby_vision.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "libavcodec/version.h"

#if LIBAVCODEC_VERSION_MAJOR >= 60
#include "libavutil/dovi_meta.h"
#endif

int ijk_dovi_profile_to_android(int profile)
{
    /*
     * Android's DolbyVisionProfile* constants are powers of two whose bit
     * index is the Dolby Vision profile number (profile 5 == 0x20,
     * profile 8 == 0x100).
     */
    if (profile < 0 || profile > 10)
        return 0;

    return 1 << profile;
}

int ijk_dovi_level_to_android(int level)
{
    /*
     * Android's DolbyVisionLevel* constants use levels 1..13 as consecutive
     * bits. Level 13 is not named on every API level but is still 0x1000.
     */
    if (level < 1 || level > 13)
        return 0;

    return 1 << (level - 1);
}

bool ijk_dovi_is_supported_hevc_profile(int profile)
{
    return profile == 5 || profile == 8;
}

bool ijk_dovi_is_base_layer_compatible(const IJKDolbyVisionConfig *config)
{
    if (!config)
        return false;

    /*
     * Profile 8 carries a backward-compatible HEVC base layer. Require both
     * an actual base layer and a non-zero compatibility id so that malformed
     * or unsignalled streams are never silently treated as regular HEVC.
     */
    return config->profile == 8 &&
           (config->flags & IJK_DOVI_FLAG_BL_PRESENT) != 0 &&
           config->bl_compatibility_id != 0;
}

int ijk_dovi_config_from_codecpar(const AVCodecParameters *codecpar,
                                  IJKDolbyVisionConfig *config)
{
    if (!codecpar || !config)
        return -1;

    memset(config, 0, sizeof(*config));

    if (codecpar->codec_id != AV_CODEC_ID_HEVC)
        return 0;

#if LIBAVCODEC_VERSION_MAJOR >= 60
    for (int i = 0; i < codecpar->nb_coded_side_data; ++i) {
        const AVPacketSideData *side_data = &codecpar->coded_side_data[i];
        const AVDOVIDecoderConfigurationRecord *dovi;

        if (side_data->type != AV_PKT_DATA_DOVI_CONF)
            continue;

        if (!side_data->data ||
            side_data->size < sizeof(AVDOVIDecoderConfigurationRecord))
            return -1;

        dovi = (const AVDOVIDecoderConfigurationRecord *)side_data->data;
        config->version_major = dovi->dv_version_major;
        config->version_minor = dovi->dv_version_minor;
        config->profile = dovi->dv_profile;
        config->level = dovi->dv_level;
        config->android_profile = ijk_dovi_profile_to_android(config->profile);
        config->android_level = ijk_dovi_level_to_android(config->level);
        config->flags =
            (dovi->rpu_present_flag ? IJK_DOVI_FLAG_RPU_PRESENT : 0) |
            (dovi->el_present_flag  ? IJK_DOVI_FLAG_EL_PRESENT  : 0) |
            (dovi->bl_present_flag  ? IJK_DOVI_FLAG_BL_PRESENT  : 0);
        config->bl_compatibility_id = dovi->dv_bl_signal_compatibility_id;
        config->metadata_compression = dovi->dv_md_compression;
        config->supported_hevc_profile =
            ijk_dovi_is_supported_hevc_profile(config->profile);
        config->base_layer_compatible =
            ijk_dovi_is_base_layer_compatible(config);

        snprintf(config->codecs, sizeof(config->codecs),
                 "dvhe.%02d.%02d", config->profile, config->level);
        return 1;
    }
#endif

    return 0;
}
