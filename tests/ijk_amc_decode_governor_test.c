#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "ijk_amc_decode_governor.h"
#include "ijk_amc_decode_profile.h"
#include "ijk_amc_packet_dependency.h"

static void test_packet_dependency_classifier(void)
{
    IJKAMCPacketDependency dependency;
    const uint8_t avc_non_reference[] = {0, 0, 0, 1, 0x01, 0x80};
    const uint8_t avc_reference[] = {0, 0, 1, 0x41, 0x80};
    const uint8_t avc_configured[] = {
        0, 0, 1, 0x67, 0x01,
        0, 0, 1, 0x01, 0x80,
    };
    const uint8_t avc_aud[] = {
        0, 0, 1, 0x09, 0xf0,
        0, 0, 1, 0x01, 0x80,
    };
    const uint8_t avc_sei[] = {
        0, 0, 1, 0x06, 0x80,
        0, 0, 1, 0x01, 0x80,
    };
    const uint8_t hevc_non_reference[] = {0, 0, 0, 1, 0x00, 0x01, 0x80};
    const uint8_t hevc_reference[] = {0, 0, 1, 0x02, 0x01, 0x80};
    const uint8_t hevc_irap[] = {0, 0, 1, 0x26, 0x01, 0x80};
    const uint8_t hevc_prefix_sei[] = {
        0, 0, 1, 0x4e, 0x01, 0x80,
        0, 0, 1, 0x00, 0x01, 0x80,
    };
    const uint8_t malformed[] = {0x01, 0x80};

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_AVC,
        avc_non_reference,
        sizeof(avc_non_reference),
        &dependency);
    assert(ijk_amc_packet_dependency_is_disposable(&dependency));
    assert(ijk_amc_packet_dependency_can_drop(&dependency, false));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_AVC,
        avc_reference,
        sizeof(avc_reference),
        &dependency);
    assert(!ijk_amc_packet_dependency_can_drop(&dependency, true));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_AVC,
        avc_configured,
        sizeof(avc_configured),
        &dependency);
    assert(!ijk_amc_packet_dependency_can_drop(&dependency, true));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_AVC,
        avc_aud,
        sizeof(avc_aud),
        &dependency);
    assert(ijk_amc_packet_dependency_can_drop(&dependency, false));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_AVC,
        avc_sei,
        sizeof(avc_sei),
        &dependency);
    assert(!ijk_amc_packet_dependency_can_drop(&dependency, true));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_HEVC,
        hevc_non_reference,
        sizeof(hevc_non_reference),
        &dependency);
    assert(ijk_amc_packet_dependency_can_drop(&dependency, false));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_HEVC,
        hevc_reference,
        sizeof(hevc_reference),
        &dependency);
    assert(!ijk_amc_packet_dependency_can_drop(&dependency, true));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_HEVC,
        hevc_irap,
        sizeof(hevc_irap),
        &dependency);
    assert(!ijk_amc_packet_dependency_can_drop(&dependency, true));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_HEVC,
        hevc_prefix_sei,
        sizeof(hevc_prefix_sei),
        &dependency);
    assert(!ijk_amc_packet_dependency_can_drop(&dependency, true));

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_AVC,
        malformed,
        sizeof(malformed),
        &dependency);
    assert(!ijk_amc_packet_dependency_can_drop(&dependency, true));
}

static void test_cold_start_and_dependency_safety(void)
{
    IJKAMCDecodeGovernor governor;
    unsigned int dropped = 0;
    unsigned int index;

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    assert(fabs(ijk_amc_decode_governor_get_target_rate(&governor) - 30.0) < 0.01);

    for (index = 0; index < 120; ++index) {
        bool key = index % 30 == 0;
        IJKAMCInputAction action =
            ijk_amc_decode_governor_plan_input(
                &governor, key, !key, index / 30.0, 0.0);
        if (action == IJK_AMC_INPUT_DROP_DISPOSABLE)
            dropped++;
        if (key)
            assert(action == IJK_AMC_INPUT_ADMIT);
    }
    assert(dropped >= 55 && dropped <= 60);
}

static void test_output_backpressure_preserves_pacing(void)
{
    IJKAMCDecodeGovernor governor;
    IJKAMCOutputAction action;

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    action = ijk_amc_decode_governor_on_output(
        &governor, 0.000, 0.000, 1000000, false);
    assert(!action.drop);

    /* A full picture queue with video ahead must keep decoder backpressure. */
    action = ijk_amc_decode_governor_on_output(
        &governor, 0.066, 0.000, 1033333, true);
    assert(!action.drop);

    /* Once video is behind, queue pressure may be bypassed to catch up. */
    action = ijk_amc_decode_governor_on_output(
        &governor, 0.100, 0.140, 1066666, true);
    assert(action.drop);

    /* The same small clock error alone is below the late-drop threshold. */
    action = ijk_amc_decode_governor_on_output(
        &governor, 0.133, 0.173, 1099999, false);
    assert(!action.drop);
}

