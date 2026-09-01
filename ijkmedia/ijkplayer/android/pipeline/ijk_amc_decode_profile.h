/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Persistent MediaCodec capability profiles.  A profile stores a proven
 * sustained lower bound, the immediately preceding lower bound used for
 * graceful demotion, and the first upper level not proven sustainable.
 */

#ifndef IJK_AMC_DECODE_PROFILE_H
#define IJK_AMC_DECODE_PROFILE_H

typedef struct IJKAMCDecodeProfile {
    double sustained_rate;
    double fallback_rate;
    double upper_bound_rate;
    unsigned int sustained_observations;
    unsigned int upper_bound_observations;
} IJKAMCDecodeProfile;

int ijk_amc_decode_profile_load(
    const char *directory,
    const char *key,
    IJKAMCDecodeProfile *profile);

int ijk_amc_decode_profile_save(
    const char *directory,
    const char *key,
    const IJKAMCDecodeProfile *profile);

#endif
