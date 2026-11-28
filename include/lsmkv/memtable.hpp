#ifndef LSMKV_MEMTABLE_HPP
#define LSMKV_MEMTABLE_HPP

#include "lsmkv/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace lsmkv {

/**
 * In-memory sorted write buffer backed by a probabilistic Skip List.
 * Stores latest sequence-numbered entries including delete tombstones.
 */
class MemTable {
public:
    explicit MemTable(std::uint32_t seed = 0x9E3779B9U);
    ~MemTable();

    MemTable(const MemTable&) = delete;
    MemTable& operator=(const MemTable&) = delete;

    void put(std::string key, std::string value, std::uint64_t seq);
    void remove(std::string key, std::uint64_t seq);
    std::optional<InternalRecord> get(std::string_view key) const;

    std::vector<InternalRecord> snapshot_sorted() const;
    void clear();

    std::size_t entry_count() const { return entry_count_; }
    std::size_t approximate_bytes() const { return approx_bytes_; }
    bool empty() const { return entry_count_ == 0; }

private:
    static constexpr int kMaxLevel = 16;

    struct Node {
        InternalRecord record;
        std::vector<Node*> forward;

        Node(InternalRecord rec, int level)
            : record(std::move(rec)), forward(static_cast<std::size_t>(level), nullptr) {}
    };

    Node* head_ = nullptr;
    int current_level_ = 1;
    std::size_t entry_count_ = 0;
    std::size_t approx_bytes_ = 0;
    std::mt19937 rng_;

    int random_level();
    void upsert(InternalRecord record);
};

}  // namespace lsmkv

#endif  // LSMKV_MEMTABLE_HPP

