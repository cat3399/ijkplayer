/*
 * Copyright (c) 2026 The ijkplayer contributors
 */

#include "ijk_video_telemetry.h"

#include <limits.h>
#include <stddef.h>

#define IJK_VIDEO_INTERVAL_DISCONTINUITY_US 1000000LL

static const int64_t k_interval_upper_bounds_us[
    IJK_VIDEO_INTERVAL_BUCKET_COUNT] = {
        12000, 18000, 25000, 37000, 55000,
        85000, 130000, 250000, INT64_MAX,
};

static unsigned int interval_bucket(int64_t interval_us)
{
    unsigned int index;

    for (index = 0; index < IJK_VIDEO_INTERVAL_BUCKET_COUNT; ++index) {
        if (interval_us <= k_interval_upper_bounds_us[index])
            return index;
    }
    return IJK_VIDEO_INTERVAL_BUCKET_COUNT - 1;
}

static void writer_begin(IJKVideoPresentationTelemetry *telemetry)
{
    atomic_fetch_add_explicit(
        &telemetry->sequence, 1, memory_order_acq_rel);
}

static void writer_end(IJKVideoPresentationTelemetry *telemetry)
{
    atomic_fetch_add_explicit(
        &telemetry->sequence, 1, memory_order_release);
}

void ijk_video_telemetry_init(IJKVideoPresentationTelemetry *telemetry)
{
    unsigned int index;

    if (!telemetry)
        return;
    atomic_init(&telemetry->sequence, 0);
    atomic_init(&telemetry->presented_frames, 0);
    atomic_init(&telemetry->presentation_intervals, 0);
    for (index = 0; index < IJK_VIDEO_INTERVAL_BUCKET_COUNT; ++index)
        atomic_init(&telemetry->interval_buckets[index], 0);
    atomic_init(&telemetry->late_drops, 0);
    atomic_init(&telemetry->last_presented_wall_us, 0);
    atomic_init(&telemetry->last_presented_pts_us, INT64_MIN);
    telemetry->writer_last_serial = -1;
    telemetry->writer_last_wall_us = 0;
    telemetry->writer_last_pts_us = INT64_MIN;
    telemetry->writer_has_sample = 0;
}

void ijk_video_telemetry_reset(IJKVideoPresentationTelemetry *telemetry)
{
    unsigned int index;

    if (!telemetry)
        return;
    writer_begin(telemetry);
    atomic_store_explicit(
        &telemetry->presented_frames, 0, memory_order_relaxed);
    atomic_store_explicit(
        &telemetry->presentation_intervals, 0, memory_order_relaxed);
    for (index = 0; index < IJK_VIDEO_INTERVAL_BUCKET_COUNT; ++index) {
        atomic_store_explicit(
            &telemetry->interval_buckets[index],
            0,
            memory_order_relaxed);
    }
    atomic_store_explicit(
        &telemetry->late_drops, 0, memory_order_relaxed);
    atomic_store_explicit(
        &telemetry->last_presented_wall_us, 0, memory_order_relaxed);
    atomic_store_explicit(
        &telemetry->last_presented_pts_us,
        INT64_MIN,
        memory_order_relaxed);
    writer_end(telemetry);
    telemetry->writer_last_serial = -1;
    telemetry->writer_last_wall_us = 0;
    telemetry->writer_last_pts_us = INT64_MIN;
    telemetry->writer_has_sample = 0;
}

void ijk_video_telemetry_record_presentation(
    IJKVideoPresentationTelemetry *telemetry,
    int serial,
    int64_t pts_us,
    int64_t wall_us)
{
    int64_t interval_us;
    bool same_timeline;

    if (!telemetry || wall_us <= 0 || pts_us == INT64_MIN)
        return;
    if (telemetry->writer_has_sample &&
        telemetry->writer_last_serial == serial &&
        telemetry->writer_last_pts_us == pts_us) {
        return;
    }

    same_timeline = telemetry->writer_has_sample &&
                    telemetry->writer_last_serial == serial &&
                    pts_us > telemetry->writer_last_pts_us &&
                    wall_us > telemetry->writer_last_wall_us;
    interval_us = same_timeline
                      ? wall_us - telemetry->writer_last_wall_us
                      : 0;

    writer_begin(telemetry);
    atomic_fetch_add_explicit(
        &telemetry->presented_frames, 1, memory_order_relaxed);
    if (interval_us > 0 &&
        interval_us <= IJK_VIDEO_INTERVAL_DISCONTINUITY_US) {
        unsigned int bucket = interval_bucket(interval_us);

        atomic_fetch_add_explicit(
            &telemetry->presentation_intervals,
            1,
            memory_order_relaxed);
        atomic_fetch_add_explicit(
            &telemetry->interval_buckets[bucket],
            1,
            memory_order_relaxed);
    }
    atomic_store_explicit(
        &telemetry->last_presented_wall_us,
        wall_us,
        memory_order_relaxed);
    atomic_store_explicit(
        &telemetry->last_presented_pts_us,
        pts_us,
        memory_order_relaxed);
    writer_end(telemetry);

    telemetry->writer_last_serial = serial;
    telemetry->writer_last_wall_us = wall_us;
    telemetry->writer_last_pts_us = pts_us;
    telemetry->writer_has_sample = 1;
}

