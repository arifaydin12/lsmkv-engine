#include "lsmkv/crc32.hpp"

#include <array>

namespace lsmkv {

namespace {

constexpr std::uint32_t kCrc32Polynomial = 0xEDB88320U;

std::array<std::uint32_t, 256> build_crc32_table() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) {
            c = (c & 1U) ? (kCrc32Polynomial ^ (c >> 1U)) : (c >> 1U);
        }
        table[i] = c;
    }
    return table;
}

const std::array<std::uint32_t, 256>& crc_table() {
    static const std::array<std::uint32_t, 256> table = build_crc32_table();
    return table;
}

}  // namespace

std::uint32_t crc32_extend(std::uint32_t current_crc, const std::uint8_t* data, std::size_t length) {
    const auto& table = crc_table();
    std::uint32_t c = current_crc ^ 0xFFFFFFFFU;
    for (std::size_t i = 0; i < length; ++i) {
        c = table[(c ^ data[i]) & 0xFFU] ^ (c >> 8U);
    }
    return c ^ 0xFFFFFFFFU;
}

std::uint32_t crc32(const std::uint8_t* data, std::size_t length) {
    return crc32_extend(0U, data, length);
}

}  // namespace lsmkv

