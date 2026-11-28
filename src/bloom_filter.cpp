#include "lsmkv/bloom_filter.hpp"
#include "lsmkv/codec.hpp"

#include <algorithm>
#include <cmath>

namespace lsmkv {

namespace {

std::uint64_t fnv1a_64(std::string_view key, std::uint64_t seed) {
    std::uint64_t h = 14695981039346656037ULL ^ seed;
    for (unsigned char ch : key) {
        h ^= static_cast<std::uint64_t>(ch);
        h *= 1099511628211ULL;
    }
    return h;
}

std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

}  // namespace

BloomFilter::BloomFilter(std::size_t expected_keys, double false_positive_rate) {
    const std::size_t n = std::max<std::size_t>(expected_keys, 1);
    const double p = std::clamp(false_positive_rate, 1e-6, 0.5);

    const double ln2 = std::log(2.0);
    const double optimal_bits = -static_cast<double>(n) * std::log(p) / (ln2 * ln2);
    const std::size_t bits = std::max<std::size_t>(64, static_cast<std::size_t>(std::ceil(optimal_bits)));
    const double optimal_hashes = (static_cast<double>(bits) / static_cast<double>(n)) * ln2;

    num_bits_ = static_cast<std::uint32_t>(bits);
    num_hashes_ = static_cast<std::uint32_t>(std::clamp(std::lround(optimal_hashes), 1L, 16L));
    bits_.assign((bits + 7U) / 8U, 0U);
}

void BloomFilter::compute_hashes(std::string_view key, std::uint64_t& h1, std::uint64_t& h2) {
    h1 = splitmix64(fnv1a_64(key, 0x243F6A8885A308D3ULL));
    h2 = splitmix64(fnv1a_64(key, 0x13198A2E03707344ULL));
    if (h2 == 0) {
        h2 = 0x9E3779B97F4A7C15ULL;
    }
}

void BloomFilter::add(std::string_view key) {
    if (num_bits_ == 0 || bits_.empty()) {
        return;
    }
    std::uint64_t h1 = 0;
    std::uint64_t h2 = 0;
    compute_hashes(key, h1, h2);
    for (std::uint32_t i = 0; i < num_hashes_; ++i) {
        const std::uint64_t combined = h1 + static_cast<std::uint64_t>(i) * h2;
        const std::size_t bit_idx = static_cast<std::size_t>(combined % num_bits_);
        bits_[bit_idx / 8U] |= static_cast<std::uint8_t>(1U << (bit_idx % 8U));
    }
}

bool BloomFilter::may_contain(std::string_view key) const {
    if (num_bits_ == 0 || bits_.empty()) {
        return true;
    }
    std::uint64_t h1 = 0;
    std::uint64_t h2 = 0;
    compute_hashes(key, h1, h2);
    for (std::uint32_t i = 0; i < num_hashes_; ++i) {
        const std::uint64_t combined = h1 + static_cast<std::uint64_t>(i) * h2;
        const std::size_t bit_idx = static_cast<std::size_t>(combined % num_bits_);
        if ((bits_[bit_idx / 8U] & static_cast<std::uint8_t>(1U << (bit_idx % 8U))) == 0U) {
            return false;
        }
    }
    return true;
}

std::vector<std::uint8_t> BloomFilter::serialize() const {
    std::vector<std::uint8_t> out;
    out.reserve(12 + bits_.size());
    codec::append_u32(out, num_bits_);
    codec::append_u32(out, num_hashes_);
    codec::append_u32(out, static_cast<std::uint32_t>(bits_.size()));
    out.insert(out.end(), bits_.begin(), bits_.end());
    return out;
}

bool BloomFilter::deserialize(const std::uint8_t* data, std::size_t size, BloomFilter& out) {
    if (size < 12) {
        return false;
    }
    const std::uint32_t n_bits = codec::read_u32(data);
    const std::uint32_t n_hashes = codec::read_u32(data + 4);
    const std::uint32_t bitset_len = codec::read_u32(data + 8);
    if (size != 12 + static_cast<std::size_t>(bitset_len)) {
        return false;
    }
    if (n_bits == 0 && bitset_len != 0) {
        return false;
    }
    if (n_bits > 0 && static_cast<std::size_t>(bitset_len) != (static_cast<std::size_t>(n_bits) + 7U) / 8U) {
        return false;
    }

    out.num_bits_ = n_bits;
    out.num_hashes_ = n_hashes;
    out.bits_.assign(data + 12, data + 12 + bitset_len);
    return true;
}

}  // namespace lsmkv

