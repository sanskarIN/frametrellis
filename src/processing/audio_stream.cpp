// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_stream.h"
#include "audio_kernel.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace ft::processing {
namespace {
// Bound work and allocations per call, not total recording size. The lifetime
// limit keeps all rational clock multiplications representable in uint64_t.
constexpr std::uint64_t maxFrames=1'000'000'000'000ULL;
constexpr std::size_t maxSamples=16'000'000;
}
AudioResampleStream::AudioResampleStream(unsigned channels,unsigned inputRate,unsigned outputRate)
    : channels_(channels),step_(0),phases_(0),radius_(0),cutoff_(0),cached_(false)
{
    if(channels<1||channels>8||inputRate<8000||inputRate>384000||outputRate<8000||outputRate>384000)
        throw std::invalid_argument("invalid stream geometry");
    const auto divisor=std::gcd(inputRate,outputRate);
    step_=inputRate/divisor;
    phases_=outputRate/divisor;
    if(step_==phases_)return;
    cutoff_=0.94*std::min(1.0,static_cast<double>(outputRate)/inputRate);
    radius_=static_cast<unsigned>(std::ceil(16/cutoff_));
    const auto taps=2*static_cast<std::size_t>(radius_);
    cached_=static_cast<std::uint64_t>(phases_)*taps<=1'000'000;
    coefficients_.resize(cached_?phases_*taps:taps);
    if(cached_)for(unsigned phase=0;phase<phases_;++phase)
        detail::makeKernel(std::span<double>(coefficients_).subspan(phase*taps,taps),
                           static_cast<int>(radius_),static_cast<double>(phase)/phases_,cutoff_);
}
std::vector<float> AudioResampleStream::push(std::span<const float> samples)
{
    if(finished_)throw std::logic_error("audio stream is already finished");
    return process(samples,false);
}
std::vector<float> AudioResampleStream::finish()
{
    if(finished_)return {};
    auto result=process({},true);
    finished_=true;
    return result;
}
void AudioResampleStream::reset() noexcept
{
    history_.clear();
    received_=emitted_=origin_=0;
    finished_=false;
}
std::vector<float> AudioResampleStream::process(std::span<const float> samples,bool final)
{
    if(samples.size()>maxSamples||samples.size()%channels_)
        throw std::invalid_argument("invalid PCM chunk");
    for(float sample:samples)if(!std::isfinite(sample))
        throw std::invalid_argument("non-finite PCM sample");
    const auto added=samples.size()/channels_;
    if(added>maxFrames-received_)throw std::length_error("audio stream clock limit");
    const auto total=received_+added;
    // Output base is floor(n*step/phases). Until EOF it must be < total-radius.
    const auto safe=final?total:(total>radius_?total-radius_:0);
    const auto target=(safe*phases_+step_-1)/step_;
    if(target<emitted_||target-emitted_>maxSamples/channels_)
        throw std::length_error("audio output chunk too large; use smaller input chunks");
    if(radius_==0){
        std::vector<float> result(samples.begin(),samples.end());
        received_=total; emitted_=target; origin_=total;
        return result;
    }
    const auto taps=2*static_cast<std::size_t>(radius_);
    std::vector<float> result(static_cast<std::size_t>(target-emitted_)*channels_);
    // No state is committed until every output is computed. A failed push
    // (including overflow on high-amplitude input) can be retried or reset.
    const auto previousSize=history_.size();
    history_.insert(history_.end(),samples.begin(),samples.end());
    try {
        for(auto out=emitted_;out<target;++out){
            const auto pos=out*step_;
            const auto base=static_cast<std::int64_t>(pos/phases_);
            const auto phase=static_cast<unsigned>(pos%phases_);
            std::span<double> kernel(coefficients_);
            if(cached_)kernel=kernel.subspan(phase*taps,taps);
            else detail::makeKernel(kernel,static_cast<int>(radius_),
                                    static_cast<double>(phase)/phases_,cutoff_);
            double sums[8]{};
            for(int offset=1-static_cast<int>(radius_);offset<=static_cast<int>(radius_);++offset){
                const auto source=static_cast<std::uint64_t>(std::clamp(base+offset,std::int64_t{0},
                                                           static_cast<std::int64_t>(total-1)));
                const auto src=static_cast<std::size_t>(source-origin_)*channels_;
                const auto weight=kernel[static_cast<std::size_t>(offset+static_cast<int>(radius_)-1)];
                for(unsigned c=0;c<channels_;++c)sums[c]+=history_[src+c]*weight;
            }
            for(unsigned c=0;c<channels_;++c){
                if(!std::isfinite(sums[c])||std::abs(sums[c])>std::numeric_limits<float>::max())
                    throw std::overflow_error("resampled PCM outside float range");
                result[static_cast<std::size_t>(out-emitted_)*channels_+c]=static_cast<float>(sums[c]);
            }
        }
    }catch(...){history_.resize(previousSize);throw;}
    // Keep only the past support of the next output sample, never drop the
    // last received frame (needed when the next input block is empty at EOF).
    const auto nextBase=target*step_/phases_;
    const auto firstNeeded=nextBase>=radius_?nextBase-radius_+1:0;
    const auto keepFrom=total?std::min(firstNeeded,total-1):0;
    if(final){history_.clear();origin_=total;}
    else {
        const auto drop=static_cast<std::size_t>(keepFrom-origin_)*channels_;
        history_.erase(history_.begin(),history_.begin()+static_cast<std::ptrdiff_t>(drop));
        origin_=keepFrom;
    }
    received_=total;emitted_=target;
    return result;
}
} // namespace ft::processing
