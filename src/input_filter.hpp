#pragma once

namespace pupshade::input_filter {

/// Keeps keyboard and mouse input away from a Wine/Proton game while the menu
/// is open.
///
/// An X11 grab is not enough under Wine: when a game confines the cursor,
/// Wine already holds the pointer grab, so the game keeps seeing clicks. This
/// rebinds three libX11 imports of Wine's winex11.so in this process
/// (XCheckIfEvent, XWarpPointer, XQueryPointer). While blocking, input events
/// are dropped before Wine reads them, the game cannot warp the pointer, and
/// it sees the cursor frozen where it was. Otherwise every call goes straight
/// through.
///
/// Installed lazily on the first menu opening, never in native Linux games
/// (no winex11.so), and never when an anti-cheat module is loaded.
/// PUPSHADE_INPUT_FILTER=0 turns it off.

/// Installs the filter if possible. Safe to call repeatedly; only the first
/// call does work. Returns true when the filter is active.
bool install();

/// Starts or stops blocking input. No effect unless installed.
void set_blocking(bool blocking);

}  // namespace pupshade::input_filter
