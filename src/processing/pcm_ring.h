// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
namespace ft::processing {
// Preallocated single-producer/single-consumer interleaved int16 PCM queue.
// One producer writes, one consumer reads; no concurrent reset/destruction.
// No heap allocation, mutex or waiting in write/read. Counters use lock-free
// uint32 atomics on supported platforms. Noncopyable, never overwrites unread data.
class PcmRing {
public:
    PcmRing(std::size_t capacityFrames,std::size_t channels);
    PcmRing(const PcmRing&)=delete;
    PcmRing& operator=(const PcmRing&)=delete;
    [[nodiscard]] std::size_t capacity() const noexcept {return capacity_;}
    [[nodiscard]] std::size_t channels() const noexcept {return channels_;}
    // Return accepted/consumed complete frames. Misaligned spans return 0.
    [[nodiscard]] std::size_t write(std::span<const std::int16_t> samples) noexcept;
    // Fills any underrun tail with silence, returns actual consumed frames.
    [[nodiscard]] std::size_t read(std::span<std::int16_t> samples) noexcept;
    // Call on producer only, reflects an acquire snapshot of consumer progress.
    [[nodiscard]] std::size_t queuedForProducer() const noexcept;
    // Both endpoints must be stopped before clearing.
    void reset() noexcept;
private:
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    std::size_t capacity_,channels_;
    std::vector<std::int16_t> data_;
    alignas(64) std::atomic<std::uint32_t> write_{0};
    alignas(64) std::atomic<std::uint32_t> read_{0};
};
} // namespace ft::processing
