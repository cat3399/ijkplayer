#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "ijk_amc_capacity_estimator.h"
#include "ijk_amc_decode_governor.h"
#include "ijk_amc_decode_profile.h"
#include "ijk_amc_packet_dependency.h"
#include "ijk_playback_rate.h"
#include "ijk_video_frame_release_control.h"
#include "ijk_video_frame_selector.h"

static void test_playback_rate_commit_epochs(void)
{
    IJKPlaybackRateCoordinator coordinator;
    IJKPlaybackRateRequest request;
    IJKPlaybackRateRequest stale;

    ijk_playback_rate_init(&coordinator, 1.0f);
    assert(fabs(ijk_playback_rate_get_effective(&coordinator) - 1.0f) <
           0.001f);
    assert(ijk_playback_rate_request(&coordinator, 2.0f));
    request = ijk_playback_rate_requested(&coordinator);
    assert(ijk_playback_rate_commit(&coordinator, request, 1.95f));
    assert(fabs(ijk_playback_rate_get_effective(&coordinator) - 1.95f) <
           0.001f);

    stale = request;
    assert(ijk_playback_rate_request(&coordinator, 1.5f));
    assert(!ijk_playback_rate_commit(&coordinator, stale, 2.0f));
    assert(fabs(ijk_playback_rate_get_effective(&coordinator) - 1.95f) <
           0.001f);
    request = ijk_playback_rate_requested(&coordinator);
    assert(ijk_playback_rate_commit(&coordinator, request, 1.5f));
    assert(!ijk_playback_rate_request(&coordinator, 1.5f));
}

static void test_packet_dependency_classifier(void)
{
    IJKAMCPacketDependency dependency;
    const uint8_t avc_non_reference[] = {0, 0, 0, 1, 0x01, 0x80};
    const uint8_t avc_reference[] = {0, 0, 1, 0x41, 0x80};
    const uint8_t hevc_non_reference[] = {
        0, 0, 0, 1, 0x00, 0x01, 0x80,
    };
    const uint8_t hevc_reference[] = {0, 0, 1, 0x02, 0x01, 0x80};

    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_AVC,
        avc_non_reference,
        sizeof(avc_non_reference),
        &dependency);
    assert(ijk_amc_packet_dependency_can_drop(&dependency, false));
    ijk_amc_packet_dependency_analyze_annexb(
        IJK_AMC_NAL_CODEC_AVC,
        avc_reference,
        sizeof(avc_reference),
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
}

static void assert_selector_case(
    double source_rate,
    double playback_rate,
    double target_rate,
    unsigned int frame_count,
    unsigned int expected_kept,
    unsigned int tolerance)
{
    IJKVideoFrameSelector selector;
    unsigned int kept = 0;
    unsigned int dropped = 0;
    unsigned int consecutive = 0;
    unsigned int maximum_consecutive = 0;
    unsigned int index;

    ijk_video_frame_selector_init(&selector);
    for (index = 0; index < frame_count; ++index) {
        bool drop = ijk_video_frame_selector_should_drop(
            &selector,
            1,
            index / source_rate,
            source_rate,
            target_rate,
            playback_rate);
        if (drop) {
            dropped++;
            consecutive++;
            if (consecutive > maximum_consecutive)
                maximum_consecutive = consecutive;
        } else {
            kept++;
            consecutive = 0;
        }
    }
    assert(kept + dropped == frame_count);
    assert(kept + tolerance >= expected_kept);
    assert(kept <= expected_kept + tolerance);
    assert(maximum_consecutive <= 4);
}

static void test_codec_independent_frame_selector(void)
{
    IJKVideoFrameSelector selector;

    assert_selector_case(30.0, 2.0, 30.0, 120, 60, 2);
    assert_selector_case(30.0, 1.5, 36.0, 90, 72, 2);
    assert_selector_case(60.0, 1.0, 50.0, 120, 100, 2);

    ijk_video_frame_selector_init(&selector);
    assert(!ijk_video_frame_selector_should_drop(
        &selector, 1, 0.0, 30.0, 30.0, 2.0));
    (void)ijk_video_frame_selector_should_drop(
        &selector, 1, 1.0 / 30.0, 30.0, 30.0, 2.0);
    assert(!ijk_video_frame_selector_should_drop(
        &selector, 2, 10.0, 30.0, 30.0, 2.0));
}

