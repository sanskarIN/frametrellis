// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <span>
#include <vector>

namespace ft::processing {
// Offline interleaved PCM sample-rate conversion. A symmetric Blackman-windowed
// sinc kernel with rate-dependent low-pass cutoff suppresses downsampling aliasing.
// Input/output sample positions use an exact integer ratio (no drifting clock).
// Edge samples extend the first/last frame; no output clipping or implicit gain.
// Supports 1..8 channels and 8..384 kHz; <= 16 million scalar samples on either
// side. An empty input returns empty output. Non-finite PCM is rejected.
// Output frame count is ceil(inputFrames * outputRate / inputRate).
[[nodiscard]] std::vector<float> resampleAudio(std::span<const float> interleaved,
    unsigned channels, unsigned inputRate, unsigned outputRate);
} // namespace ft::processing
