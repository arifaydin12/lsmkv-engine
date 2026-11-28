#ifndef LSMKV_CODEC_HPP
#define LSMKV_CODEC_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace lsmkv::codec {

inline void append_u8(std::vector<std::uint8_t>& buf, std::uint8_t v) {
    buf.push_back(v);
}

inline void append_u32(std::vector<std::uint8_t>& buf, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        buf.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFU));
    }
}

inline void append_u64(std::vector<std::uint8_t>& buf, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        buf.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFULL));
    }
}

inline void append_bytes(std::vector<std::uint8_t>& buf, std::string_view sv) {
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(sv.data());
    buf.insert(buf.end(), ptr, ptr + sv.size());
}

inline std::uint32_t read_u32(const std::uint8_t* p) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<std::uint32_t>(p[i]) << (i * 8);
    }
    return v;
}

inline std::uint64_t read_u64(const std::uint8_t* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<std::uint64_t>(p[i]) << (i * 8);
    }
    return v;
}

inline std::string read_string(const std::uint8_t* p, std::size_t len) {
    return std::string(reinterpret_cast<const char*>(p), len);
}

}  // namespace lsmkv::codec

#endif  // LSMKV_CODEC_HPP

