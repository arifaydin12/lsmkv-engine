#include "lsmkv/memtable.hpp"

#include <array>

namespace lsmkv {

MemTable::MemTable(std::uint32_t seed) : rng_(seed) {
    head_ = new Node(InternalRecord{}, kMaxLevel);
}

MemTable::~MemTable() {
    clear();
    delete head_;
    head_ = nullptr;
}

int MemTable::random_level() {
    int level = 1;
    std::uniform_int_distribution<int> coin(0, 1);
    while (level < kMaxLevel && coin(rng_) == 1) {
        ++level;
    }
    return level;
}

void MemTable::put(std::string key, std::string value, std::uint64_t seq) {
    upsert(InternalRecord{std::move(key), std::move(value), seq, false});
}

void MemTable::remove(std::string key, std::uint64_t seq) {
    upsert(InternalRecord{std::move(key), std::string{}, seq, true});
}

void MemTable::upsert(InternalRecord record) {
    std::array<Node*, kMaxLevel> update{};
    update.fill(nullptr);

    Node* curr = head_;
    for (int lvl = current_level_ - 1; lvl >= 0; --lvl) {
        while (curr->forward[static_cast<std::size_t>(lvl)] != nullptr &&
               curr->forward[static_cast<std::size_t>(lvl)]->record.key < record.key) {
            curr = curr->forward[static_cast<std::size_t>(lvl)];
        }
        update[static_cast<std::size_t>(lvl)] = curr;
    }

    Node* candidate = curr->forward[0];
    if (candidate != nullptr && candidate->record.key == record.key) {
        if (record.seq >= candidate->record.seq) {
            const std::size_t old_bytes = candidate->record.key.size() + candidate->record.value.size() + 32U;
            const std::size_t new_bytes = record.key.size() + record.value.size() + 32U;
            approx_bytes_ = (approx_bytes_ >= old_bytes) ? (approx_bytes_ - old_bytes + new_bytes) : new_bytes;
            candidate->record = std::move(record);
        }
        return;
    }

    const int new_level = random_level();
    if (new_level > current_level_) {
        for (int lvl = current_level_; lvl < new_level; ++lvl) {
            update[static_cast<std::size_t>(lvl)] = head_;
        }
        current_level_ = new_level;
    }

    const std::size_t rec_bytes = record.key.size() + record.value.size() + 32U;
    Node* node = new Node(std::move(record), new_level);
    for (int lvl = 0; lvl < new_level; ++lvl) {
        const auto idx = static_cast<std::size_t>(lvl);
        node->forward[idx] = update[idx]->forward[idx];
        update[idx]->forward[idx] = node;
    }

    ++entry_count_;
    approx_bytes_ += rec_bytes;
}

std::optional<InternalRecord> MemTable::get(std::string_view key) const {
    const Node* curr = head_;
    for (int lvl = current_level_ - 1; lvl >= 0; --lvl) {
        while (curr->forward[static_cast<std::size_t>(lvl)] != nullptr &&
               curr->forward[static_cast<std::size_t>(lvl)]->record.key < key) {
            curr = curr->forward[static_cast<std::size_t>(lvl)];
        }
    }
    const Node* candidate = curr->forward[0];
    if (candidate != nullptr && candidate->record.key == key) {
        return candidate->record;
    }
    return std::nullopt;
}

std::vector<InternalRecord> MemTable::snapshot_sorted() const {
    std::vector<InternalRecord> result;
    result.reserve(entry_count_);
    const Node* curr = head_->forward[0];
    while (curr != nullptr) {
        result.push_back(curr->record);
        curr = curr->forward[0];
    }
    return result;
}

void MemTable::clear() {
    Node* curr = head_->forward[0];
    while (curr != nullptr) {
        Node* next = curr->forward[0];
        delete curr;
        curr = next;
    }
    for (auto& ptr : head_->forward) {
        ptr = nullptr;
    }
    current_level_ = 1;
    entry_count_ = 0;
    approx_bytes_ = 0;
}

}  // namespace lsmkv

