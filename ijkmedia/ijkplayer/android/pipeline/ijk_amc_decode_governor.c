/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Adaptive admission control for Android MediaCodec video decoders.
 */

#include "ijk_amc_decode_governor.h"

#include <math.h>
#include <stddef.h>

#define IJK_AMC_RATE_SCALE                 1000
#define IJK_AMC_WINDOW_US                  2000000LL
#define IJK_AMC_DISCONTINUITY_US           (IJK_AMC_WINDOW_US * 2)
#define IJK_AMC_MIN_OUTPUTS_PER_WINDOW     8U
#define IJK_AMC_STABLE_RATE_RATIO          0.97
#define IJK_AMC_OVERLOAD_RATE_RATIO        0.90
#define IJK_AMC_STABLE_LATENESS_SECONDS    0.120
#define IJK_AMC_OVERLOAD_LATENESS_SECONDS  0.250
#define IJK_AMC_RECOVERY_LATENESS_SECONDS  0.450
#define IJK_AMC_STABLE_GROWTH_SECONDS      0.035
#define IJK_AMC_OVERLOAD_GROWTH_SECONDS    0.080
#define IJK_AMC_RECOVERY_KEYFRAME_LEEWAY   0.050

static double clamp_double(double value, double minimum, double maximum)
{
    if (value < minimum)
        return minimum;
    if (value > maximum)
        return maximum;
    return value;
}

static int rate_to_milli(double rate)
{
    if (!isfinite(rate) || rate <= 0.0)
        return 0;
    if (rate >= (double)INT32_MAX / IJK_AMC_RATE_SCALE)
        return INT32_MAX;
    return (int)llround(rate * IJK_AMC_RATE_SCALE);
}

static double milli_to_rate(int rate_milli)
{
    return rate_milli > 0
               ? (double)rate_milli / IJK_AMC_RATE_SCALE
               : 0.0;
}

static double playback_rate(const IJKAMCDecodeGovernor *governor)
{
    return milli_to_rate(
        atomic_load_explicit(
            &governor->playback_rate_milli, memory_order_relaxed));
}

static double required_rate(const IJKAMCDecodeGovernor *governor)
{
    return governor->source_rate * playback_rate(governor);
}

static void set_target_rate(
    IJKAMCDecodeGovernor *governor, double target_rate)
{
    double required = required_rate(governor);

    if (!(required > 0.0))
        required = governor->source_rate;
    target_rate = clamp_double(
        target_rate, governor->minimum_rate, required);
    atomic_store_explicit(
        &governor->target_rate_milli,
        rate_to_milli(target_rate),
        memory_order_relaxed);
}

static void reset_window(
    IJKAMCDecodeGovernor *governor, int64_t now_us)
{
    governor->window_start_us = now_us;
    governor->window_first_pts = NAN;
    governor->window_last_pts = NAN;
    governor->window_first_lateness = NAN;
    governor->window_last_lateness = NAN;
    governor->window_max_lateness = 0.0;
    governor->window_outputs = 0;
}

void ijk_amc_decode_governor_init(
    IJKAMCDecodeGovernor *governor,
    double source_rate,
    double requested_playback_rate,
    const IJKAMCDecodeProfile *profile)
{
    double required;
    double initial_rate;

    if (!governor)
        return;

    *governor = (IJKAMCDecodeGovernor){0};
    governor->source_rate =
        isfinite(source_rate) && source_rate > 0.0 ? source_rate : 30.0;
    governor->minimum_rate = fmax(8.0, governor->source_rate * 0.40);
    if (!(requested_playback_rate > 0.0) ||
        !isfinite(requested_playback_rate)) {
        requested_playback_rate = 1.0;
    }

    atomic_init(
        &governor->playback_rate_milli,
        rate_to_milli(requested_playback_rate));
    atomic_init(&governor->target_rate_milli, 0);
    atomic_init(&governor->recovery_mode, 0);
    atomic_init(&governor->reset_sequence, 0);
    atomic_init(&governor->admitted_inputs, 0);
    atomic_init(&governor->dropped_inputs, 0);

    required = required_rate(governor);
    initial_rate = fmin(required, governor->source_rate);
    if (profile) {
        if (isfinite(profile->stable_rate) &&
            profile->stable_rate >= governor->minimum_rate) {
            governor->stable_rate =
                clamp_double(
                    profile->stable_rate,
                    governor->minimum_rate,
                    required);
            initial_rate = governor->stable_rate;
        }
        if (isfinite(profile->unstable_rate) &&
            profile->unstable_rate > governor->stable_rate) {
            governor->unstable_rate =
                clamp_double(
                    profile->unstable_rate,
                    governor->minimum_rate,
                    required);
        }
        governor->stable_observations = profile->stable_observations;
    }

    atomic_init(
        &governor->profile_stable_rate_milli,
        rate_to_milli(governor->stable_rate));
    atomic_init(
        &governor->profile_unstable_rate_milli,
        rate_to_milli(governor->unstable_rate));
    atomic_init(
        &governor->profile_stable_observations,
        governor->stable_observations);

    set_target_rate(governor, initial_rate);
    governor->last_input_target_milli =
        atomic_load_explicit(
            &governor->target_rate_milli, memory_order_relaxed);
    reset_window(governor, 0);
}

