// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace ft::rendering {
namespace rendered_mp4_detail {

struct Range
{
    std::uint64_t begin;
    std::uint64_t end;
};
using U64 = std::uint64_t;
constexpr U64 tag(const char (&s)[5])
{
    return (U64(s[0]) << 24) | (U64(s[1]) << 16) | (U64(s[2]) << 8) | U64(s[3]);
}

inline U64 be(const unsigned char* p, unsigned count)
{
    U64 value = 0;
    for (unsigned i = 0; i < count; ++i) {
        value = (value << 8) | p[i];
    }
    return value;
}

// Fixed-depth traversal only; never loads sample data or allocates based on file content.
template <typename Read>
class Reader
{
public:
    explicit Reader(Read& read)
        : m_read(read)
    {}

    template <typename Visit>
    bool boxes(Range r, Visit visit)
    {
        for (U64 p = r.begin; p < r.end;) {
            std::array<unsigned char, 8> bytes{};
            if (m_budget == 0 || r.end - p < 8 || !m_read(p, bytes.data(), 8)) {
                return false;
            }
            --m_budget;
            U64 n = be(bytes.data(), 4);
            const U64 type = be(bytes.data() + 4, 4);
            U64 header = 8;
            if (n == 1) {
                if (r.end - p < 16 || !m_read(p + 8, bytes.data(), 8)) {
                    return false;
                }
                header = 16;
                n = be(bytes.data(), 8);
            } else if (n == 0) {
                n = r.end - p;
            }
            if (n < header || n > r.end - p || !visit(type, Range{p + header, p + n})) {
                return false;
            }
            p += n;
        }
        return true;
    }

    std::optional<Range> child(Range parent, U64 want, U64 forbidden = 0)
    {
        std::optional<Range> result;
        if (!boxes(parent, [&](U64 type, Range r) {
                if (type == forbidden || (type == want && result)) {
                    return false;
                }
                if (type == want) {
                    result = r;
                }
                return true;
            })) {
            return {};
        }
        return result;
    }

    std::optional<U64> count(U64 size)
    {
        const auto movie = child({0, size}, tag("moov"), tag("moof"));
        std::optional<U64> count;
        if (!movie || !boxes(*movie, [&](U64 type, Range track) {
                if (type == tag("mvex")) {
                    return false;
                }
                if (type != tag("trak")) {
                    return true;
                }
                const auto media = child(track, tag("mdia"));
                const auto handler = media ? child(*media, tag("hdlr")) : std::nullopt;
                std::array<unsigned char, 12> data{};
                if (!handler || handler->end - handler->begin < data.size() ||
                    !m_read(handler->begin, data.data(), 12) || be(data.data(), 4) != 0) {
                    return false;
                }
                if (be(data.data() + 8, 4) != tag("vide")) {
                    return true;
                }
                if (count) {
                    return false;
                }
                const auto info = child(*media, tag("minf"));
                const auto table = info ? child(*info, tag("stbl")) : std::nullopt;
                const auto sizes = table ? child(*table, tag("stsz"), tag("stz2")) : std::nullopt;
                if (!sizes || sizes->end - sizes->begin < data.size() ||
                    !m_read(sizes->begin, data.data(), 12) || be(data.data(), 4) != 0) {
                    return false;
                }
                const U64 n = be(data.data() + 8, 4);
                const U64 bytes = 12 + (be(data.data() + 4, 4) == 0 ? 4 * n : 0);
                if (n == 0 || sizes->end - sizes->begin != bytes) {
                    return false;
                }
                count = n;
                return true;
            })) {
            return {};
        }
        return count;
    }

private:
    Read& m_read;
    unsigned m_budget = 256;
};
} // namespace rendered_mp4_detail

// Only for renderer-owned, non-fragmented MP4. This is metadata, not decode validation.
template <typename Read>
std::optional<std::uint64_t> renderedMp4VideoSamples(std::uint64_t size, Read read)
{
    return rendered_mp4_detail::Reader<Read>(read).count(size);
}
// Shared production/test decision; unknown metadata never authorizes publishing.
inline bool renderedMp4CountMatches(std::optional<std::uint64_t> actual, std::uint64_t expected)
{
    return expected > 0 && actual && *actual == expected;
}

} // namespace ft::rendering
