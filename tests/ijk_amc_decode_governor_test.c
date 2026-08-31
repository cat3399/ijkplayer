#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>

#include "ijk_amc_decode_governor.h"
#include "ijk_amc_decode_profile.h"
#include "ijk_amc_packet_dependency.h"
#include "ijk_video_telemetry.h"

static void test_packet_dependency_classifier(void)
{
    IJKAMCPacketDependency dependency;
    const uint8_t avc_non_reference[] = {0, 0, 0, 1, 0x01, 0x80};
    const uint8_t avc_reference[] = {0, 0, 1, 0x41, 0x80};
    const uint8_t avc_configured[] = {
        0, 0, 1, 0x67, 0x01,
        0, 0, 1, 0x01, 0x80,
    };
    const uint8_t hevc_non_reference[] = {
        0, 0, 0, 1, 0x00, 0x01, 0x80,
    };
    const uint8_t hevc_reference[] = {0, 0, 1, 0x02, 0x01, 0x80};
    const uint8_t hevc_irap[] = {0, 0, 1, 0x26, 0x01, 0x80};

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
        IJK_AMC_NAL_CODEC_AVC,
        avc_configured,
        sizeof(avc_configured),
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
}

static void test_presentation_telemetry(void)
{
    IJKVideoPresentationTelemetry telemetry;
    IJKVideoPresentationSnapshot baseline;
    IJKVideoPresentationSnapshot current;
    double p95;

    ijk_video_telemetry_init(&telemetry);
    ijk_video_telemetry_snapshot(&telemetry, &baseline);
    ijk_video_telemetry_record_presentation(
        &telemetry, 1, 0, 1000000);
    ijk_video_telemetry_record_presentation(
        &telemetry, 1, 0, 1010000); /* duplicate refresh */
    ijk_video_telemetry_record_presentation(
        &telemetry, 1, 33333, 1033333);
    ijk_video_telemetry_record_late_drop(&telemetry);
    ijk_video_telemetry_snapshot(&telemetry, &current);

    assert(current.presented_frames == 2);
    assert(current.presentation_intervals == 1);
    assert(current.late_drops == 1);
    p95 = ijk_video_telemetry_interval_percentile(
        &current, &baseline, 0.95);
    assert(p95 >= 0.033 && p95 <= 0.0371);
    ijk_video_telemetry_reset(&telemetry);
    ijk_video_telemetry_snapshot(&telemetry, &current);
    assert(current.presented_frames == 0);
    assert(current.presentation_intervals == 0);
}

typedef struct TelemetryThreadContext {
    IJKVideoPresentationTelemetry telemetry;
    atomic_bool done;
} TelemetryThreadContext;

static void *telemetry_writer_thread(void *opaque)
{
    TelemetryThreadContext *context = opaque;
    unsigned int index;

    for (index = 0; index < 50000; ++index) {
        ijk_video_telemetry_record_presentation(
            &context->telemetry,
            1,
            (int64_t)index * 16667,
            1000000LL + (int64_t)index * 16667);
        if (index % 31 == 0)
            ijk_video_telemetry_record_late_drop(&context->telemetry);
    }
    atomic_store_explicit(&context->done, true, memory_order_release);
    return NULL;
}

static void test_presentation_telemetry_concurrency(void)
{
    TelemetryThreadContext context;
    IJKVideoPresentationSnapshot snapshot;
    pthread_t writer;
    uint64_t previous_frames = 0;

    ijk_video_telemetry_init(&context.telemetry);
    atomic_init(&context.done, false);
    assert(pthread_create(
               &writer, NULL, telemetry_writer_thread, &context) == 0);
    do {
        uint64_t bucket_total = 0;
        unsigned int index;

        ijk_video_telemetry_snapshot(&context.telemetry, &snapshot);
        assert(snapshot.presented_frames >= previous_frames);
        previous_frames = snapshot.presented_frames;
        for (index = 0; index < IJK_VIDEO_INTERVAL_BUCKET_COUNT; ++index)
            bucket_total += snapshot.interval_buckets[index];
        assert(bucket_total == snapshot.presentation_intervals);
    } while (!atomic_load_explicit(&context.done, memory_order_acquire));
    assert(pthread_join(writer, NULL) == 0);
    ijk_video_telemetry_snapshot(&context.telemetry, &snapshot);
    assert(snapshot.presented_frames == 50000);
    assert(snapshot.presentation_intervals == 49999);
}