void ijk_amc_decode_governor_reset(
    IJKAMCDecodeGovernor *governor,
    int64_t now_us)
{
    (void)now_us;
    if (!governor)
        return;

    governor->drop_credit = 0.0;
    governor->last_input_target_milli =
        atomic_load_explicit(
            &governor->target_rate_milli, memory_order_relaxed);
    atomic_store_explicit(
        &governor->recovery_mode, 0, memory_order_relaxed);
    ijk_amc_decode_governor_reset_estimator(governor);
}

void ijk_amc_decode_governor_reset_estimator(
    IJKAMCDecodeGovernor *governor)
{
    if (!governor)
        return;
    atomic_fetch_add_explicit(
        &governor->reset_sequence, 1, memory_order_release);
}

void ijk_amc_decode_governor_set_playback_rate(
    IJKAMCDecodeGovernor *governor,
    double requested_playback_rate)
{
    double required;
    double target;

    if (!governor || !(requested_playback_rate > 0.0) ||
        !isfinite(requested_playback_rate)) {
        return;
    }

    atomic_store_explicit(
        &governor->playback_rate_milli,
        rate_to_milli(requested_playback_rate),
        memory_order_relaxed);
    required = required_rate(governor);
    target = ijk_amc_decode_governor_get_target_rate(governor);
    if (requested_playback_rate <= 1.05)
        target = required;
    else if (target > required)
        target = required;
    else if (!(target > 0.0))
        target = fmin(required, governor->source_rate);
    set_target_rate(governor, target);
}

IJKAMCInputAction ijk_amc_decode_governor_plan_input(
    IJKAMCDecodeGovernor *governor,
    bool key_frame,
    bool disposable,
    double packet_pts,
    double master_clock)
{
    double target;
    double required;
    double drop_fraction;
    int target_milli;

    if (!governor)
        return IJK_AMC_INPUT_ADMIT;

    if (atomic_load_explicit(
            &governor->recovery_mode, memory_order_relaxed)) {
        if (key_frame &&
            (!isfinite(packet_pts) || !isfinite(master_clock) ||
             packet_pts >= master_clock - IJK_AMC_RECOVERY_KEYFRAME_LEEWAY)) {
            atomic_store_explicit(
                &governor->recovery_mode, 0, memory_order_relaxed);
            governor->drop_credit = 0.0;
            return IJK_AMC_INPUT_FLUSH_AND_ADMIT;
        }
        atomic_fetch_add_explicit(
            &governor->dropped_inputs, 1, memory_order_relaxed);
        return IJK_AMC_INPUT_DROP_FOR_RECOVERY;
    }

    required = required_rate(governor);
    target_milli = atomic_load_explicit(
        &governor->target_rate_milli, memory_order_relaxed);
    target = milli_to_rate(target_milli);
    if (!(required > 0.0) || target >= required - 0.001) {
        return IJK_AMC_INPUT_ADMIT;
    }

    if (target_milli != governor->last_input_target_milli) {
        governor->drop_credit = fmin(governor->drop_credit, 1.0);
        governor->last_input_target_milli = target_milli;
    }

    drop_fraction = clamp_double(1.0 - target / required, 0.0, 0.95);
    governor->drop_credit =
        fmin(governor->drop_credit + drop_fraction, 8.0);

    if (!key_frame && disposable && governor->drop_credit >= 1.0) {
        governor->drop_credit -= 1.0;
        atomic_fetch_add_explicit(
            &governor->dropped_inputs, 1, memory_order_relaxed);
        return IJK_AMC_INPUT_DROP_DISPOSABLE;
    }

    return IJK_AMC_INPUT_ADMIT;
}

