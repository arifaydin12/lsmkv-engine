#ifndef LSMKV_CRC32_HPP
#define LSMKV_CRC32_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lsmkv {

/**
 * Computes standard IEEE 802.3 CRC32 checksum over raw bytes.
 */
std::uint32_t crc32(const std::uint8_t* data, std::size_t length);

/**
 * Computes standard IEEE 802.3 CRC32 checksum over a string view.
 */
inline std::uint32_t crc32(std::string_view view) {
    return crc32(reinterpret_cast<const std::uint8_t*>(view.data()), view.size());
}

/**
 * Incrementally updates a running CRC32 value.
 */
std::uint32_t crc32_extend(std::uint32_t current_crc, const std::uint8_t* data, std::size_t length);

}  // namespace lsmkv

#endif  // LSMKV_CRC32_HPP

