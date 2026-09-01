#define _POSIX_C_SOURCE 200809L

/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Versioned, per-decoder capability storage.  Version four invalidates the
 * earlier presentation-driven samples. Decoder throughput is the capability
 * source; downstream backpressure may suppress negative inference but cannot
 * erase throughput that the decoder demonstrably achieved.
 */

#include "ijk_amc_decode_profile.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define IJK_AMC_PROFILE_MAGIC "IJKAMC4"
#define IJK_AMC_PROFILE_SUFFIX ".v4"
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static uint64_t profile_key_hash(const char *key)
{
    const unsigned char *cursor = (const unsigned char *)key;
    uint64_t hash = UINT64_C(1469598103934665603);

    while (cursor && *cursor) {
        hash ^= *cursor++;
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static int profile_path(
    char *path,
    size_t path_size,
    const char *directory,
    const char *key,
    const char *temporary_suffix)
{
    int length;

    if (!path || path_size == 0 || !directory || !directory[0] ||
        !key || !key[0]) {
        return -EINVAL;
    }
    length = snprintf(
        path,
        path_size,
        "%s/ijk-amc-%016" PRIx64 "%s%s",
        directory,
        profile_key_hash(key),
        IJK_AMC_PROFILE_SUFFIX,
        temporary_suffix ? temporary_suffix : "");
    if (length < 0 || (size_t)length >= path_size)
        return -ENAMETOOLONG;
    return 0;
}

static bool optional_rate_is_valid(double rate)
{
    return isfinite(rate) &&
           (rate == 0.0 || (rate >= 1.0 && rate <= 1000.0));
}

static bool profile_is_valid(const IJKAMCDecodeProfile *profile)
{
    if (!profile ||
        !optional_rate_is_valid(profile->sustained_rate) ||
        !optional_rate_is_valid(profile->fallback_rate) ||
        !optional_rate_is_valid(profile->upper_bound_rate)) {
        return false;
    }
    if (profile->sustained_rate < 1.0 ||
        profile->sustained_observations == 0) {
        return false;
    }
    if (profile->fallback_rate > 0.0 &&
        profile->fallback_rate > profile->sustained_rate) {
        return false;
    }
    if (profile->upper_bound_rate > 0.0 &&
        (profile->upper_bound_rate <= profile->sustained_rate ||
         profile->upper_bound_observations == 0)) {
        return false;
    }
    if (profile->upper_bound_rate == 0.0 &&
        profile->upper_bound_observations != 0) {
        return false;
    }
    return true;
}

int ijk_amc_decode_profile_load(
    const char *directory,
    const char *key,
    IJKAMCDecodeProfile *profile)
{
    char path[PATH_MAX];
    char magic[16] = {0};
    uint64_t stored_hash = 0;
    IJKAMCDecodeProfile loaded = {0};
    FILE *file;
    int ret;

    if (!profile)
        return -EINVAL;
    *profile = (IJKAMCDecodeProfile){0};
    ret = profile_path(path, sizeof(path), directory, key, NULL);
    if (ret < 0)
        return ret;

    file = fopen(path, "rb");
    if (!file)
        return errno == ENOENT ? 0 : -errno;
    ret = fscanf(
        file,
        "%15s\n%" SCNx64 "\n%lf %lf %lf %u %u",
        magic,
        &stored_hash,
        &loaded.sustained_rate,
        &loaded.fallback_rate,
        &loaded.upper_bound_rate,
        &loaded.sustained_observations,
        &loaded.upper_bound_observations);
    fclose(file);
    if (ret != 7 || strcmp(magic, IJK_AMC_PROFILE_MAGIC) ||
        stored_hash != profile_key_hash(key) || !profile_is_valid(&loaded)) {
        return -EINVAL;
    }

    *profile = loaded;
    return 1;
}

int ijk_amc_decode_profile_save(
    const char *directory,
    const char *key,
    const IJKAMCDecodeProfile *profile)
{
    char path[PATH_MAX];
    char temporary_path[PATH_MAX];
    FILE *file;
    int file_descriptor;
    int ret;

    if (!profile_is_valid(profile))
        return -EINVAL;
    ret = profile_path(path, sizeof(path), directory, key, NULL);
    if (ret < 0)
        return ret;
    ret = profile_path(
        temporary_path,
        sizeof(temporary_path),
        directory,
        key,
        ".tmp.XXXXXX");
    if (ret < 0)
        return ret;

    file_descriptor = mkstemp(temporary_path);
    if (file_descriptor < 0)
        return -errno;
    file = fdopen(file_descriptor, "wb");
    if (!file) {
        ret = -errno;
        close(file_descriptor);
        unlink(temporary_path);
        return ret;
    }
    if (fprintf(
            file,
            "%s\n%016" PRIx64 "\n%.6f %.6f %.6f %u %u\n",
            IJK_AMC_PROFILE_MAGIC,
            profile_key_hash(key),
            profile->sustained_rate,
            profile->fallback_rate,
            profile->upper_bound_rate,
            profile->sustained_observations,
            profile->upper_bound_observations) < 0 ||
        fflush(file) != 0 || fsync(fileno(file)) != 0) {
        ret = errno ? -errno : -EIO;
        fclose(file);
        unlink(temporary_path);
        return ret;
    }
    if (fclose(file) != 0) {
        ret = -errno;
        unlink(temporary_path);
        return ret;
    }
    if (rename(temporary_path, path) != 0) {
        ret = -errno;
        unlink(temporary_path);
        return ret;
    }
    return 0;
}
