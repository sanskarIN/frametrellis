// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#pragma once

#include <cstdint>
#include <limits>

namespace ft::rendering {

// The MLT media probe quantizes to a 1000 fps time base. Reserve two
// milliseconds for container timescale rounding and probe quantization.
// This remains below one video frame throughout the supported 1..240 fps
// range. With AAC present retain the legacy container-duration tolerance:
// encoder padding and track end timestamps can extend aggregate duration.
constexpr std::int64_t exportDurationToleranceUs(bool includeAudio,
                                                std::int64_t threeFrameUs)
{
    if (!includeAudio) {
        return 2'000;
    }
    constexpr std::int64_t paddingUs = 50'000;
    if (threeFrameUs < 0 ||
        threeFrameUs > std::numeric_limits<std::int64_t>::max() - paddingUs) {
        return -1;
    }
    return threeFrameUs + paddingUs;
}

constexpr bool encodedDurationMatches(std::int64_t actualUs, std::int64_t expectedUs,
                                      std::int64_t toleranceUs)
{
    if (actualUs <= 0 || expectedUs <= 0 || toleranceUs < 0) {
        return false;
    }
    const std::int64_t difference =
        actualUs > expectedUs ? actualUs - expectedUs : expectedUs - actualUs;
    return difference <= toleranceUs;
}

} // namespace ft::rendering
