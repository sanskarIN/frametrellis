// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ft::media::detail {

/// Exact range maximum for an immutable waveform. Each complete group of 64
/// bins occupies one leaf and one internal byte on average. Partial groups
/// are read from the source, so an out-of-window peak never bleeds into a pixel.
class WaveformPeakIndex
{
public:
    explicit WaveformPeakIndex(std::span<const std::uint8_t> peaks)
        : m_leaves(peaks.size() / kBlock)
        , m_tree(2 * m_leaves)
    {
        for (std::size_t leaf = 0; leaf < m_leaves; ++leaf) {
            m_tree[m_leaves + leaf] = scan(peaks.subspan(leaf * kBlock, kBlock));
        }
        for (auto node = m_leaves; node > 1;) {
            --node;
            m_tree[node] = std::max(m_tree[2 * node], m_tree[2 * node + 1]);
        }
    }

    /// @p peaks must be the same immutable sequence passed to the constructor.
    /// Returns 0 for an empty or reversed range; clamps both endpoints.
    [[nodiscard]] std::uint8_t maximum(std::span<const std::uint8_t> peaks, std::size_t begin,
                                       std::size_t end) const
    {
        end = std::min(end, peaks.size());
        if (begin >= end) {
            return 0;
        }
        if (end - begin < 2 * kBlock) {
            return scan(peaks.subspan(begin, end - begin));
        }

        const auto first = begin / kBlock + (begin % kBlock != 0);
        const auto last = end / kBlock;
        std::uint8_t level = std::max(scan(peaks.subspan(begin, first * kBlock - begin)),
                                      scan(peaks.subspan(last * kBlock, end - last * kBlock)));
        // Half-open segment-tree range over complete groups.
        auto left = first + m_leaves;
        auto right = last + m_leaves;
        while (left < right) {
            if (left % 2 != 0) {
                level = std::max(level, m_tree[left++]);
            }
            if (right % 2 != 0) {
                level = std::max(level, m_tree[--right]);
            }
            left /= 2;
            right /= 2;
        }
        return level;
    }

    [[nodiscard]] std::size_t indexBytes() const { return m_tree.size(); }

private:
    static constexpr std::size_t kBlock = 64;

    static std::uint8_t scan(std::span<const std::uint8_t> peaks)
    {
        std::uint8_t peak = 0;
        for (const auto value : peaks) {
            peak = std::max(peak, value);
        }
        return peak;
    }

    std::size_t m_leaves;
    std::vector<std::uint8_t> m_tree;
};

} // namespace ft::media::detail
