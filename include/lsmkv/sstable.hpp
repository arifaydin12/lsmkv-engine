#ifndef LSMKV_SSTABLE_HPP
#define LSMKV_SSTABLE_HPP

#include "lsmkv/bloom_filter.hpp"
#include "lsmkv/types.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lsmkv {

/**
 * Immutable Sorted String Table (SSTable) persisted on disk.
 *
 * File layout:
 *   [Data Records...]
 *   [Sparse Index Entries...]
 *   [Serialized Bloom Filter]
 *   [40-byte Fixed Footer with Magic "LSM1"]
 */
class SSTable {
public:
    struct IndexEntry {
        std::string key;
        std::uint64_t offset = 0;
    };

    static bool write_from_sorted(
        const std::filesystem::path& target_path,
        const std::vector<InternalRecord>& records,
        std::size_t sparse_index_interval,
        double bloom_false_positive_rate,
        std::uint64_t id,
        std::optional<SSTable>& out_table);

    static bool open(const std::filesystem::path& path, std::uint64_t id, std::optional<SSTable>& out_table);

    enum class LookupStatus {
        kBloomMiss,
        kIndexMiss,
        kFound,
        kIoOrCorruptError
    };

    LookupStatus get(std::string_view key, InternalRecord& out_record) const;
    bool read_all(std::vector<InternalRecord>& out_records) const;

    std::uint64_t id() const { return id_; }
    const std::filesystem::path& path() const { return path_; }
    std::uint32_t entry_count() const { return entry_count_; }
    std::uint64_t file_size() const { return file_size_; }

private:
    std::uint64_t id_ = 0;
    std::filesystem::path path_;
    std::uint64_t data_end_offset_ = 0;
    std::uint64_t file_size_ = 0;
    std::uint32_t entry_count_ = 0;
    std::vector<IndexEntry> sparse_index_;
    BloomFilter bloom_;
};

}  // namespace lsmkv

#endif  // LSMKV_SSTABLE_HPP

