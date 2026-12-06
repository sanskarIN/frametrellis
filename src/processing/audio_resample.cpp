// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_resample.h"
#include "audio_kernel.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace ft::processing {
namespace {
constexpr std::size_t maxSamples=16'000'000;
using detail::makeKernel;
} // namespace
std::vector<float> resampleAudio(std::span<const float> input,unsigned channels,
                                 unsigned inputRate,unsigned outputRate)
{
    if(channels<1||channels>8||inputRate<8000||inputRate>384000||outputRate<8000||outputRate>384000||
       input.size()>maxSamples||input.size()%channels)
        throw std::invalid_argument("invalid audio resampling geometry");
    for(float x:input)if(!std::isfinite(x))throw std::invalid_argument("non-finite PCM sample");
    if(input.empty())return {};
    if(inputRate==outputRate)return {input.begin(),input.end()};
    const auto frames=input.size()/channels;
    const auto outFrames=(static_cast<std::uint64_t>(frames)*outputRate+inputRate-1)/inputRate;
    if(outFrames>maxSamples/channels)throw std::invalid_argument("resampled audio exceeds sample limit");
    const unsigned divisor=std::gcd(inputRate,outputRate);
    const unsigned step=inputRate/divisor,phases=outputRate/divisor;
    const double cutoff=0.94*std::min(1.0,static_cast<double>(outputRate)/inputRate);
    // 16 zero crossings per side at the filtered bandwidth. Longer kernels are
    // needed for aggressive downsampling; the supported rates bound the radius.
    const int radius=static_cast<int>(std::ceil(16/cutoff));
    const auto taps=static_cast<std::size_t>(2*radius);
    // Common video/audio rates have few rational phases; cache exactly, never
    // quantize time. Unusual rates use a bounded scratch kernel instead.
    const bool cache=static_cast<std::uint64_t>(phases)*taps<=1'000'000;
    std::vector<double> coefficients(cache?phases*taps:taps);
    if(cache)for(unsigned phase=0;phase<phases;++phase)
        makeKernel(std::span<double>(coefficients).subspan(phase*taps,taps),radius,
                   static_cast<double>(phase)/phases,cutoff);
    std::vector<float> result(static_cast<std::size_t>(outFrames)*channels);
    const auto last=static_cast<std::int64_t>(frames-1);
    std::uint64_t position=0;
    for(std::size_t frame=0;frame<outFrames;++frame,position+=step){
        const auto base=static_cast<std::int64_t>(position/phases);
        const auto phase=static_cast<unsigned>(position%phases);
        std::span<double> kernel(coefficients);
        if(cache)kernel=kernel.subspan(phase*taps,taps);
        else makeKernel(kernel,radius,static_cast<double>(phase)/phases,cutoff);
        // One kernel for all channels, with separate accumulators to preserve
        // interchannel phase. Clamp the source index, not the output sample.
        double sums[8]{};
        for(int offset=1-radius;offset<=radius;++offset){
            const auto src=static_cast<std::size_t>(std::clamp(base+offset,std::int64_t{0},last))*channels;
            const double weight=kernel[static_cast<std::size_t>(offset+radius-1)];
            for(unsigned channel=0;channel<channels;++channel)sums[channel]+=input[src+channel]*weight;
        }
        for(unsigned channel=0;channel<channels;++channel){
            const double v=sums[channel];
            if(!std::isfinite(v)||std::abs(v)>std::numeric_limits<float>::max())
                throw std::overflow_error("resampled PCM outside float range");
            result[frame*channels+channel]=static_cast<float>(v);
        }
    }
    return result;
}
} // namespace ft::processing
