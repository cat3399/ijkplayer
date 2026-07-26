#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "libavutil/dovi_meta.h"
#include "h264_nal.h"
#include "ijk_dolby_vision.h"

static AVCodecParameters make_codecpar(
    AVDOVIDecoderConfigurationRecord *record,
    AVPacketSideData *side_data)
{
    AVCodecParameters codecpar;
    memset(&codecpar, 0, sizeof(codecpar));
    memset(side_data, 0, sizeof(*side_data));

    side_data->type = AV_PKT_DATA_DOVI_CONF;
    side_data->data = (uint8_t *)record;
    side_data->size = sizeof(*record);
    codecpar.codec_id = AV_CODEC_ID_HEVC;
    codecpar.coded_side_data = side_data;
    codecpar.nb_coded_side_data = 1;
    return codecpar;
}

static void test_profile_5(void)
{
    AVDOVIDecoderConfigurationRecord record = {
        .dv_version_major = 1,
        .dv_version_minor = 0,
        .dv_profile = 5,
        .dv_level = 6,
        .rpu_present_flag = 1,
        .el_present_flag = 0,
        .bl_present_flag = 1,
        .dv_bl_signal_compatibility_id = 0,
    };
    AVPacketSideData side_data;
    AVCodecParameters codecpar = make_codecpar(&record, &side_data);
    IJKDolbyVisionConfig config;

    assert(ijk_dovi_config_from_codecpar(&codecpar, &config) == 1);
    assert(config.profile == 5);
    assert(config.level == 6);
    assert(config.android_profile == 32);
    assert(config.android_level == 32);
    assert(config.flags ==
           (IJK_DOVI_FLAG_RPU_PRESENT | IJK_DOVI_FLAG_BL_PRESENT));
    assert(config.supported_hevc_profile);
    assert(!config.base_layer_compatible);
    assert(strcmp(config.codecs, "dvhe.05.06") == 0);
}

static void test_profile_8_4(void)
{
    AVDOVIDecoderConfigurationRecord record = {
        .dv_version_major = 1,
        .dv_version_minor = 0,
        .dv_profile = 8,
        .dv_level = 4,
        .rpu_present_flag = 1,
        .el_present_flag = 0,
        .bl_present_flag = 1,
        .dv_bl_signal_compatibility_id = 4,
    };
    AVPacketSideData side_data;
    AVCodecParameters codecpar = make_codecpar(&record, &side_data);
    IJKDolbyVisionConfig config;

    assert(ijk_dovi_config_from_codecpar(&codecpar, &config) == 1);
    assert(config.profile == 8);
    assert(config.level == 4);
    assert(config.android_profile == 256);
    assert(config.android_level == 8);
    assert(config.supported_hevc_profile);
    assert(config.base_layer_compatible);
    assert(config.bl_compatibility_id == 4);
    assert(strcmp(config.codecs, "dvhe.08.04") == 0);
}

static void test_rejects_malformed_side_data(void)
{
    AVDOVIDecoderConfigurationRecord record = {0};
    AVPacketSideData side_data;
    AVCodecParameters codecpar = make_codecpar(&record, &side_data);
    IJKDolbyVisionConfig config;

    side_data.size = 1;
    assert(ijk_dovi_config_from_codecpar(&codecpar, &config) == -1);
}

static void test_non_dolby_stream(void)
{
    AVCodecParameters codecpar;
    IJKDolbyVisionConfig config;
    memset(&codecpar, 0, sizeof(codecpar));
    codecpar.codec_id = AV_CODEC_ID_HEVC;

    assert(ijk_dovi_config_from_codecpar(&codecpar, &config) == 0);
}

static void test_rpu_survives_annex_b_conversion(void)
{
    /*
     * MediaCodec consumes Annex-B HEVC. ijkplayer's converter must replace
     * only the length prefixes and leave Dolby Vision NAL type 62 untouched.
     */
    static const uint8_t rpu[] = {
        0x7c, 0x01, 0x19, 0x08, 0x09, 0x08, 0x40, 0x61,
    };
    static const uint8_t slice[] = {
        0x02, 0x01, 0xaa, 0xbb,
    };
    uint8_t packet[] = {
        0x00, 0x00, 0x00, sizeof(rpu),
        0x7c, 0x01, 0x19, 0x08, 0x09, 0x08, 0x40, 0x61,
        0x00, 0x00, 0x00, sizeof(slice),
        0x02, 0x01, 0xaa, 0xbb,
    };
    H264ConvertState state = {0};

    convert_h264_to_annexb(packet, sizeof(packet), 4, &state);

    assert(memcmp(packet, "\x00\x00\x00\x01", 4) == 0);
    assert(memcmp(packet + 4, rpu, sizeof(rpu)) == 0);
    assert(((packet[4] >> 1) & 0x3f) == 62);
    assert(memcmp(packet + 4 + sizeof(rpu),
                  "\x00\x00\x00\x01", 4) == 0);
    assert(memcmp(packet + 8 + sizeof(rpu), slice, sizeof(slice)) == 0);
}

static void reference_static_helpers(void)
{
    /*
     * h264_nal.h contains static helpers. Exercise the other helper so the
     * host test remains warning-clean under -Werror.
     */
    const uint8_t empty_avcc[] = {1, 0, 0, 0, 3, 0xe0, 0};
    uint8_t output[1] = {0};
    size_t output_size = 0;
    size_t nal_size = 0;

    assert(convert_sps_pps(empty_avcc, sizeof(empty_avcc),
                           output, sizeof(output),
                           &output_size, &nal_size) == 0);
    assert(output_size == 0);
    assert(nal_size == 4);
}

int main(void)
{
    test_profile_5();
    test_profile_8_4();
    test_rejects_malformed_side_data();
    test_non_dolby_stream();
    test_rpu_survives_annex_b_conversion();
    reference_static_helpers();
    puts("Dolby Vision native signalling tests passed");
    return 0;
}