static void test_deadline_release_control(void)
{
    IJKVideoFrameReleaseControl control;
    IJKVideoFrameReleaseDecision decision;

    ijk_video_frame_release_control_init(&control);
    decision = ijk_video_frame_release_control_plan(
        &control, 1, 1000000, 1020000, false);
    assert(decision.action == IJK_VIDEO_FRAME_RELEASE_WAIT);
    assert(decision.wait_us == 20000);

    decision = ijk_video_frame_release_control_plan(
        &control, 1, 1000000, 1100000, true);
    assert(decision.action == IJK_VIDEO_FRAME_RELEASE_WAIT);
    assert(decision.wait_us == 50000);

    decision = ijk_video_frame_release_control_plan(
        &control, 1, 1000000, 1040000, true);
    assert(decision.action == IJK_VIDEO_FRAME_RELEASE_AT_TIME);
    assert(decision.render_time_ns == 1040000000LL);

    decision = ijk_video_frame_release_control_plan(
        &control, 2, 2000000, 2000000, true);
    assert(decision.action == IJK_VIDEO_FRAME_RELEASE_NOW);
}

static void test_uniform_input_admission(void)
{
    IJKAMCDecodeGovernor governor;
    unsigned int dropped = 0;
    unsigned int consecutive = 0;
    unsigned int maximum_consecutive = 0;
    unsigned int index;

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 30.0) <
        0.01);
    for (index = 0; index < 120; ++index) {
        bool key = index % 30 == 0;
        IJKAMCInputAction action = ijk_amc_decode_governor_plan_input(
            &governor, key, !key, index / 30.0, 0.0);
        if (action == IJK_AMC_INPUT_DROP_DISPOSABLE) {
            dropped++;
            consecutive++;
            if (consecutive > maximum_consecutive)
                maximum_consecutive = consecutive;
        } else {
            consecutive = 0;
        }
        if (key)
            assert(action == IJK_AMC_INPUT_ADMIT);
    }
    assert(dropped >= 54 && dropped <= 60);
    assert(maximum_consecutive <= 1);
}

static IJKAMCOutputAction emit_governor_window(
    IJKAMCDecodeGovernor *governor,
    int64_t *now_us,
    double *pts,
    double decoder_rate,
    double media_speed,
    int64_t queue_wait_us)
{
    IJKAMCOutputAction action = {0};
    int64_t interval_us =
        (int64_t)llround(1000000.0 / decoder_rate);
    unsigned int index;

    for (index = 0; index < 1000; ++index) {
        *now_us += interval_us;
        *pts += media_speed * interval_us / 1000000.0;
        ijk_amc_decode_governor_on_input_submitted(
            governor, *now_us);
        ijk_amc_decode_governor_on_decoder_output(
            governor, *now_us);
        action = ijk_amc_decode_governor_on_output(
            governor,
            *pts,
            *pts,
            *now_us,
            true,
            queue_wait_us);
        if (action.assessment != IJK_AMC_CAPACITY_NONE)
            return action;
    }
    assert(!"capacity window did not complete");
    return action;
}

static void test_stable_decoder_probes_once_upward(void)
{
    IJKAMCDecodeGovernor governor;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;
    unsigned int index;

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    action = emit_governor_window(
        &governor, &now_us, &pts, 30.0, 2.0, 0);
    assert(action.assessment == IJK_AMC_CAPACITY_WARMUP);
    for (index = 0; index < 3; ++index) {
        action = emit_governor_window(
            &governor, &now_us, &pts, 30.0, 2.0, 0);
        assert(action.assessment == IJK_AMC_CAPACITY_STABLE);
    }
    assert(action.target_changed);
    assert(fabs(action.target_rate - 36.0) < 0.01);
}

static void test_picture_queue_wait_preserves_positive_evidence(void)
{
    IJKAMCDecodeGovernor governor;
    IJKAMCDecodeProfile profile;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;
    unsigned int index;

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    action = emit_governor_window(
        &governor, &now_us, &pts, 30.0, 2.0, 10000);
    assert(action.assessment == IJK_AMC_CAPACITY_WARMUP);
    for (index = 0; index < 3; ++index) {
        action = emit_governor_window(
            &governor, &now_us, &pts, 30.0, 2.0, 10000);
        assert(action.assessment == IJK_AMC_CAPACITY_STABLE);
    }
    assert(action.target_changed);
    assert(fabs(action.target_rate - 36.0) < 0.01);

    for (index = 0; index < 3; ++index) {
        action = emit_governor_window(
            &governor, &now_us, &pts, 20.0, 1.0, 10000);
        assert(action.assessment == IJK_AMC_CAPACITY_CONSTRAINED);
    }
    assert(action.target_changed);
    assert(fabs(action.target_rate - 30.0) < 0.01);

    ijk_amc_decode_governor_get_profile(&governor, &profile);
    assert(fabs(profile.sustained_rate - 30.0) < 0.01);
    assert(fabs(profile.upper_bound_rate - 36.0) < 0.01);
}

