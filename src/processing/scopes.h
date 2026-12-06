// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "warp.h"
#include <array>
#include <cstdint>
namespace ft::processing {
// SDR Rec.709-primary linear RGB scopes. Signal values are encoded using
// the extended sRGB transfer, not broadcast Rec.709 OETF or HDR code values.
// Transparent pixels are omitted; other pixels are unpremultiplied.
// Counts are unweighted by alpha. Out-of-range RGB counts are preserved.
struct ScopeOptions {
    std::size_t levels=256, columns=256, chromaBins=128;
};
struct VideoScopes {
    ScopeOptions options;
    std::uint64_t samples=0, transparent=0;
    std::array<std::uint64_t,3> below{}, above{};
    std::array<std::vector<std::uint64_t>,4> histogram; // R G B Y'
    std::vector<std::uint64_t> waveform; // [column][level], Y'
    std::array<std::vector<std::uint64_t>,3> parade; // [column][level]
    std::vector<std::uint64_t> vectorscope; // [Cr][Cb], both [-0.5,0.5]
};
[[nodiscard]] VideoScopes analyzeScopes(LinearImageView image, ScopeOptions options={},
                                        std::stop_token stop={});
} // namespace ft::processing
