// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "media/waveform_peak_index.h"

#include <chrono>
#include <iostream>
#include <random>
#include <string_view>
#include <utility>

namespace {

using ft::media::detail::WaveformPeakIndex;

std::uint8_t flatMax(std::span<const std::uint8_t> data, std::size_t begin, std::size_t end)
{
    end = std::min(end, data.size());
    if (begin >= end) {
        return 0;
    }
    const auto chunk = data.subspan(begin, end - begin);
    return *std::max_element(chunk.begin(), chunk.end());
}

bool verify()
{
    std::mt19937 random(0x46545746u);
    constexpr std::size_t sizes[] = {0,   1,   63,  64,  65,   127,  128,  129,
                                     191, 193, 255, 257, 1001, 8193, 65537};
    std::size_t checked = 0;
    for (const auto size : sizes) {
        // Use a broad but sparse signal. A saturated random signal would
        // trivially return 255 on almost every long query.
        std::vector<std::uint8_t> peaks(size);
        for (auto& peak : peaks) {
            const auto number = random();
            peak = static_cast<std::uint8_t>(number % 97 == 0 ? number % 256 : number % 11);
        }
        const WaveformPeakIndex index(peaks);
        if (index.indexBytes() > peaks.size() / 32) {
            return false;
        }
        for (std::size_t i = 0; i < 2000; ++i) {
            const auto a = random() % (size + 67);
            const auto b = random() % (size + 67);
            const auto begin = i % 5 == 0 ? a : std::min(a, b);
            const auto end = i % 5 == 0 ? b : std::max(a, b);
            if (index.maximum(peaks, begin, end) != flatMax(peaks, begin, end)) {
                std::cerr << "Wrong maximum: size=" << size << ", range=[" << begin << ',' << end
                          << ")\n";
                return false;
            }
            ++checked;
        }
    }
    // Maxima on either side of the exact half-open slice must not bleed in.
    std::vector<std::uint8_t> edges(1025, 17);
    for (const std::size_t left : {0, 1, 63, 64, 65, 127, 128}) {
        for (const std::size_t right : {256, 257, 511, 512, 513, 1024, 1025}) {
            if (left != 0) {
                edges[left - 1] = 255;
            }
            if (right < edges.size()) {
                edges[right] = 254;
            }
            const WaveformPeakIndex index(edges);
            if (index.maximum(edges, left, right) != 17) {
                return false;
            }
            std::fill(edges.begin(), edges.end(), 17);
            ++checked;
        }
    }
    std::cout << "Checked " << checked << " exact waveform intervals\n";
    return true;
}

template <class F>
auto benchmark(F&& query, std::size_t binCount, std::size_t width)
{
    const auto start = std::chrono::steady_clock::now();
    std::size_t sum = 0;
    for (std::size_t pass = 0; pass < 20; ++pass) {
        for (std::size_t x = 0; x < width; ++x) {
            const auto begin = x * binCount / width;
            const auto end = ((x + 1) * binCount + width - 1) / width;
            sum += query(begin, end);
        }
    }
    const std::chrono::duration<double, std::milli> elapsed =
        std::chrono::steady_clock::now() - start;
    return std::pair(sum, elapsed.count());
}

bool measure()
{
    std::mt19937 random(0x46545746u);
    // 24 hours at the default 100 bins/s. No decoded audio or GUI allocation
    // is included; these are redraw peak queries only.
    std::vector<std::uint8_t> peaks(8'640'000);
    for (auto& peak : peaks) {
        peak = static_cast<std::uint8_t>(random() % 256);
    }
    const auto setup = std::chrono::steady_clock::now();
    const WaveformPeakIndex index(peaks);
    const std::chrono::duration<double, std::milli> build =
        std::chrono::steady_clock::now() - setup;
    std::cout << "Index build: " << build.count() << " ms; " << index.indexBytes() << " bytes\n";
    for (const std::size_t width : {512, 1920}) {
        const auto flat =
            benchmark([&](auto a, auto b) { return flatMax(peaks, a, b); }, peaks.size(), width);
        const auto indexed = benchmark([&](auto a, auto b) { return index.maximum(peaks, a, b); },
                                       peaks.size(), width);
        if (flat.first != indexed.first) {
            return false;
        }
        std::cout << width << " px, 20 redraws: " << flat.second << " ms flat; " << indexed.second
                  << " ms indexed\n";
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    return verify() && (argc <= 1 || std::string_view(argv[1]) != "--benchmark" || measure()) ? 0
                                                                                              : 1;
}
