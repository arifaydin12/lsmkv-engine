#ifndef LSMKV_ENGINE_HPP
#define LSMKV_ENGINE_HPP

#include "lsmkv/memtable.hpp"
#include "lsmkv/sstable.hpp"
#include "lsmkv/types.hpp"
#include "lsmkv/wal.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lsmkv {

/**
 * Log-Structured Merge-Tree (LSM-Tree) Key-Value Storage Engine.
 *
 * Coordinates WAL durability, in-memory SkipList writes, immutable SSTable
 * flushes, Bloom-accelerated point lookups, range scans, and K-way merge compaction.
 */
class DB {
public:
    ~DB();

    DB(const DB&) = delete;
    DB& operator=(const DB&) = delete;

    static bool open(
        const std::filesystem::path& directory,
        const EngineOptions& options,
        std::unique_ptr<DB>& out_db);

    bool put(std::string key, std::string value);
    bool remove(std::string key);
    LookupResult get(std::string_view key);
    std::vector<KeyValue> scan(std::string_view start_key, std::string_view end_key);

    bool flush();
    bool compact();

    EngineStats stats() const;

private:
    DB(std::filesystem::path dir, EngineOptions options);

    bool load_existing_state();
    bool parse_sstable_id(const std::filesystem::path& path, std::uint64_t& out_id) const;

    std::filesystem::path dir_;
    EngineOptions options_;
    MemTable memtable_;
    std::unique_ptr<WriteAheadLog> wal_;
    std::vector<SSTable> sstables_;  // Ordered oldest -> newest by SSTable id.
    std::uint64_t next_seq_ = 1;
    std::uint64_t next_sst_id_ = 1;
    std::uint64_t bloom_skips_ = 0;
    std::uint64_t sstable_reads_ = 0;
    std::uint64_t compactions_ = 0;
};

}  // namespace lsmkv

#endif  // LSMKV_ENGINE_HPP

