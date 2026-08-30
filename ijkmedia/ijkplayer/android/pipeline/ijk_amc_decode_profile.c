#define _POSIX_C_SOURCE 200809L

/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * A deliberately small, versioned and atomic profile store.  Each decoder
 * configuration gets its own hashed file, so updating one profile never
 * rewrites or risks the rest of the learned capability database.
 */

#include "ijk_amc_decode_profile.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define IJK_AMC_PROFILE_MAGIC "IJKAMC1"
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
    const char *suffix)
{
    int length;

    if (!path || path_size == 0 || !directory || !directory[0] ||
        !key || !key[0]) {
        return -EINVAL;
    }
    length = snprintf(
        path,
        path_size,
        "%s/ijk-amc-%016" PRIx64 ".v1%s",
        directory,
        profile_key_hash(key),
        suffix ? suffix : "");
    if (length < 0 || (size_t)length >= path_size)
        return -ENAMETOOLONG;
    return 0;
}

static bool profile_is_valid(const IJKAMCDecodeProfile *profile)
{
    return profile &&
           isfinite(profile->stable_rate) &&
           profile->stable_rate >= 1.0 &&
           profile->stable_rate <= 1000.0 &&
           isfinite(profile->unstable_rate) &&
           profile->unstable_rate >= 0.0 &&
           profile->unstable_rate <= 1000.0;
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
        "%15s\n%" SCNx64 "\n%lf %lf %u",
        magic,
        &stored_hash,
        &loaded.stable_rate,
        &loaded.unstable_rate,
        &loaded.stable_observations);
    fclose(file);
    if (ret != 5 || strcmp(magic, IJK_AMC_PROFILE_MAGIC) ||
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

    if (!profile_is_valid(profile) || profile->stable_observations == 0)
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
            "%s\n%016" PRIx64 "\n%.6f %.6f %u\n",
            IJK_AMC_PROFILE_MAGIC,
            profile_key_hash(key),
            profile->stable_rate,
            profile->unstable_rate,
            profile->stable_observations) < 0 ||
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
