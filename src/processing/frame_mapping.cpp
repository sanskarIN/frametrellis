// SPDX-License-Identifier: GPL-3.0-or-later
#include "frame_mapping.h"
#include <numeric>
#include <stdexcept>
namespace ft::processing {
FrameMapping::FrameMapping(std::int64_t first,std::int64_t last,std::int64_t start,
    std::int64_t length,std::int32_t numerator,std::uint32_t denominator)
    : start_(start),length_(length),numerator_(numerator),denominator_(denominator)
{
    if(first<0||last<first||last>1'000'000'000||start<first||start>last||
        length<1||length>1'000'000'000||numerator< -1'000'000||numerator>1'000'000||
        !denominator||denominator>1'000'000)
        throw std::invalid_argument("invalid frame mapping");
    const auto d=std::gcd(static_cast<std::int64_t>(numerator),static_cast<std::int64_t>(denominator));
    numerator_=static_cast<std::int32_t>(numerator/d);
    denominator_=static_cast<std::uint32_t>(denominator/d);
    // Bounds imply products below 2e15, safely within signed 64-bit.
    const auto end=start_*denominator_+(length_-1)*numerator_;
    if(end<first*denominator_||end>last*denominator_)
        throw std::invalid_argument("frame mapping exceeds source handles");
}
FramePosition FrameMapping::at(std::int64_t offset) const
{
    if(offset<0||offset>=length_)throw std::out_of_range("timeline offset outside mapping");
    const auto position=start_*denominator_+offset*numerator_;
    return {position/denominator_,static_cast<std::uint32_t>(position%denominator_),denominator_};
}
std::int64_t FrameMapping::nearest(std::int64_t offset) const
{
    const auto p=at(offset);
    // Half ties choose the later source frame, even during reverse playback.
    return p.floor+(2*p.fraction>=p.denominator?1:0);
}
} // namespace ft::processing
