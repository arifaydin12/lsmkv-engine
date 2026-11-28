#ifndef LSMKV_TYPES_HPP
#define LSMKV_TYPES_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace lsmkv {

struct EngineOptions {
    std::size_t memtable_flush_bytes = 64 * 1024;
    std::size_t sparse_index_interval = 16;
    double bloom_false_positive_rate = 0.01;
    std::size_t compaction_trigger_sstables = 4;
    bool sync_wal_on_write = false;
};

struct InternalRecord {
    std::string key;
    std::string value;
    std::uint64_t seq = 0;
    bool tombstone = false;
};

struct LookupResult {
    bool found = false;
    std::string value;
};

struct EngineStats {
    std::size_t memtable_entries = 0;
    std::size_t memtable_bytes = 0;
    std::size_t sstable_count = 0;
    std::uint64_t total_sstable_bytes = 0;
    std::uint64_t next_sequence = 1;
    std::uint64_t bloom_skips = 0;
    std::uint64_t sstable_reads = 0;
    std::uint64_t compactions = 0;
};

using KeyValue = std::pair<std::string, std::string>;

}  // namespace lsmkv

#endif  // LSMKV_TYPES_HPP

