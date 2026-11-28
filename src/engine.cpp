#include "lsmkv/engine.hpp"
#include "lsmkv/codec.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <queue>
#include <sstream>

namespace lsmkv {

namespace {

std::filesystem::path sstable_filename(const std::filesystem::path& dir, std::uint64_t id) {
    std::ostringstream oss;
    oss << "sst_" << std::setw(6) << std::setfill('0') << id << ".sst";
    return dir / oss.str();
}

bool read_sstable_max_seq(const std::filesystem::path& path, std::uint64_t& out_max_seq) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return false;
    }
    const std::streamoff size = in.tellg();
    if (size < 48) {
        return false;
    }
    in.seekg(size - 48 + 32, std::ios::beg);
    std::array<std::uint8_t, 8> buf{};
    in.read(reinterpret_cast<char*>(buf.data()), 8);
    if (!in.good()) {
        return false;
    }
    out_max_seq = codec::read_u64(buf.data());
    return true;
}

struct HeapItem {
    std::string key;
    std::uint64_t seq = 0;
    std::size_t run_idx = 0;
    std::size_t elem_idx = 0;

    // Min-heap by key ASC, then max-heap by seq DESC so newest version wins.
    bool operator>(const HeapItem& other) const {
        if (key != other.key) {
            return key > other.key;
        }
        return seq < other.seq;
    }
};

}  // namespace

DB::DB(std::filesystem::path dir, EngineOptions options)
    : dir_(std::move(dir)), options_(options) {}

DB::~DB() {
    if (wal_) {
        wal_->close();
    }
}

bool DB::open(
    const std::filesystem::path& directory,
    const EngineOptions& options,
    std::unique_ptr<DB>& out_db) {

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        return false;
    }

    auto db = std::unique_ptr<DB>(new DB(directory, options));
    if (!db->load_existing_state()) {
        return false;
    }
    out_db = std::move(db);
    return true;
}

bool DB::parse_sstable_id(const std::filesystem::path& path, std::uint64_t& out_id) const {
    if (path.extension() != ".sst") {
        return false;
    }
    const std::string stem = path.stem().string();
    if (stem.rfind("sst_", 0) != 0 || stem.size() <= 4) {
        return false;
    }
    try {
        std::size_t consumed = 0;
        const std::uint64_t id = std::stoull(stem.substr(4), &consumed);
        if (consumed != stem.size() - 4) {
            return false;
        }
        out_id = id;
        return true;
    } catch (...) {
        return false;
    }
}

bool DB::load_existing_state() {
    struct FoundTable {
        std::uint64_t id;
        std::filesystem::path path;
    };

    std::vector<FoundTable> found;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir_, ec)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        if (entry.path().extension() == ".tmp") {
            std::filesystem::remove(entry.path(), ec);
            continue;
        }
        std::uint64_t id = 0;
        if (parse_sstable_id(entry.path(), id)) {
            found.push_back(FoundTable{id, entry.path()});
        }
    }
    if (ec) {
        return false;
    }

    std::sort(found.begin(), found.end(), [](const FoundTable& a, const FoundTable& b) {
        return a.id < b.id;
    });

    std::uint64_t max_seq = 0;
    for (const auto& item : found) {
        std::optional<SSTable> table;
        if (!SSTable::open(item.path, item.id, table)) {
            return false;
        }
        std::uint64_t sst_max_seq = 0;
        if (read_sstable_max_seq(item.path, sst_max_seq)) {
            max_seq = std::max(max_seq, sst_max_seq);
        }
        sstables_.push_back(std::move(*table));
        next_sst_id_ = std::max(next_sst_id_, item.id + 1U);
    }

    const std::filesystem::path wal_path = dir_ / "wal.log";
    std::vector<InternalRecord> wal_records;
    if (!WriteAheadLog::replay(wal_path, wal_records)) {
        return false;
    }
    for (auto& rec : wal_records) {
        max_seq = std::max(max_seq, rec.seq);
        if (rec.tombstone) {
            memtable_.remove(std::move(rec.key), rec.seq);
        } else {
            memtable_.put(std::move(rec.key), std::move(rec.value), rec.seq);
        }
    }

    next_seq_ = max_seq + 1U;
    wal_ = std::make_unique<WriteAheadLog>(wal_path, options_.sync_wal_on_write);
    return wal_->open_append();
}