void ijk_amc_decode_governor_on_input_submitted(
    IJKAMCDecodeGovernor *governor)
{
    if (governor) {
        atomic_fetch_add_explicit(
            &governor->admitted_inputs, 1, memory_order_relaxed);
    }
}

static void observe_output(
    IJKAMCDecodeGovernor *governor,
    double output_pts,
    double wall_lateness)
{
    if (!isfinite(governor->window_first_pts)) {
        governor->window_first_pts = output_pts;
        governor->window_first_lateness = wall_lateness;
    }
    governor->window_last_pts = output_pts;
    governor->window_last_lateness = wall_lateness;
    governor->window_max_lateness =
        fmax(governor->window_max_lateness, wall_lateness);
    governor->window_outputs++;
    governor->total_outputs++;
}

static void reset_estimator_state(
    IJKAMCDecodeGovernor *governor, int64_t now_us)
{
    governor->warmup_windows = 0;
    governor->consecutive_stable_windows = 0;
    governor->consecutive_overload_windows = 0;
    governor->total_outputs = 0;
    reset_window(governor, now_us);
}

IJKAMCOutputAction ijk_amc_decode_governor_on_output(
    IJKAMCDecodeGovernor *governor,
    double output_pts,
    double master_clock,
    int64_t now_us,
    bool queue_pressured)
{
    IJKAMCOutputAction action = {0};
    double rate;
    double target;
    double required;
    double wall_lateness = 0.0;
    double window_seconds;
    double media_rate = 0.0;
    double lateness_growth = 0.0;
    bool stable;
    bool overloaded;

    if (!governor || !isfinite(output_pts))
        return action;

    {
        unsigned int reset_sequence = atomic_load_explicit(
            &governor->reset_sequence, memory_order_acquire);

        if (reset_sequence != governor->observed_reset_sequence) {
            governor->observed_reset_sequence = reset_sequence;
            reset_estimator_state(governor, now_us);
        }
    }

    rate = playback_rate(governor);
    if (!(rate > 0.0))
        rate = 1.0;
    if (isfinite(master_clock))
        wall_lateness = (master_clock - output_pts) / rate;
    action.wall_lateness = wall_lateness;

    if (governor->window_start_us <= 0 ||
        now_us < governor->window_start_us ||
        now_us - governor->window_start_us > IJK_AMC_DISCONTINUITY_US) {
        reset_estimator_state(governor, now_us);
    }
    observe_output(
        governor, output_pts, wall_lateness);

    target = ijk_amc_decode_governor_get_target_rate(governor);
    action.target_rate = target;
    if (governor->total_outputs > 1) {
        double frame_wall_budget = target > 0.0 ? 1.5 / target : 0.050;
        double late_drop_threshold = fmax(0.035, frame_wall_budget);
        /*
         * A nearly full picture queue is normal decoder backpressure while
         * video is ahead of its clock.  Bypass that backpressure only when
         * the decoded frame is already late; otherwise draining to EOS here
         * would consume a fast decoder's entire stream ahead of playback.
         */
        action.drop =
            wall_lateness > late_drop_threshold ||
            (queue_pressured && wall_lateness > 0.0);
    }

    if (now_us - governor->window_start_us < IJK_AMC_WINDOW_US ||
        governor->window_outputs < IJK_AMC_MIN_OUTPUTS_PER_WINDOW) {
        return action;
    }

    window_seconds =
        (double)(now_us - governor->window_start_us) / 1000000.0;
    if (window_seconds > 0.0 &&
        governor->window_last_pts >= governor->window_first_pts) {
        media_rate =
            (governor->window_last_pts - governor->window_first_pts) /
            window_seconds;
    }
    lateness_growth =
        governor->window_last_lateness -
        governor->window_first_lateness;
    action.measured_media_rate = media_rate;

    if (governor->warmup_windows < 1) {
        governor->warmup_windows++;
        reset_window(governor, now_us);
        return action;
    }

    stable =
        media_rate >= rate * IJK_AMC_STABLE_RATE_RATIO &&
        governor->window_last_lateness <=
            IJK_AMC_STABLE_LATENESS_SECONDS &&
        lateness_growth <= IJK_AMC_STABLE_GROWTH_SECONDS;
    overloaded =
        media_rate < rate * IJK_AMC_OVERLOAD_RATE_RATIO ||
        governor->window_last_lateness >
            IJK_AMC_OVERLOAD_LATENESS_SECONDS ||
        lateness_growth > IJK_AMC_OVERLOAD_GROWTH_SECONDS;

    required = required_rate(governor);
    if (stable) {
        double step = fmax(1.0, governor->source_rate * 0.10);

        governor->consecutive_overload_windows = 0;
        governor->consecutive_stable_windows++;
        if (target > governor->stable_rate + 0.001) {
            governor->stable_rate = target;
            governor->stable_observations++;
            atomic_store_explicit(
                &governor->profile_stable_rate_milli,
                rate_to_milli(governor->stable_rate),
                memory_order_release);
            atomic_store_explicit(
                &governor->profile_stable_observations,
                governor->stable_observations,
                memory_order_release);
            action.profile_changed = true;
        }
        if (governor->consecutive_stable_windows >= 2 &&
            target < required - 0.001) {
            double next_target = fmin(required, target + step);

            if (governor->unstable_rate > target + 0.001)
                next_target = fmin(
                    next_target,
                    target +
                        fmax(1.0, (governor->unstable_rate - target) * 0.5));
            set_target_rate(governor, next_target);
            governor->consecutive_stable_windows = 0;
            action.target_changed = true;
            action.target_rate = next_target;
        }
    } else if (overloaded) {
        double rollback;

        governor->consecutive_stable_windows = 0;
        governor->consecutive_overload_windows++;
        if (!(governor->unstable_rate > 0.0) ||
            target < governor->unstable_rate) {
            governor->unstable_rate = target;
            atomic_store_explicit(
                &governor->profile_unstable_rate_milli,
                rate_to_milli(governor->unstable_rate),
                memory_order_release);
            action.profile_changed = true;
        }

        if (governor->stable_rate >= governor->minimum_rate &&
            governor->stable_rate < target - 0.001) {
            rollback = governor->stable_rate;
        } else {
            rollback = fmax(governor->minimum_rate, target * 0.80);
        }
        if (rollback < target - 0.001) {
            set_target_rate(governor, rollback);
            action.target_changed = true;
            action.target_rate = rollback;
        }

        if (governor->window_max_lateness >
                IJK_AMC_RECOVERY_LATENESS_SECONDS ||
            governor->consecutive_overload_windows >= 2) {
            atomic_store_explicit(
                &governor->recovery_mode, 1, memory_order_relaxed);
            action.recovery_requested = true;
        }
    } else {
        governor->consecutive_stable_windows = 0;
    }

    reset_window(governor, now_us);
    return action;
}

double ijk_amc_decode_governor_get_target_rate(
    const IJKAMCDecodeGovernor *governor)
{
    if (!governor)
        return 0.0;
    return milli_to_rate(
        atomic_load_explicit(
            &governor->target_rate_milli, memory_order_relaxed));
}

bool ijk_amc_decode_governor_recovery_pending(
    const IJKAMCDecodeGovernor *governor)
{
    return governor &&
           atomic_load_explicit(
               &governor->recovery_mode, memory_order_relaxed) != 0;
}

void ijk_amc_decode_governor_get_profile(
    const IJKAMCDecodeGovernor *governor,
    IJKAMCDecodeProfile *profile)
{
    if (!profile)
        return;

    *profile = (IJKAMCDecodeProfile){0};
    if (!governor)
        return;
    profile->stable_observations = atomic_load_explicit(
        &governor->profile_stable_observations,
        memory_order_acquire);
    profile->stable_rate = milli_to_rate(
        atomic_load_explicit(
            &governor->profile_stable_rate_milli,
            memory_order_acquire));
    profile->unstable_rate = milli_to_rate(
        atomic_load_explicit(
            &governor->profile_unstable_rate_milli,
            memory_order_acquire));
}
