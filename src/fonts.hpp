#pragma once

#include <cstddef>
#include <span>

/// Inter (SIL Open Font License, assets/fonts/OFL.txt), embedded in the
/// library so the menu never depends on files inside the Steam runtime
/// container.
namespace pupshade::fonts {

std::span<const unsigned char> inter_regular();
std::span<const unsigned char> inter_semibold();

}  // namespace pupshade::fonts
