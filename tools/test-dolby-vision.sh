#!/usr/bin/env bash

set -euo pipefail

repo_root=$(cd "$(dirname "$0")/.." && pwd)
default_include="$repo_root/android/ijkplayer/ijkplayer-cmake/src/main/cpp/third-libs/ijkffmpeg/ijkffmpeg-x86_64/include"
ffmpeg_include=${1:-$default_include}

if [[ ! -f "$ffmpeg_include/libavcodec/codec_par.h" ]]; then
    echo "FFmpeg headers not found: $ffmpeg_include" >&2
    echo "Pass the installed FFmpeg include directory as the first argument." >&2
    exit 1
fi

test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT

cc \
    -std=c11 \
    -Wall \
    -Wextra \
    -Werror \
    -I"$ffmpeg_include" \
    -I"$repo_root/ijkmedia" \
    -I"$repo_root/ijkmedia/ijkplayer/android/pipeline" \
    "$repo_root/tools/dolby-vision/test_ijk_dolby_vision.c" \
    "$repo_root/ijkmedia/ijkplayer/android/pipeline/ijk_dolby_vision.c" \
    -o "$test_dir/test_ijk_dolby_vision"

"$test_dir/test_ijk_dolby_vision"