static void test_cold_start_uniform_admission(void)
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
        IJKAMCInputAction action =
            ijk_amc_decode_governor_plan_input(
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

static IJKAMCOutputAction emit_window(
    IJKAMCDecodeGovernor *governor,
    IJKVideoPresentationTelemetry *telemetry,
    int64_t *now_us,
    double *pts,
    double decoder_rate,
    unsigned int present_every,
    double media_speed)
{
    IJKAMCOutputAction action = {0};
    unsigned int index;
    int64_t interval_us = (int64_t)llround(1000000.0 / decoder_rate);

    assert(present_every > 0);
    for (index = 0; index < 1000; ++index) {
        *now_us += interval_us;
        *pts += media_speed * (double)interval_us / 1000000.0;
        if (index % present_every == 0) {
            ijk_video_telemetry_record_presentation(
                telemetry,
                1,
                (int64_t)llround(*pts * 1000000.0),
                *now_us);
        }
        action = ijk_amc_decode_governor_on_output(
            governor,
            *pts,
            *pts,
            *now_us,
            true,
            false,
            telemetry);
        if (action.assessment != IJK_AMC_CAPACITY_NONE)
            return action;
    }
    assert(!"capacity window did not complete");
    return action;
}

static void test_unmeasurable_phase_is_not_capacity(void)
{
    IJKAMCDecodeGovernor governor;
    IJKAMCDecodeProfile profile;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action = {0};
    int64_t now_us = 1000000;
    double pts = 55.0;
    unsigned int index;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(&governor, 60.0, 1.0, NULL);

    /* Accurate seek can drain the decoder far above real-time while no frame
     * is eligible for presentation.  It is watchdog activity, not a capacity
     * sample. */
    for (index = 0; index < 700; ++index) {
        now_us += 9524;
        pts += 1.0 / 105.0;
        action = ijk_amc_decode_governor_on_output(
            &governor,
            pts,
            pts,
            now_us,
            false,
            false,
            &telemetry);
        assert(action.assessment == IJK_AMC_CAPACITY_NONE);
        assert(!action.drop);
        assert(!action.target_changed);
        assert(!action.profile_changed);
    }

    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 60.0) <
        0.01);
    ijk_amc_decode_governor_get_profile(&governor, &profile);
    assert(profile.sustained_rate == 0.0);
    assert(profile.failed_rate == 0.0);
    assert(profile.sustained_observations == 0);
    assert(profile.failure_observations == 0);

    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 60.0, 1, 1.0);
    assert(action.assessment == IJK_AMC_CAPACITY_WARMUP);
}

static void test_failure_is_assigned_to_actual_workload(void)
{
    IJKAMCDecodeProfile cached = {
        .sustained_rate = 60.0,
        .fallback_rate = 54.0,
        .sustained_observations = 8,
    };
    IJKAMCDecodeProfile current;
    IJKAMCDecodeGovernor governor;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(
        &governor, 60.0, 2.0, &cached);
    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 60.0) <
        0.01);

    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 60.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_WARMUP);

    /* Dependency-preserving admission can make a nominal 60 fps target feed
     * roughly 75 access units per second.  A failure there establishes a
     * 75 fps ceiling; it must not erase the already proven 60 fps bound. */
    atomic_fetch_add_explicit(
        &governor.admitted_inputs, 150, memory_order_relaxed);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 40.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_OVERLOAD);
    assert(!action.target_changed);

    atomic_fetch_add_explicit(
        &governor.admitted_inputs, 150, memory_order_relaxed);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 40.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_OVERLOAD);
    assert(!action.target_changed);
    assert(action.profile_changed);
    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 60.0) <
        0.01);

    ijk_amc_decode_governor_get_profile(&governor, &current);
    assert(fabs(current.sustained_rate - 60.0) < 0.01);
    assert(current.failed_rate > 70.0);
    assert(current.failed_rate > current.sustained_rate);
}

