/*
 * Copyright (c) 2026 The ijkplayer contributors
 *
 * Lightweight AVC/HEVC access-unit dependency classification.
 */

#ifndef IJK_AMC_PACKET_DEPENDENCY_H
#define IJK_AMC_PACKET_DEPENDENCY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum IJKAMCNalCodec {
    IJK_AMC_NAL_CODEC_AVC = 0,
    IJK_AMC_NAL_CODEC_HEVC,
} IJKAMCNalCodec;

typedef struct IJKAMCPacketDependency {
    IJKAMCNalCodec codec;
    bool saw_nal;
    bool saw_vcl;
    bool all_vcl_non_reference;
    bool must_keep;
} IJKAMCPacketDependency;

void ijk_amc_packet_dependency_init(
    IJKAMCPacketDependency *dependency,
    IJKAMCNalCodec codec);

void ijk_amc_packet_dependency_observe_nal(
    IJKAMCPacketDependency *dependency,
    const uint8_t *nal,
    size_t nal_size);

bool ijk_amc_packet_dependency_is_disposable(
    const IJKAMCPacketDependency *dependency);

bool ijk_amc_packet_dependency_can_drop(
    const IJKAMCPacketDependency *dependency,
    bool container_disposable);

void ijk_amc_packet_dependency_analyze_annexb(
    IJKAMCNalCodec codec,
    const uint8_t *data,
    size_t size,
    IJKAMCPacketDependency *dependency);

#endif
