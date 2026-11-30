// SPDX-License-Identifier: GPL-3.0-or-later
#include "bundle_verification_progress.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
#include <vector>

using namespace ft::project_bundle;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            std::cerr << "Failed line " << __LINE__ << ": " << #condition << '\n';                 \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)

int main()
{
    VerificationProgressTracker invalid;
    CHECK(!invalid.start(0, 0));
    CHECK(!invalid.start(-1, 1));
    CHECK(!invalid.start(1, -1));
    CHECK(!invalid.beginFile(0));
    CHECK(!invalid.finishFile());
    CHECK(invalid.start(3, 90));
    CHECK(invalid.beginFile(40));
    CHECK(invalid.advance(13));
    CHECK(invalid.advance(27));
    CHECK(invalid.finishFile());
    CHECK(invalid.beginFile(30));
    CHECK(invalid.finishFile());
    CHECK(invalid.beginFile(20));
    CHECK(invalid.advance(5));
    CHECK(invalid.finishFile());
    CHECK(invalid.complete());
    CHECK(invalid.state().bytesRead == 45);
    CHECK(invalid.state().bytesProcessed == 90);

    VerificationProgressTracker zeros;
    CHECK(zeros.start(2, 0));
    for (int i = 0; i < 2; ++i) {
        CHECK(zeros.beginFile(0));
        CHECK(!zeros.advance(1));
        CHECK(zeros.finishFile());
    }
    CHECK(zeros.complete());

    constexpr auto maxBytes = std::numeric_limits<std::int64_t>::max();
    VerificationProgressTracker boundary;
    CHECK(boundary.start(2, maxBytes));
    CHECK(boundary.beginFile(maxBytes - 7));
    CHECK(boundary.advance(maxBytes - 7));
    CHECK(boundary.finishFile());
    CHECK(boundary.beginFile(7));
    CHECK(boundary.finishFile());
    CHECK(boundary.complete());

    std::mt19937_64 random(0x465452454c4c4953ULL);
    std::uniform_int_distribution<int> count(1, 64);
    std::uniform_int_distribution<std::int64_t> size(0, 1'000'000);
    for (int trial = 0; trial < 10000; ++trial) {
        VerificationProgressTracker tracker;
        std::vector<std::int64_t> sizes(static_cast<std::size_t>(count(random)));
        std::int64_t total = 0;
        for (auto& value : sizes) {
            value = size(random);
            total += value;
        }
        CHECK(tracker.start(static_cast<int>(sizes.size()), total));
        std::int64_t expectedRead = 0;
        for (const auto value : sizes) {
            CHECK(tracker.beginFile(value));
            std::uniform_int_distribution<std::int64_t> readDist(0, value);
            std::int64_t read = readDist(random);
            expectedRead += read;
            while (read > 0) {
                const auto chunk = std::min<std::int64_t>(read, 65536);
                CHECK(tracker.advance(chunk));
                read -= chunk;
            }
            CHECK(tracker.finishFile());
            CHECK(tracker.state().bytesRead == expectedRead);
            CHECK(tracker.state().bytesRead <= tracker.state().bytesProcessed);
            CHECK(tracker.state().bytesProcessed <= tracker.state().totalBytes);
        }
        CHECK(tracker.complete());
    }
    std::cout << "10,000 verification progress scenarios passed\n";
}