static void emit_stable_window(
    IJKAMCDecodeGovernor *governor,
    int64_t *now_us,
    double *pts)
{
    unsigned int index;

    for (index = 0; index < 70; ++index) {
        *now_us += 33333;
        *pts += 2.0 / 30.0;
        ijk_amc_decode_governor_on_output(
            governor, *pts, *pts - 0.020, *now_us, true);
    }
}

static void test_probe_and_fast_rollback(void)
{
    IJKAMCDecodeGovernor governor;
    int64_t now_us = 1000000;
    double pts = 0.0;
    double probed_rate;
    unsigned int index;

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    emit_stable_window(&governor, &now_us, &pts); /* warm-up */
    emit_stable_window(&governor, &now_us, &pts); /* stable #1 */
    emit_stable_window(&governor, &now_us, &pts); /* stable #2, probe */
    probed_rate = ijk_amc_decode_governor_get_target_rate(&governor);
    assert(probed_rate > 30.0);

    for (index = 0; index < 70; ++index) {
        now_us += 33333;
        pts += 1.0 / 30.0;
        ijk_amc_decode_governor_on_output(
            &governor, pts, pts + 0.700, now_us, false);
    }
    assert(ijk_amc_decode_governor_get_target_rate(&governor) < probed_rate);
}

static void test_one_x_overload_can_reduce_work(void)
{
    IJKAMCDecodeGovernor governor;
    int64_t now_us = 1000000;
    double pts = 0.0;
    unsigned int index;
    unsigned int dropped = 0;

    ijk_amc_decode_governor_init(&governor, 30.0, 1.0, NULL);
    emit_stable_window(&governor, &now_us, &pts); /* warm-up */
    for (index = 0; index < 70; ++index) {
        now_us += 33333;
        pts += 1.0 / 60.0;
        ijk_amc_decode_governor_on_output(
            &governor, pts, pts + 0.300, now_us, false);
    }
    assert(ijk_amc_decode_governor_get_target_rate(&governor) < 30.0);

    for (index = 0; index < 30; ++index) {
        if (ijk_amc_decode_governor_plan_input(
                &governor, false, true, index / 30.0, 0.0) ==
            IJK_AMC_INPUT_DROP_DISPOSABLE) {
            dropped++;
        }
    }
    assert(dropped > 0);
}

static void test_keyframe_recovery(void)
{
    IJKAMCDecodeGovernor governor;
    int64_t now_us = 1000000;
    double pts = 0.0;
    unsigned int index;
    IJKAMCInputAction action;

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    emit_stable_window(&governor, &now_us, &pts);
    for (index = 0; index < 70; ++index) {
        now_us += 33333;
        pts += 1.0 / 60.0;
        ijk_amc_decode_governor_on_output(
            &governor, pts, pts + 1.200, now_us, false);
    }

    action = ijk_amc_decode_governor_plan_input(
        &governor, false, true, 10.0, 12.0);
    assert(action == IJK_AMC_INPUT_DROP_FOR_RECOVERY);
    action = ijk_amc_decode_governor_plan_input(
        &governor, true, false, 11.5, 12.0);
    assert(action == IJK_AMC_INPUT_DROP_FOR_RECOVERY);
    action = ijk_amc_decode_governor_plan_input(
        &governor, true, false, 12.0, 12.0);
    assert(action == IJK_AMC_INPUT_FLUSH_AND_ADMIT);

    /* Streams without packet timestamps must still recover at a keyframe. */
    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    emit_stable_window(&governor, &now_us, &pts);
    for (index = 0; index < 70; ++index) {
        now_us += 33333;
        pts += 1.0 / 60.0;
        ijk_amc_decode_governor_on_output(
            &governor, pts, pts + 1.200, now_us, false);
    }
    action = ijk_amc_decode_governor_plan_input(
        &governor, true, false, NAN, 12.0);
    assert(action == IJK_AMC_INPUT_FLUSH_AND_ADMIT);
}

static void test_profile_round_trip(const char *directory)
{
    const char *key = "codec.hevc|main10|3840x2160|device-build";
    IJKAMCDecodeProfile saved = {42.0, 48.0, 7};
    IJKAMCDecodeProfile loaded = {0};

    assert(ijk_amc_decode_profile_save(directory, key, &saved) == 0);
    assert(ijk_amc_decode_profile_load(directory, key, &loaded) == 1);
    assert(fabs(loaded.stable_rate - saved.stable_rate) < 0.001);
    assert(fabs(loaded.unstable_rate - saved.unstable_rate) < 0.001);
    assert(loaded.stable_observations == saved.stable_observations);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    test_packet_dependency_classifier();
    test_cold_start_and_dependency_safety();
    test_output_backpressure_preserves_pacing();
    test_probe_and_fast_rollback();
    test_one_x_overload_can_reduce_work();
    test_keyframe_recovery();
    test_profile_round_trip(argv[1]);
    puts("ijk_amc_decode_governor_test: ok");
    return 0;
}
