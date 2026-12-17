#include "draw/Embedded.hpp"

extern const unsigned char kFontSans[];
extern const std::size_t kFontSans_len;
extern const unsigned char kFontMono[];
extern const std::size_t kFontMono_len;

namespace draw {

const Fonts& embeddedFonts() {
    static const Font sans(kFontSans, kFontSans_len, "DejaVuSans");
    static const Font mono(kFontMono, kFontMono_len, "JetBrainsMono-Regular");
    static const Fonts f{&sans, &mono};
    return f;
}

}  // namespace draw