static void test_probe_requires_three_cadence_stable_windows(void)
{
    IJKAMCDecodeGovernor governor;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);

    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_WARMUP);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_STABLE);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_STABLE);
    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 30.0) <
        0.01);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 1, 2.0);
    assert(action.target_changed);
    assert(ijk_amc_decode_governor_get_target_rate(&governor) > 30.0);
}

static void test_timeline_progress_does_not_hide_bad_cadence(void)
{
    IJKAMCDecodeGovernor governor;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 1, 2.0);

    /* PTS still advances at 2x, but only one in six decoded frames reaches
     * the display.  This was incorrectly classified as stable by v1. */
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 6, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_OVERLOAD);
    assert(action.presentation_rate < 10.0);
    assert(ijk_amc_decode_governor_get_target_rate(&governor) < 30.0);
    assert(!ijk_amc_decode_governor_recovery_pending(&governor));
}

static void test_neutral_window_breaks_overload_sequence(void)
{
    IJKAMCDecodeGovernor governor;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 1, 2.0);

    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 22.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_OVERLOAD);
    assert(!action.target_changed);

    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 25.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_NEUTRAL);

    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 22.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_OVERLOAD);
    assert(!action.target_changed);

    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 22.0, 1, 2.0);
    assert(action.target_changed);
    assert(ijk_amc_decode_governor_get_target_rate(&governor) < 30.0);
}

static void test_unvalidated_neutral_candidate_rolls_back(void)
{
    IJKAMCDecodeGovernor governor;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;
    unsigned int index;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_WARMUP);

    for (index = 0; index < 2; ++index) {
        action = emit_window(
            &governor, &telemetry, &now_us, &pts, 25.0, 1, 2.0);
        assert(action.assessment == IJK_AMC_CAPACITY_NEUTRAL);
        assert(!action.target_changed);
    }
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 25.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_OVERLOAD);
    assert(action.target_changed);
    assert(ijk_amc_decode_governor_get_target_rate(&governor) < 30.0);
    assert(!ijk_amc_decode_governor_recovery_pending(&governor));
}

static void test_sparse_output_is_overload_not_discontinuity(void)
{
    IJKAMCDecodeGovernor governor;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 1.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_WARMUP);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 1.0, 1, 2.0);
    assert(action.assessment == IJK_AMC_CAPACITY_OVERLOAD);
    assert(action.target_changed);
    assert(ijk_amc_decode_governor_get_target_rate(&governor) < 30.0);
    assert(!ijk_amc_decode_governor_recovery_pending(&governor));
}

static void test_failed_confirmed_rate_demotes_and_locks_ceiling(void)
{
    IJKAMCDecodeProfile cached = {
        .sustained_rate = 30.0,
        .fallback_rate = 27.0,
        .sustained_observations = 8,
    };
    IJKAMCDecodeProfile current;
    IJKAMCDecodeGovernor governor;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action;
    int64_t now_us = 1000000;
    double pts = 0.0;
    unsigned int index;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(
        &governor, 30.0, 1.0, &cached);
    emit_window(
        &governor, &telemetry, &now_us, &pts, 30.0, 1, 1.0);
    emit_window(
        &governor, &telemetry, &now_us, &pts, 22.0, 1, 1.0);
    action = emit_window(
        &governor, &telemetry, &now_us, &pts, 22.0, 1, 1.0);
    assert(action.target_changed);
    assert(fabs(
        ijk_amc_decode_governor_get_target_rate(&governor) - 27.0) <
        0.01);

    ijk_amc_decode_governor_get_profile(&governor, &current);
    assert(fabs(current.sustained_rate - 27.0) < 0.01);
    assert(current.fallback_rate == 0.0);
    assert(fabs(current.failed_rate - 30.0) < 0.01);
    assert(current.failure_observations == 1);

    /* Once a candidate has failed, stable playback at the fallback must not
     * trigger another probe toward the known failure ceiling. */
    for (index = 0; index < 5; ++index) {
        action = emit_window(
            &governor, &telemetry, &now_us, &pts, 27.0, 1, 1.0);
        assert(action.assessment == IJK_AMC_CAPACITY_STABLE);
        assert(!action.target_changed);
        assert(fabs(
            ijk_amc_decode_governor_get_target_rate(&governor) - 27.0) <
            0.01);
    }
}

