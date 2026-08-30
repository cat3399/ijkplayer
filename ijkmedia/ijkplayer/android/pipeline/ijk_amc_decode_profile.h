/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Persistent MediaCodec capability profiles.
 */

#ifndef IJK_AMC_DECODE_PROFILE_H
#define IJK_AMC_DECODE_PROFILE_H

#include "ijk_amc_decode_governor.h"

int ijk_amc_decode_profile_load(
    const char *directory,
    const char *key,
    IJKAMCDecodeProfile *profile);

int ijk_amc_decode_profile_save(
    const char *directory,
    const char *key,
    const IJKAMCDecodeProfile *profile);

#endif
