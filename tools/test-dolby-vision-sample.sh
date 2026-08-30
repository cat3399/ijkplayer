#!/usr/bin/env bash

set -euo pipefail

repo_root=$(cd "$(dirname "$0")/.." && pwd)
sample_path=${1:-}
expected_profile=
expected_level=

test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT

if [[ -z "$sample_path" ]]; then
    # AOSP CTS media test asset, pinned to a repository commit for repeatability.
    cts_commit=cea163f6fda61461bcb0e8d0d9e57865edce0074
    cts_path=cts/tests/tests/media/muxer/CtsMediaMuxerTestCases/video_dovi_1920x1080_60fps_dvhe_08_04.mp4
    sample_path="$test_dir/aosp-dolby-vision-profile-8.mp4"
    url="https://android.googlesource.com/platform/media/cts/+/$cts_commit/$cts_path?format=TEXT"

    curl --fail --location --silent --show-error "$url" |
        base64 --decode >"$sample_path"
    echo "05d03b858803fbd08efdd53e276df04e05b554243fca243924765139901c8e31  $sample_path" |
        sha256sum --check --status
    expected_profile=8
    expected_level=5
fi

arguments=("$sample_path")
if [[ -n "$expected_profile" ]]; then
    arguments+=(--expect-profile "$expected_profile")
fi
if [[ -n "$expected_level" ]]; then
    arguments+=(--expect-level "$expected_level")
fi

python3 "$repo_root/tools/dolby-vision/verify_sample.py" "${arguments[@]}"