bool DB::put(std::string key, std::string value) {
    const std::uint64_t seq = next_seq_++;
    InternalRecord rec{key, value, seq, false};
    if (!wal_->append(rec)) {
        return false;
    }
    memtable_.put(std::move(key), std::move(value), seq);

    if (memtable_.approximate_bytes() >= options_.memtable_flush_bytes) {
        return flush();
    }
    return true;
}

bool DB::remove(std::string key) {
    const std::uint64_t seq = next_seq_++;
    InternalRecord rec{key, std::string{}, seq, true};
    if (!wal_->append(rec)) {
        return false;
    }
    memtable_.remove(std::move(key), seq);

    if (memtable_.approximate_bytes() >= options_.memtable_flush_bytes) {
        return flush();
    }
    return true;
}

LookupResult DB::get(std::string_view key) {
    if (auto mem_hit = memtable_.get(key); mem_hit.has_value()) {
        if (mem_hit->tombstone) {
            return LookupResult{false, {}};
        }
        return LookupResult{true, std::move(mem_hit->value)};
    }

    for (auto it = sstables_.rbegin(); it != sstables_.rend(); ++it) {
        InternalRecord rec;
        const auto status = it->get(key, rec);
        if (status == SSTable::LookupStatus::kBloomMiss) {
            ++bloom_skips_;
            continue;
        }
        ++sstable_reads_;
        if (status == SSTable::LookupStatus::kFound) {
            if (rec.tombstone) {
                return LookupResult{false, {}};
            }
            return LookupResult{true, std::move(rec.value)};
        }
    }

    return LookupResult{false, {}};
}

std::vector<KeyValue> DB::scan(std::string_view start_key, std::string_view end_key) {
    if (start_key > end_key) {
        return {};
    }

    std::vector<std::vector<InternalRecord>> runs;
    runs.reserve(1 + sstables_.size());

    if (!memtable_.empty()) {
        runs.push_back(memtable_.snapshot_sorted());
    }
    for (const auto& table : sstables_) {
        std::vector<InternalRecord> recs;
        if (table.read_all(recs) && !recs.empty()) {
            runs.push_back(std::move(recs));
        }
    }

    std::priority_queue<HeapItem, std::vector<HeapItem>, std::greater<HeapItem>> min_heap;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        auto it = std::lower_bound(
            runs[r].begin(),
            runs[r].end(),
            start_key,
            [](const InternalRecord& rec, std::string_view target) { return rec.key < target; });
        if (it != runs[r].end() && it->key <= end_key) {
            const std::size_t idx = static_cast<std::size_t>(std::distance(runs[r].begin(), it));
            min_heap.push(HeapItem{it->key, it->seq, r, idx});
        }
    }

    std::vector<KeyValue> result;
    std::string last_key;
    bool has_last_key = false;

    while (!min_heap.empty()) {
        const HeapItem top = min_heap.top();
        min_heap.pop();

        const auto& rec = runs[top.run_idx][top.elem_idx];
        if (!has_last_key || rec.key != last_key) {
            last_key = rec.key;
            has_last_key = true;
            if (!rec.tombstone) {
                result.emplace_back(rec.key, rec.value);
            }
        }

        const std::size_t next_idx = top.elem_idx + 1U;
        if (next_idx < runs[top.run_idx].size() && runs[top.run_idx][next_idx].key <= end_key) {
            const auto& next_rec = runs[top.run_idx][next_idx];
            min_heap.push(HeapItem{next_rec.key, next_rec.seq, top.run_idx, next_idx});
        }
    }

    return result;
}

