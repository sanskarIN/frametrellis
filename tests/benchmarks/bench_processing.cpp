// SPDX-License-Identifier: GPL-3.0-or-later
#include "processing/interval_index.h"
#include "processing/shot_model.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <random>
#include <tuple>
#include <vector>
using namespace ft::processing;
using Clock = std::chrono::steady_clock;
int main()
{
    std::mt19937 rng(19);
    std::uniform_int_distribution<std::int64_t> start(0, 10000000), length(1, 3000);
    std::vector<Interval> clips, queries;
    for (std::uint64_t i = 0; i < 100000; ++i) {
        auto s = start(rng);
        clips.push_back({s, s + length(rng), i});
    }
    for (int i = 0; i < 2000; ++i) {
        auto s = start(rng);
        queries.push_back({s, s + 250, 0});
    }
    auto startTime = Clock::now();
    const IntervalIndex index(clips);
    auto elapsed = [](auto t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); };
    std::cout << "Index build ms: " << elapsed(startTime) << '\n';
    startTime = Clock::now();
    std::uint64_t indexed = 0, brute = 0;
    for (const auto& q : queries) for (const auto& c : index.overlaps(q.start, q.end)) indexed += c.id + 1;
    const auto indexTime = elapsed(startTime);
    startTime = Clock::now();
    for (const auto& q : queries) {
        std::vector<Interval> matches;
        for (const auto& c : clips) if (c.start < q.end && c.end > q.start) matches.push_back(c);
        std::sort(matches.begin(), matches.end(), [](auto a, auto b) {
            return std::tie(a.start, a.end, a.id) < std::tie(b.start, b.end, b.id);
        });
        for (const auto& c : matches) brute += c.id + 1;
    }
    const auto bruteTime = elapsed(startTime);
    std::cout << "Indexed query ms: " << indexTime << "\nLinear scan + sort ms: " << bruteTime
              << "\nChecksums: " << indexed << ", " << brute << '\n';
    if (indexed != brute) return 1;
    for (const auto& dims : {std::pair{1920u, 1080u}, std::pair{3840u, 2160u}, std::pair{7680u, 4320u}}) {
        auto [w, h] = dims;
        const auto bytes = static_cast<std::size_t>(w) * h * 3;
        std::vector<std::uint8_t> a(bytes, 40), b(bytes, 150);
        startTime = Clock::now();
        double checksum = 0;
        for (int i = 0; i < 30; ++i) checksum += compareFrames({a,w,h,w*3,3},{b,w,h,w*3,3})[0];
        std::cout << w << 'x' << h << " frame comparison mean ms: " << elapsed(startTime)/30
                  << "; checksum: " << checksum << '\n';
    }
}
