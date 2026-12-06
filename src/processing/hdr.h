// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace ft::processing {
// ST 2084: normalized code in [0,1] <-> absolute display luminance in cd/m^2.
[[nodiscard]] double pqToNits(double code);
[[nodiscard]] double nitsToPq(double nits);
// BT.2100 HLG reference OETF and inverse: normalized scene light, NOT display nits.
[[nodiscard]] double sceneToHlg(double scene);
[[nodiscard]] double hlgToScene(double code);
} // namespace ft::processing
