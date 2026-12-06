// SPDX-License-Identifier: GPL-3.0-or-later
#include "pcm_ring.h"
#include <algorithm>
#include <stdexcept>
namespace ft::processing {
namespace {
std::size_t checkedSize(std::size_t capacity,std::size_t channels)
{
    // Power-of-two capacity makes physical addressing correct across uint32 wrap.
    if(!capacity||capacity>1'048'576||(capacity&(capacity-1))||!channels||channels>8)
        throw std::invalid_argument("invalid PCM ring dimensions");
    return capacity*channels;
}
}
PcmRing::PcmRing(std::size_t capacity,std::size_t channels)
    : capacity_(capacity),channels_(channels),data_(checkedSize(capacity,channels)) {}
std::size_t PcmRing::queuedForProducer() const noexcept
{
    return static_cast<std::uint32_t>(write_.load(std::memory_order_relaxed)-read_.load(std::memory_order_acquire));
}
std::size_t PcmRing::write(std::span<const std::int16_t> samples) noexcept
{
    if(samples.size()%channels_)return 0;
    const auto head=write_.load(std::memory_order_relaxed);
    const auto tail=read_.load(std::memory_order_acquire);
    const auto count=std::min(samples.size()/channels_,capacity_-static_cast<std::uint32_t>(head-tail));
    const auto offset=static_cast<std::size_t>(head)&(capacity_-1);
    const auto first=std::min(count,capacity_-offset);
    if(first)std::copy_n(samples.data(),first*channels_,data_.data()+offset*channels_);
    if(count>first)std::copy_n(samples.data()+first*channels_,(count-first)*channels_,data_.data());
    write_.store(head+static_cast<std::uint32_t>(count),std::memory_order_release);
    return count;
}
std::size_t PcmRing::read(std::span<std::int16_t> samples) noexcept
{
    if(samples.size()%channels_){std::fill(samples.begin(),samples.end(),0);return 0;}
    const auto tail=read_.load(std::memory_order_relaxed);
    const auto head=write_.load(std::memory_order_acquire);
    const auto count=std::min(samples.size()/channels_,static_cast<std::size_t>(static_cast<std::uint32_t>(head-tail)));
    const auto offset=static_cast<std::size_t>(tail)&(capacity_-1);
    const auto first=std::min(count,capacity_-offset);
    if(first)std::copy_n(data_.data()+offset*channels_,first*channels_,samples.data());
    if(count>first)std::copy_n(data_.data(),(count-first)*channels_,samples.data()+first*channels_);
    std::fill(samples.subspan(count*channels_).begin(),samples.end(),0);
    read_.store(tail+static_cast<std::uint32_t>(count),std::memory_order_release);
    return count;
}
void PcmRing::reset() noexcept
{
    write_.store(0,std::memory_order_relaxed);read_.store(0,std::memory_order_relaxed);
}
} // namespace ft::processing
