# Turn a binary file (a .ttf font) into a C++ source defining a byte array,
# so the font travels inside the binary. This removes any dependency on system
# fonts or fontconfig at run time, which is what makes the rendered PDF
# byte-identical across operating systems.
#
# Invoked at build time: cmake -DFONT_IN=.. -DFONT_OUT=.. -DVAR=.. -P EmbedFont.cmake

file(READ "${FONT_IN}" hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," arr "${hex}")
# Break the initializer into lines so compilers don't choke on one huge line.
string(REGEX REPLACE "((0x..,){20})" "\\1\n" arr "${arr}")
file(WRITE "${FONT_OUT}"
"// Generated from ${FONT_IN} by EmbedFont.cmake -- do not edit.\n"
"#include <cstddef>\n"
"extern const unsigned char ${VAR}[] = {\n${arr}\n};\n"
"extern const size_t ${VAR}_len = sizeof(${VAR});\n")
