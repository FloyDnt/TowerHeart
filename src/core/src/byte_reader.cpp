#include <th/core/byte_reader.hpp>
#include <th/core/strings.hpp>

#include <string_view>

namespace th {

std::string ByteReader::fixedString(u64 length)
{
    ByteSpan raw = bytes(length);
    size_t n = 0;
    while (n < raw.size() && raw[n] != 0) {
        ++n;
    }
    return str::utf8FromFileBytes(std::string_view(reinterpret_cast<const char*>(raw.data()), n));
}

std::string ByteReader::lengthString()
{
    const i32 length = i32v();
    if (length < 0) {
        throw ReadError("negative string length");
    }
    ByteSpan raw = bytes(static_cast<u64>(length));
    size_t n = raw.size();
    while (n > 0 && raw[n - 1] == 0) {
        --n;
    }
    return str::utf8FromFileBytes(std::string_view(reinterpret_cast<const char*>(raw.data()), n));
}

} // namespace th
