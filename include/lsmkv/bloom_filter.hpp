#ifndef LSMKV_BLOOM_FILTER_HPP
#define LSMKV_BLOOM_FILTER_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace lsmkv {

/**
 * Space-efficient probabilistic membership filter using Kirsch-Mitzenmacher
 * double hashing over two independent 64-bit FNV-1a/SplitMix hashes.
 */
class BloomFilter {
public:
    BloomFilter() = default;
    BloomFilter(std::size_t expected_keys, double false_positive_rate);

    void add(std::string_view key);
    bool may_contain(std::string_view key) const;

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(const std::uint8_t* data, std::size_t size, BloomFilter& out);

    std::size_t bit_count() const { return num_bits_; }
    std::size_t hash_count() const { return num_hashes_; }

private:
    std::uint32_t num_bits_ = 0;
    std::uint32_t num_hashes_ = 0;
    std::vector<std::uint8_t> bits_;

    static void compute_hashes(std::string_view key, std::uint64_t& h1, std::uint64_t& h2);
};

}  // namespace lsmkv

#endif  // LSMKV_BLOOM_FILTER_HPP