void ijk_video_telemetry_record_late_drop(
    IJKVideoPresentationTelemetry *telemetry)
{
    if (!telemetry)
        return;
    writer_begin(telemetry);
    atomic_fetch_add_explicit(
        &telemetry->late_drops, 1, memory_order_relaxed);
    writer_end(telemetry);
}

void ijk_video_telemetry_snapshot(
    const IJKVideoPresentationTelemetry *telemetry,
    IJKVideoPresentationSnapshot *snapshot)
{
    unsigned int begin_sequence;
    unsigned int end_sequence;
    unsigned int index;

    if (!snapshot)
        return;
    *snapshot = (IJKVideoPresentationSnapshot){0};
    snapshot->last_presented_pts_us = INT64_MIN;
    if (!telemetry)
        return;

    do {
        begin_sequence = atomic_load_explicit(
            &telemetry->sequence, memory_order_acquire);
        if (begin_sequence & 1U)
            continue;
        snapshot->presented_frames = atomic_load_explicit(
            &telemetry->presented_frames, memory_order_relaxed);
        snapshot->presentation_intervals = atomic_load_explicit(
            &telemetry->presentation_intervals, memory_order_relaxed);
        for (index = 0; index < IJK_VIDEO_INTERVAL_BUCKET_COUNT; ++index) {
            snapshot->interval_buckets[index] = atomic_load_explicit(
                &telemetry->interval_buckets[index], memory_order_relaxed);
        }
        snapshot->late_drops = atomic_load_explicit(
            &telemetry->late_drops, memory_order_relaxed);
        snapshot->last_presented_wall_us = atomic_load_explicit(
            &telemetry->last_presented_wall_us, memory_order_relaxed);
        snapshot->last_presented_pts_us = atomic_load_explicit(
            &telemetry->last_presented_pts_us, memory_order_relaxed);
        end_sequence = atomic_load_explicit(
            &telemetry->sequence, memory_order_acquire);
    } while (begin_sequence != end_sequence || (end_sequence & 1U));
}

double ijk_video_telemetry_interval_percentile(
    const IJKVideoPresentationSnapshot *current,
    const IJKVideoPresentationSnapshot *baseline,
    double percentile)
{
    uint64_t bucket_counts[IJK_VIDEO_INTERVAL_BUCKET_COUNT];
    uint64_t total = 0;
    uint64_t threshold;
    uint64_t cumulative = 0;
    unsigned int index;

    if (!current || !baseline || percentile <= 0.0 || percentile > 1.0)
        return 0.0;
    for (index = 0; index < IJK_VIDEO_INTERVAL_BUCKET_COUNT; ++index) {
        bucket_counts[index] =
            current->interval_buckets[index] >=
                    baseline->interval_buckets[index]
                ? current->interval_buckets[index] -
                      baseline->interval_buckets[index]
                : 0;
        total += bucket_counts[index];
    }
    if (total == 0)
        return 0.0;

    threshold = (uint64_t)(percentile * (double)total);
    if (threshold == 0 || (double)threshold < percentile * (double)total)
        threshold++;
    for (index = 0; index < IJK_VIDEO_INTERVAL_BUCKET_COUNT; ++index) {
        cumulative += bucket_counts[index];
        if (cumulative >= threshold) {
            if (k_interval_upper_bounds_us[index] == INT64_MAX)
                return 0.500;
            return (double)k_interval_upper_bounds_us[index] / 1000000.0;
        }
    }
    return 0.500;
}
