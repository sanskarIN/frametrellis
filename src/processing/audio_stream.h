// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ft::processing {
// Stateful, interleaved floating-point PCM conversion. The symmetric filter
// requires future input; push emits only frames with complete right support.
// finish extends the last frame and emits the remainder. Chunk boundaries do
// not affect output. Allocation occurs on the calling thread; not RT-safe.
class AudioResampleStream {
public:
    AudioResampleStream(unsigned channels, unsigned inputRate, unsigned outputRate);
    AudioResampleStream(const AudioResampleStream&) = delete;
    AudioResampleStream& operator=(const AudioResampleStream&) = delete;
    [[nodiscard]] std::vector<float> push(std::span<const float> samples);
    [[nodiscard]] std::vector<float> finish(); // idempotent after success
    void reset() noexcept; // discard all pending input, preserve coefficients
    [[nodiscard]] std::uint64_t inputFrames() const noexcept { return received_; }
    [[nodiscard]] std::uint64_t outputFrames() const noexcept { return emitted_; }
    [[nodiscard]] std::size_t bufferedFrames() const noexcept { return history_.size()/channels_; }
    [[nodiscard]] unsigned latencyInputFrames() const noexcept { return radius_; }
private:
    [[nodiscard]] std::vector<float> process(std::span<const float> samples, bool final);
    unsigned channels_, step_, phases_, radius_;
    double cutoff_;
    bool cached_, finished_ = false;
    std::vector<double> coefficients_;
    std::vector<float> history_;
    std::uint64_t received_ = 0, emitted_ = 0, origin_ = 0;
};
} // namespace ft::processing
