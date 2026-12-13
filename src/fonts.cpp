#include "fonts.hpp"

// .incbin pulls the TTF bytes straight into .rodata at assemble time: no code
// generator, no runtime file. PUPSHADE_FONT_DIR is set by meson.build.
#define PUPSHADE_INCBIN(symbol, file)     \
  __asm__(                                \
      ".section .rodata\n"                \
      ".balign 16\n"                      \
      ".hidden " #symbol                  \
      "\n"                                \
      ".global " #symbol "\n" #symbol     \
      ":\n"                               \
      ".incbin \"" file                   \
      "\"\n"                              \
      ".hidden " #symbol                  \
      "_end\n"                            \
      ".global " #symbol "_end\n" #symbol \
      "_end:\n"                           \
      ".byte 0\n"                         \
      ".previous\n")

PUPSHADE_INCBIN(pupshade_inter_regular, PUPSHADE_FONT_DIR "/Inter-Regular.ttf");
PUPSHADE_INCBIN(pupshade_inter_semibold, PUPSHADE_FONT_DIR "/Inter-SemiBold.ttf");

extern "C" {
extern const unsigned char pupshade_inter_regular[];
extern const unsigned char pupshade_inter_regular_end[];
extern const unsigned char pupshade_inter_semibold[];
extern const unsigned char pupshade_inter_semibold_end[];
}

namespace pupshade::fonts {

std::span<const unsigned char> inter_regular() {
  return {pupshade_inter_regular, static_cast<size_t>(pupshade_inter_regular_end - pupshade_inter_regular)};
}

std::span<const unsigned char> inter_semibold() {
  return {pupshade_inter_semibold,
          static_cast<size_t>(pupshade_inter_semibold_end - pupshade_inter_semibold)};
}

}  // namespace pupshade::fonts
