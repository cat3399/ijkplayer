/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Lock-free presentation telemetry shared by the video refresh thread and
 * decode-capacity estimators.  The writer records unique frames submitted to
 * the video output.  Readers consume coherent cumulative snapshots without
 * taking the picture-queue lock.
 */

#ifndef IJK_VIDEO_TELEMETRY_H
#define IJK_VIDEO_TELEMETRY_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#define IJK_VIDEO_INTERVAL_BUCKET_COUNT 9

typedef struct IJKVideoPresentationSnapshot {
    uint64_t presented_frames;
    uint64_t presentation_intervals;
    uint64_t interval_buckets[IJK_VIDEO_INTERVAL_BUCKET_COUNT];
    uint64_t late_drops;
    int64_t last_presented_wall_us;
    int64_t last_presented_pts_us;
} IJKVideoPresentationSnapshot;

typedef struct IJKVideoPresentationTelemetry {
    atomic_uint sequence;
    _Atomic uint64_t presented_frames;
    _Atomic uint64_t presentation_intervals;
    _Atomic uint64_t interval_buckets[IJK_VIDEO_INTERVAL_BUCKET_COUNT];
    _Atomic uint64_t late_drops;
    _Atomic int64_t last_presented_wall_us;
    _Atomic int64_t last_presented_pts_us;

    /* Written only by the video refresh thread. */
    int writer_last_serial;
    int64_t writer_last_wall_us;
    int64_t writer_last_pts_us;
    int writer_has_sample;
} IJKVideoPresentationTelemetry;

void ijk_video_telemetry_init(IJKVideoPresentationTelemetry *telemetry);

/* Called between streams after the previous refresh thread has stopped. */
void ijk_video_telemetry_reset(IJKVideoPresentationTelemetry *telemetry);

void ijk_video_telemetry_record_presentation(
    IJKVideoPresentationTelemetry *telemetry,
    int serial,
    int64_t pts_us,
    int64_t wall_us);

void ijk_video_telemetry_record_late_drop(
    IJKVideoPresentationTelemetry *telemetry);

void ijk_video_telemetry_snapshot(
    const IJKVideoPresentationTelemetry *telemetry,
    IJKVideoPresentationSnapshot *snapshot);

double ijk_video_telemetry_interval_percentile(
    const IJKVideoPresentationSnapshot *current,
    const IJKVideoPresentationSnapshot *baseline,
    double percentile);

#endif
