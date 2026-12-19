// Compression and the PNG file, written here: deflate (LZ77 and Huffman
// codes made for each block, RFC 1951) in a zlib stream (RFC 1950), for PDF streams
// and PNG; a PNG of 8-bit RGB rows. Nothing to install.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace draw {

std::string zlibCompress(const std::string& data);
std::uint32_t crc32(const unsigned char* p, std::size_t n, std::uint32_t crc = 0);
// rgb: w * h * 3 bytes, rows top to bottom
std::string pngEncode(int w, int h, const std::vector<unsigned char>& rgb);

}  // namespace draw