static void test_stall_watchdog_is_separate_from_capacity(void)
{
    IJKAMCDecodeGovernor governor;
    unsigned int index;
    int64_t first_input_us = 1000000;

    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    for (index = 0; index < 3; ++index) {
        ijk_amc_decode_governor_on_input_submitted(
            &governor, first_input_us + index * 1000);
    }
    assert(!ijk_amc_decode_governor_check_stall(
        &governor, first_input_us + 3000000, true));
    assert(ijk_amc_decode_governor_check_stall(
        &governor, first_input_us + 3000000, false));
    assert(ijk_amc_decode_governor_recovery_pending(&governor));

    assert(ijk_amc_decode_governor_plan_input(
               &governor, false, true, 10.0, 11.0) ==
           IJK_AMC_INPUT_DROP_FOR_RECOVERY);
    assert(ijk_amc_decode_governor_plan_input(
               &governor, true, false, 10.4, 11.0) ==
           IJK_AMC_INPUT_DROP_FOR_RECOVERY);
    assert(ijk_amc_decode_governor_plan_input(
               &governor, true, false, 10.5, 11.0) ==
           IJK_AMC_INPUT_FLUSH_AND_ADMIT);
}

static void test_output_pacing_has_nonzero_pressure_threshold(void)
{
    IJKAMCDecodeGovernor governor;
    IJKVideoPresentationTelemetry telemetry;
    IJKAMCOutputAction action;

    ijk_video_telemetry_init(&telemetry);
    ijk_amc_decode_governor_init(&governor, 30.0, 2.0, NULL);
    action = ijk_amc_decode_governor_on_output(
        &governor, 0.000, 0.000, 1000000, true, true, &telemetry);
    assert(!action.drop);
    action = ijk_amc_decode_governor_on_output(
        &governor, 0.066, 0.106, 1033333, true, true, &telemetry);
    assert(!action.drop); /* 20ms wall lateness */
    action = ijk_amc_decode_governor_on_output(
        &governor, 0.133, 0.213, 1066666, true, true, &telemetry);
    assert(action.drop); /* 40ms wall lateness */
}

static void test_profile_round_trip(const char *directory)
{
    const char *key = "device|codec.hevc|3840x2160|fps=30";
    IJKAMCDecodeProfile saved = {
        .sustained_rate = 30.0,
        .fallback_rate = 27.0,
        .failed_rate = 33.0,
        .sustained_observations = 7,
        .failure_observations = 2,
    };
    IJKAMCDecodeProfile failure_only = {
        .failed_rate = 30.0,
        .failure_observations = 4,
    };
    IJKAMCDecodeProfile loaded = {0};

    assert(ijk_amc_decode_profile_save(
               directory, "failure-only", &failure_only) < 0);
    assert(ijk_amc_decode_profile_save(directory, key, &saved) == 0);
    assert(ijk_amc_decode_profile_load(directory, key, &loaded) == 1);
    assert(fabs(loaded.sustained_rate - saved.sustained_rate) < 0.001);
    assert(fabs(loaded.fallback_rate - saved.fallback_rate) < 0.001);
    assert(fabs(loaded.failed_rate - saved.failed_rate) < 0.001);
    assert(loaded.sustained_observations == saved.sustained_observations);
    assert(loaded.failure_observations == saved.failure_observations);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    test_packet_dependency_classifier();
    test_presentation_telemetry();
    test_presentation_telemetry_concurrency();
    test_cold_start_uniform_admission();
    test_unmeasurable_phase_is_not_capacity();
    test_failure_is_assigned_to_actual_workload();
    test_probe_requires_three_cadence_stable_windows();
    test_timeline_progress_does_not_hide_bad_cadence();
    test_neutral_window_breaks_overload_sequence();
    test_unvalidated_neutral_candidate_rolls_back();
    test_sparse_output_is_overload_not_discontinuity();
    test_failed_confirmed_rate_demotes_and_locks_ceiling();
    test_stall_watchdog_is_separate_from_capacity();
    test_output_pacing_has_nonzero_pressure_threshold();
    test_profile_round_trip(argv[1]);
    puts("ijk_amc_decode_governor_test: ok");
    return 0;
}
