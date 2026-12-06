// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <stdexcept>
namespace ft::processing::detail {
inline constexpr double pi=std::numbers::pi_v<double>;
// This is a symmetric FIR with phase-dependent weights, normalized for unity DC.
inline void makeKernel(std::span<double> weights,int radius,double fraction,double cutoff)
{
    double total=0;
    for (int offset=1-radius;offset<=radius;++offset) {
        const double x=offset-fraction;
        const double angle=pi*x/radius;
        const double window=std::abs(x)>=radius ? 0 : 0.42+0.5*std::cos(angle)+0.08*std::cos(2*angle);
        const double q=pi*cutoff*x;
        const double weight=cutoff*(q==0 ? 1 : std::sin(q)/q)*window;
        weights[static_cast<std::size_t>(offset+radius-1)]=weight;
        total+=weight;
    }
    if (!std::isfinite(total)||std::abs(total)<1e-12)throw std::runtime_error("invalid resampling kernel");
    for(double& weight:weights)weight/=total;
}
} // namespace ft::processing::detail