bool DB::flush() {
    if (memtable_.empty()) {
        return true;
    }

    const std::vector<InternalRecord> records = memtable_.snapshot_sorted();
    const std::uint64_t new_id = next_sst_id_++;
    const std::filesystem::path sst_path = sstable_filename(dir_, new_id);

    std::optional<SSTable> table;
    if (!SSTable::write_from_sorted(
            sst_path,
            records,
            options_.sparse_index_interval,
            options_.bloom_false_positive_rate,
            new_id,
            table)) {
        return false;
    }

    sstables_.push_back(std::move(*table));
    memtable_.clear();
    if (!wal_->reset()) {
        return false;
    }

    if (sstables_.size() >= options_.compaction_trigger_sstables) {
        return compact();
    }
    return true;
}

bool DB::compact() {
    if (sstables_.empty()) {
        return true;
    }

    std::vector<std::vector<InternalRecord>> runs;
    runs.reserve(sstables_.size());
    for (const auto& table : sstables_) {
        std::vector<InternalRecord> recs;
        if (!table.read_all(recs)) {
            return false;
        }
        if (!recs.empty()) {
            runs.push_back(std::move(recs));
        }
    }

    std::priority_queue<HeapItem, std::vector<HeapItem>, std::greater<HeapItem>> min_heap;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        min_heap.push(HeapItem{runs[r][0].key, runs[r][0].seq, r, 0});
    }

    std::vector<InternalRecord> merged;
    std::string last_key;
    bool has_last_key = false;

    while (!min_heap.empty()) {
        const HeapItem top = min_heap.top();
        min_heap.pop();

        const auto& rec = runs[top.run_idx][top.elem_idx];
        if (!has_last_key || rec.key != last_key) {
            last_key = rec.key;
            has_last_key = true;
            // Full compaction across all SSTables safely drops tombstones,
            // unless MemTable is non-empty (actually MemTable always has higher seq than SSTables,
            // so dropping SSTable tombstones cannot resurrect older SSTable versions).
            if (!rec.tombstone) {
                merged.push_back(rec);
            }
        }

        const std::size_t next_idx = top.elem_idx + 1U;
        if (next_idx < runs[top.run_idx].size()) {
            const auto& next_rec = runs[top.run_idx][next_idx];
            min_heap.push(HeapItem{next_rec.key, next_rec.seq, top.run_idx, next_idx});
        }
    }

    std::vector<std::filesystem::path> old_paths;
    old_paths.reserve(sstables_.size());
    for (const auto& table : sstables_) {
        old_paths.push_back(table.path());
    }

    std::vector<SSTable> next_tables;
    if (!merged.empty()) {
        const std::uint64_t new_id = next_sst_id_++;
        const std::filesystem::path new_path = sstable_filename(dir_, new_id);
        std::optional<SSTable> compacted_table;
        if (!SSTable::write_from_sorted(
                new_path,
                merged,
                options_.sparse_index_interval,
                options_.bloom_false_positive_rate,
                new_id,
                compacted_table)) {
            return false;
        }
        next_tables.push_back(std::move(*compacted_table));
    }

    sstables_ = std::move(next_tables);
    ++compactions_;

    std::error_code ec;
    for (const auto& old_path : old_paths) {
        std::filesystem::remove(old_path, ec);
    }
    return true;
}

EngineStats DB::stats() const {
    EngineStats s;
    s.memtable_entries = memtable_.entry_count();
    s.memtable_bytes = memtable_.approximate_bytes();
    s.sstable_count = sstables_.size();
    for (const auto& t : sstables_) {
        s.total_sstable_bytes += t.file_size();
    }
    s.next_sequence = next_seq_;
    s.bloom_skips = bloom_skips_;
    s.sstable_reads = sstable_reads_;
    s.compactions = compactions_;
    return s;
}

}  // namespace lsmkv