static IJKAMCCapacityResult emit_estimator_window(
    IJKAMCCapacityEstimator *estimator,
    int64_t *now_us,
    double *pts,
    uint64_t *admitted,
    double target_rate,
    double required_rate,
    double playback_rate,
    double decoder_rate,
    double admitted_rate,
    double media_speed,
    double master_clock_offset)
{
    IJKAMCCapacityResult result = {0};
    int64_t interval_us =
        (int64_t)llround(1000000.0 / decoder_rate);
    double admission_phase = 0.0;
    unsigned int index;

    for (index = 0; index < 1000; ++index) {
        *now_us += interval_us;
        *pts += media_speed * interval_us / 1000000.0;
        admission_phase += admitted_rate / decoder_rate;
        while (admission_phase >= 1.0) {
            (*admitted)++;
            admission_phase -= 1.0;
        }
        result = ijk_amc_capacity_estimator_observe(
            estimator,
            target_rate,
            required_rate,
            playback_rate,
            *pts,
            *pts + master_clock_offset,
            *now_us,
            true,
            0,
            *admitted);
        if (result.assessment != IJK_AMC_CAPACITY_NONE)
            return result;
    }
    assert(!"capacity window did not complete");
    return result;
}

static void test_decoder_evidence_is_independent_of_presentation(void)
{
    IJKAMCCapacityEstimator estimator;
    IJKAMCCapacityResult result;
    int64_t now_us = 1000000;
    double pts = 0.0;
    uint64_t admitted = 0;
    unsigned int index;

    ijk_amc_capacity_estimator_init(&estimator, 30.0, NULL);
    result = emit_estimator_window(
        &estimator, &now_us, &pts, &admitted,
        30.0, 60.0, 2.0, 30.0, 30.0, 1.5, 1.2);
    assert(result.assessment == IJK_AMC_CAPACITY_WARMUP);
    for (index = 0; index < 3; ++index) {
        result = emit_estimator_window(
            &estimator, &now_us, &pts, &admitted,
            30.0, 60.0, 2.0, 30.0, 30.0, 1.5, 1.2);
        assert(result.assessment == IJK_AMC_CAPACITY_STABLE);
    }
    assert(result.measured_media_rate < 1.6);
    assert(result.wall_lateness > 0.5);
    assert(result.target_changed);
    assert(fabs(result.target_rate - 36.0) < 0.01);
}

static void test_first_failure_closes_discovery(void)
{
    IJKAMCDecodeProfile cached = {
        .sustained_rate = 30.0,
        .fallback_rate = 24.0,
        .sustained_observations = 3,
    };
    IJKAMCDecodeProfile current;
    IJKAMCCapacityEstimator estimator;
    IJKAMCCapacityResult result;
    int64_t now_us = 1000000;
    double pts = 0.0;
    uint64_t admitted = 0;

    ijk_amc_capacity_estimator_init(&estimator, 30.0, &cached);
    result = emit_estimator_window(
        &estimator, &now_us, &pts, &admitted,
        36.0, 60.0, 2.0, 15.0, 36.0, 0.8, 0.0);
    assert(result.assessment == IJK_AMC_CAPACITY_WARMUP);
    result = emit_estimator_window(
        &estimator, &now_us, &pts, &admitted,
        36.0, 60.0, 2.0, 15.0, 36.0, 0.8, 0.0);
    assert(result.assessment == IJK_AMC_CAPACITY_OVERLOAD);
    assert(result.target_changed);
    assert(fabs(result.target_rate - 30.0) < 0.01);
    assert(result.profile_changed);

    ijk_amc_capacity_estimator_get_profile(&estimator, &current);
    assert(fabs(current.sustained_rate - 30.0) < 0.01);
    assert(current.upper_bound_rate >= 35.0);

    now_us += 1000000;
    ijk_amc_capacity_estimator_reset(
        &estimator, now_us, admitted);
    result = emit_estimator_window(
        &estimator, &now_us, &pts, &admitted,
        30.0, 60.0, 2.0, 30.0, 30.0, 2.0, 0.0);
    assert(result.assessment == IJK_AMC_CAPACITY_WARMUP);
    (void)emit_estimator_window(
        &estimator, &now_us, &pts, &admitted,
        30.0, 60.0, 2.0, 30.0, 30.0, 2.0, 0.0);
    (void)emit_estimator_window(
        &estimator, &now_us, &pts, &admitted,
        30.0, 60.0, 2.0, 30.0, 30.0, 2.0, 0.0);
    result = emit_estimator_window(
        &estimator, &now_us, &pts, &admitted,
        30.0, 60.0, 2.0, 30.0, 30.0, 2.0, 0.0);
    assert(!result.target_changed);
    assert(fabs(result.target_rate - 30.0) < 0.01);
}

