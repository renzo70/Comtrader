#ifndef COMTRADER_CORE_QUOTED_HPP
#define COMTRADER_CORE_QUOTED_HPP

#include <cstddef>
#include <string>

// Text from a file, quoted in a message: what is not text (a control
// character, a byte that is not UTF-8) as '?', and at most 60 characters,
// so that a file of garbage gives a message that can be read.
inline std::string quotedText(const std::string& s) {
    std::string out = "'";
    std::size_t chars = 0, i = 0;
    while (i < s.size() && chars < 60) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        bool ok = n > 0 && i + n <= s.size();
        for (std::size_t k = 1; ok && k < n; ++k) ok = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
        if (!ok) n = 1;
        if (!ok || (n == 1 && (c < 0x20 || c == 0x7F))) {
            if (!(c == '\r' || c == '\n')) out += '?';
            else { i += n; continue; }
        } else {
            out.append(s, i, n);
        }
        i += n;
        ++chars;
    }
    if (i < s.size()) out += "...";
    return out + "'";
}

#endif  // COMTRADER_CORE_QUOTED_HPP
