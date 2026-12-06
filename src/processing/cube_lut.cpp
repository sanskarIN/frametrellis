// SPDX-License-Identifier: GPL-3.0-or-later
#include "cube_lut.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace ft::processing {
namespace {
constexpr std::size_t maxBytes = 128 * 1024 * 1024;
std::string_view trim(std::string_view s)
{
    const auto first = s.find_first_not_of(" \t\r");
    if (first == s.npos) return {};
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}
std::string_view take(std::string_view& s)
{
    s = trim(s);
    const auto end = s.find_first_of(" \t\r");
    const auto token = s.substr(0, end);
    s = end == s.npos ? std::string_view{} : trim(s.substr(end));
    return token;
}
[[noreturn]] void fail(std::size_t line, const char* reason)
{
    throw std::invalid_argument("cube line " + std::to_string(line) + ": " + reason);
}
template<class T> T number(std::string_view token, std::size_t line)
{
    if (token.starts_with('+')) {
        token.remove_prefix(1);
        if (token.starts_with('-') || token.starts_with('+')) fail(line, "invalid sign");
    }
    if (token.empty()) fail(line, "missing number");
    T result{};
    const auto parsed = std::from_chars(token.data(), token.data() + token.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size() ||
        !std::isfinite(static_cast<double>(result))) fail(line, "invalid number");
    return result;
}
Rgb triple(std::string_view s, std::size_t line)
{
    Rgb v{};
    for (auto& x : v) x = number<double>(take(s), line);
    if (!s.empty()) fail(line, "expected exactly three values");
    return v;
}
std::string_view stripComment(std::string_view s)
{
    bool quoted = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"') quoted = !quoted;
        if (s[i] == '#' && !quoted) return s.substr(0, i);
    }
    return s;
}
}
CubeLut::CubeLut(Lut3D lut, Rgb minimum, Rgb maximum)
    : lut_(std::move(lut)), min_(minimum), max_(maximum)
{
    for (std::size_t i = 0; i < 3; ++i)
        if (!std::isfinite(min_[i]) || !std::isfinite(max_[i]) || !(min_[i] < max_[i]) ||
            !std::isfinite(max_[i] - min_[i])) throw std::invalid_argument("invalid LUT domain");
}
Rgb CubeLut::sample(Rgb input) const
{
    for (std::size_t i = 0; i < 3; ++i) {
        if (!std::isfinite(input[i])) throw std::invalid_argument("invalid LUT input");
        input[i] = (std::clamp(input[i], min_[i], max_[i]) - min_[i]) / (max_[i] - min_[i]);
    }
    return lut_.sample(input);
}
CubeLut parseCubeLut(std::string_view text)
{
    if (text.size() > maxBytes) throw std::invalid_argument("cube file exceeds size limit");
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    std::size_t edge = 0, line = 0;
    bool minSeen = false, maxSeen = false, titleSeen = false;
    Rgb min{0,0,0}, max{1,1,1};
    std::vector<Rgb> rows;
    while (!text.empty()) {
        ++line;
        const auto end = text.find('\n');
        const auto raw = text.substr(0, end);
        text = end == text.npos ? std::string_view{} : text.substr(end + 1);
        if (raw.size() > 4096) fail(line, "line too long");
        auto rest = trim(stripComment(raw));
        if (rest.empty()) continue;
        const auto original = rest;
        const auto key = take(rest);
        if (key == "TITLE" || key == "DOMAIN_MIN" || key == "DOMAIN_MAX" || key == "LUT_3D_SIZE") {
            if (!rows.empty()) fail(line, "header after data");
            if (key == "TITLE") {
                if (titleSeen || rest.size() < 2 || rest.front() != '"' || rest.back() != '"' ||
                    rest.substr(1, rest.size()-2).find('"') != rest.npos) fail(line, "invalid title");
                titleSeen = true;
            } else if (key == "LUT_3D_SIZE") {
                if (edge != 0) fail(line, "duplicate size");
                edge = number<std::size_t>(take(rest), line);
                if (edge < 2 || edge > 129 || !rest.empty()) fail(line, "unsupported size");
            } else {
                auto& seen = key == "DOMAIN_MIN" ? minSeen : maxSeen;
                if (seen) fail(line, "duplicate domain");
                seen = true;
                (key == "DOMAIN_MIN" ? min : max) = triple(rest, line);
            }
        } else {
            if (!edge || rows.size() >= edge * edge * edge) fail(line, "unexpected data");
            rows.push_back(triple(original, line));
        }
    }
    if (!edge || rows.size() != edge * edge * edge) fail(line, "incomplete LUT");
    return CubeLut(Lut3D(edge, std::move(rows)), min, max);
}
} // namespace ft::processing