static void test_capability_is_not_playback_rate_specific(void)
{
    IJKAMCDecodeProfile cached = {
        .sustained_rate = 48.0,
        .fallback_rate = 42.0,
        .upper_bound_rate = 54.0,
        .sustained_observations = 8,
        .upper_bound_observations = 1,
    };
    IJKAMCCapacityEstimator estimator;
    IJKAMCDecodeGovernor governor;

    ijk_amc_capacity_estimator_init(&estimator, 60.0, NULL);
    assert(fabs(ijk_amc_capacity_estimator_initial_target(
                    &estimator, 15.0) - 15.0) < 0.01);

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, &cached);
    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 48.0) <
        0.01);
    ijk_amc_decode_governor_set_playback_rate(&governor, 1.0);
    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 30.0) <
        0.01);
    ijk_amc_decode_governor_set_playback_rate(&governor, 2.0);
    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 48.0) <
        0.01);
}

static void test_stall_recovery_is_separate_from_overload(void)
{
    IJKAMCDecodeGovernor governor;
    int64_t now_us = 1000000;

    ijk_amc_decode_governor_init(&governor, 30.0, 1.0, NULL);
    ijk_amc_decode_governor_on_input_submitted(&governor, now_us);
    ijk_amc_decode_governor_on_input_submitted(&governor, now_us + 1000);
    ijk_amc_decode_governor_on_input_submitted(&governor, now_us + 2000);
    assert(!ijk_amc_decode_governor_check_stall(
        &governor, now_us + 3000000, true));
    assert(ijk_amc_decode_governor_check_stall(
        &governor, now_us + 3000000, false));
    assert(ijk_amc_decode_governor_recovery_pending(&governor));
    assert(ijk_amc_decode_governor_plan_input(
        &governor, false, true, 0.0, 0.0) ==
        IJK_AMC_INPUT_DROP_FOR_RECOVERY);
    assert(ijk_amc_decode_governor_plan_input(
        &governor, true, false, 0.0, 0.0) ==
        IJK_AMC_INPUT_FLUSH_AND_ADMIT);
}

static void test_profile_round_trip(const char *directory)
{
    const char *key = "device|codec.hevc|3840x2160|fps=30";
    IJKAMCDecodeProfile saved = {
        .sustained_rate = 48.0,
        .fallback_rate = 42.0,
        .upper_bound_rate = 54.0,
        .sustained_observations = 7,
        .upper_bound_observations = 2,
    };
    IJKAMCDecodeProfile loaded = {0};

    assert(ijk_amc_decode_profile_save(directory, key, &saved) == 0);
    assert(ijk_amc_decode_profile_load(directory, key, &loaded) == 1);
    assert(fabs(loaded.sustained_rate - saved.sustained_rate) < 0.001);
    assert(fabs(loaded.fallback_rate - saved.fallback_rate) < 0.001);
    assert(fabs(loaded.upper_bound_rate - saved.upper_bound_rate) < 0.001);
    assert(loaded.sustained_observations == saved.sustained_observations);
    assert(loaded.upper_bound_observations == saved.upper_bound_observations);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    test_playback_rate_commit_epochs();
    test_packet_dependency_classifier();
    test_codec_independent_frame_selector();
    test_deadline_release_control();
    test_uniform_input_admission();
    test_stable_decoder_probes_once_upward();
    test_picture_queue_wait_preserves_positive_evidence();
    test_decoder_evidence_is_independent_of_presentation();
    test_first_failure_closes_discovery();
    test_capability_is_not_playback_rate_specific();
    test_stall_recovery_is_separate_from_overload();
    test_profile_round_trip(argv[1]);
    puts("ijk_amc_decode_governor_test: ok");
    return 0;
}
