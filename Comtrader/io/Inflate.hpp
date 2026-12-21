#ifndef COMTRADER_IO_INFLATE_HPP
#define COMTRADER_IO_INFLATE_HPP

#include <cstddef>
#include <string>

namespace io {

// A zlib stream (RFC 1950: two bytes of header, the deflate data of RFC
// 1951, the Adler-32 of what it holds) decompressed: what a MATLAB v7 file
// keeps each variable in. Throws std::runtime_error on a stream that is
// damaged or cut short, or would grow past `limit` bytes.
std::string inflateZlib(const unsigned char* data, std::size_t size, std::size_t limit = static_cast<std::size_t>(-1));

}  // namespace io

#endif  // COMTRADER_IO_INFLATE_HPP
