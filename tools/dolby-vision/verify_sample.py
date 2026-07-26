#!/usr/bin/env python3

"""Verify Dolby Vision signalling and RPU presence in a short MP4/MOV sample."""

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path


def fail(message):
    raise RuntimeError(message)


def run(command, *, text=False):
    try:
        return subprocess.run(
            command,
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=text,
        ).stdout
    except FileNotFoundError:
        fail(f"required command not found: {command[0]}")
    except subprocess.CalledProcessError as error:
        details = error.stderr.strip() if error.stderr else "no diagnostics"
        fail(f"{command[0]} failed: {details}")


def first_video_stream(sample):
    output = run(
        [
            "ffprobe",
            "-v",
            "error",
            "-select_streams",
            "v:0",
            "-show_streams",
            "-show_entries",
            "stream=index,codec_name,codec_tag_string,width,height:stream_side_data",
            "-of",
            "json",
            str(sample),
        ],
        text=True,
    )
    streams = json.loads(output).get("streams", [])
    if not streams:
        fail("sample has no video stream")
    return streams[0]


def dovi_configuration(stream):
    for side_data in stream.get("side_data_list", []):
        if side_data.get("side_data_type") == "DOVI configuration record":
            return side_data
    fail("FFmpeg did not expose an AV_PKT_DATA_DOVI_CONF record")


def annex_b_nal_units(bitstream):
    starts = []
    position = 0
    marker = b"\x00\x00\x01"
    while True:
        position = bitstream.find(marker, position)
        if position < 0:
            break
        starts.append(position + len(marker))
        position += len(marker)

    for index, start in enumerate(starts):
        end = starts[index + 1] - len(marker) if index + 1 < len(starts) else len(bitstream)
        while end > start and bitstream[end - 1] == 0:
            end -= 1
        if end > start:
            yield bitstream[start:end]


def verify_rpu_nals(sample):
    bitstream = run(
        [
            "ffmpeg",
            "-v",
            "error",
            "-nostdin",
            "-t",
            "5",
            "-i",
            str(sample),
            "-map",
            "0:v:0",
            "-c:v",
            "copy",
            "-bsf:v",
            "hevc_mp4toannexb",
            "-f",
            "hevc",
            "pipe:1",
        ]
    )

    rpu_nals = [
        nal for nal in annex_b_nal_units(bitstream)
        if ((nal[0] >> 1) & 0x3f) == 62
    ]
    if not rpu_nals:
        fail("no Dolby Vision RPU (HEVC NAL type 62) found")

    digest = hashlib.sha256()
    for nal in rpu_nals:
        digest.update(nal)
    return len(bitstream), len(rpu_nals), digest.hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("sample", type=Path)
    parser.add_argument("--expect-profile", type=int)
    parser.add_argument("--expect-level", type=int)
    args = parser.parse_args()

    if not args.sample.is_file():
        fail(f"sample not found: {args.sample}")
    for command in ("ffprobe", "ffmpeg"):
        if shutil.which(command) is None:
            fail(f"required command not found: {command}")

    stream = first_video_stream(args.sample)
    if stream.get("codec_name") != "hevc":
        fail(f"expected HEVC, got {stream.get('codec_name')}")

    dovi = dovi_configuration(stream)
    profile = int(dovi.get("dv_profile", -1))
    level = int(dovi.get("dv_level", -1))
    if profile not in (5, 8):
        fail(f"sample profile {profile} is outside the supported Profile 5/8 scope")
    if args.expect_profile is not None and profile != args.expect_profile:
        fail(f"expected profile {args.expect_profile}, got {profile}")
    if args.expect_level is not None and level != args.expect_level:
        fail(f"expected level {args.expect_level}, got {level}")
    if int(dovi.get("rpu_present_flag", 0)) != 1:
        fail("DOVI configuration does not advertise RPU metadata")
    if int(dovi.get("bl_present_flag", 0)) != 1:
        fail("DOVI configuration does not advertise a base layer")

    elementary_size, rpu_count, rpu_digest = verify_rpu_nals(args.sample)
    compatibility_id = int(dovi.get("dv_bl_signal_compatibility_id", 0))

    print("Dolby Vision sample verification passed")
    print(
        f"  stream: HEVC {stream.get('width')}x{stream.get('height')} "
        f"tag={stream.get('codec_tag_string')}"
    )
    print(
        f"  signal: dvhe.{profile:02d}.{level:02d} "
        f"BL+RPU compatibility-id={compatibility_id}"
    )
    print(
        f"  payload: {elementary_size} bytes, {rpu_count} RPU NAL units, "
        f"sha256={rpu_digest}"
    )
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, ValueError, json.JSONDecodeError) as error:
        print(f"Dolby Vision sample verification failed: {error}", file=sys.stderr)
        sys.exit(1)
