#include "lsmkv/bloom_filter.hpp"
#include "lsmkv/crc32.hpp"
#include "lsmkv/engine.hpp"
#include "lsmkv/memtable.hpp"
#include "lsmkv/sstable.hpp"
#include "lsmkv/wal.hpp"

#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::string& name) {
        path = std::filesystem::temp_directory_path() / ("lsmkv_test_" + name);
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

std::string pad_key(int i) {
    std::ostringstream oss;
    oss << "key_" << std::setw(6) << std::setfill('0') << i;
    return oss.str();
}

void test_crc32_known_vector() {
    const std::uint32_t v = lsmkv::crc32("123456789");
    assert(v == 0xCBF43926U);
    assert(lsmkv::crc32("") == 0x00000000U);
}

void test_bloom_filter_accuracy_and_roundtrip() {
    constexpr std::size_t kCount = 5000;
    lsmkv::BloomFilter bf(kCount, 0.01);
    for (std::size_t i = 0; i < kCount; ++i) {
        bf.add("present_" + std::to_string(i));
    }
    for (std::size_t i = 0; i < kCount; ++i) {
        assert(bf.may_contain("present_" + std::to_string(i)));
    }

    std::size_t false_positives = 0;
    for (std::size_t i = 0; i < kCount; ++i) {
        if (bf.may_contain("absent_" + std::to_string(i))) {
            ++false_positives;
        }
    }
    const double fp_rate = static_cast<double>(false_positives) / static_cast<double>(kCount);
    assert(fp_rate < 0.03);

    const auto bytes = bf.serialize();
    lsmkv::BloomFilter restored;
    assert(lsmkv::BloomFilter::deserialize(bytes.data(), bytes.size(), restored));
    assert(restored.bit_count() == bf.bit_count());
    assert(restored.hash_count() == bf.hash_count());
    for (std::size_t i = 0; i < 200; ++i) {
        assert(restored.may_contain("present_" + std::to_string(i)));
    }
}

void test_memtable_skiplist_and_tombstones() {
    lsmkv::MemTable mt;
    mt.put("charlie", "3", 1);
    mt.put("alpha", "1", 2);
    mt.put("bravo", "2", 3);
    mt.put("bravo", "2_updated", 4);
    mt.remove("charlie", 5);

    auto a = mt.get("alpha");
    assert(a.has_value() && !a->tombstone && a->value == "1");
    auto b = mt.get("bravo");
    assert(b.has_value() && !b->tombstone && b->value == "2_updated");
    auto c = mt.get("charlie");
    assert(c.has_value() && c->tombstone && c->seq == 5);
    assert(!mt.get("delta").has_value());

    const auto sorted = mt.snapshot_sorted();
    assert(sorted.size() == 3);
    assert(sorted[0].key == "alpha");
    assert(sorted[1].key == "bravo");
    assert(sorted[2].key == "charlie");
}

void test_wal_crash_tail_recovery() {
    TempDir tmp("wal");
    const auto wal_path = tmp.path / "wal.log";

    {
        lsmkv::WriteAheadLog wal(wal_path);
        assert(wal.open_append());
        assert(wal.append(lsmkv::InternalRecord{"k1", "v1", 1, false}));
        assert(wal.append(lsmkv::InternalRecord{"k2", "v2", 2, false}));
        assert(wal.append(lsmkv::InternalRecord{"k1", "", 3, true}));
        wal.close();
    }

    // Simulate a torn/corrupted write appended at the tail of the WAL.
    {
        std::ofstream corrupt(wal_path, std::ios::binary | std::ios::app);
        const char garbage[] = "\xDE\xAD\xBE\xEF\x01\x02\x03";
        corrupt.write(garbage, sizeof(garbage) - 1);
    }

    std::vector<lsmkv::InternalRecord> recovered;
    assert(lsmkv::WriteAheadLog::replay(wal_path, recovered));
    assert(recovered.size() == 3);
    assert(recovered[0].key == "k1" && recovered[0].value == "v1" && !recovered[0].tombstone);
    assert(recovered[1].key == "k2" && recovered[1].value == "v2" && !recovered[1].tombstone);
    assert(recovered[2].key == "k1" && recovered[2].tombstone && recovered[2].seq == 3);
}

void test_sstable_lookup_bloom_and_corruption_detection() {
    TempDir tmp("sstable");
    const auto sst_path = tmp.path / "sst_000001.sst";

    std::vector<lsmkv::InternalRecord> records;
    for (int i = 0; i < 120; ++i) {
        records.push_back(lsmkv::InternalRecord{pad_key(i * 2), "val_" + std::to_string(i * 2), static_cast<std::uint64_t>(i + 1), false});
    }

    std::optional<lsmkv::SSTable> created;
    assert(lsmkv::SSTable::write_from_sorted(sst_path, records, 8, 0.01, 1, created));
    assert(created.has_value());
    assert(created->entry_count() == 120);

    std::optional<lsmkv::SSTable> reopened;
    assert(lsmkv::SSTable::open(sst_path, 1, reopened));
    assert(reopened.has_value());

    lsmkv::InternalRecord rec;
    assert(reopened->get(pad_key(42), rec) == lsmkv::SSTable::LookupStatus::kFound);
    assert(rec.value == "val_42");
    assert(reopened->get(pad_key(43), rec) != lsmkv::SSTable::LookupStatus::kFound);

    // Flip a byte inside the first data record and verify CRC catches corruption.
    {
        std::fstream mut(sst_path, std::ios::binary | std::ios::in | std::ios::out);
        mut.seekg(20, std::ios::beg);
        char b = 0;
        mut.read(&b, 1);
        b ^= 0x55;
        mut.seekp(20, std::ios::beg);
        mut.write(&b, 1);
    }
    assert(reopened->get(pad_key(0), rec) == lsmkv::SSTable::LookupStatus::kIoOrCorruptError);
}

void test_engine_persistence_scan_and_compaction() {
    TempDir tmp("engine");
    lsmkv::EngineOptions opts;
    opts.memtable_flush_bytes = 256;
    opts.sparse_index_interval = 4;
    opts.compaction_trigger_sstables = 10;

    {
        std::unique_ptr<lsmkv::DB> db;
        assert(lsmkv::DB::open(tmp.path, opts, db));

        for (int i = 0; i < 60; ++i) {
            assert(db->put(pad_key(i), "initial_" + std::to_string(i)));
        }
        for (int i = 10; i < 20; ++i) {
            assert(db->put(pad_key(i), "updated_" + std::to_string(i)));
        }
        for (int i = 15; i < 25; ++i) {
            assert(db->remove(pad_key(i)));
        }
        assert(db->flush());
        assert(db->stats().sstable_count > 1);
        assert(db->compact());
        assert(db->stats().sstable_count == 1);
    }

    // Reopen and validate durability + sequence preservation across restarts.
    {
        std::unique_ptr<lsmkv::DB> db;
        assert(lsmkv::DB::open(tmp.path, opts, db));
        const auto st = db->stats();
        assert(st.sstable_count == 1);
        assert(st.next_sequence > 65);

        // Overwrite an updated key after compaction + reopen to verify sequence monotonicity.
        assert(db->put(pad_key(14), "post_reopen_14"));
        assert(db->get(pad_key(14)).value == "post_reopen_14");
        assert(db->put(pad_key(14), "updated_14"));

        for (int i = 0; i < 60; ++i) {
            const auto res = db->get(pad_key(i));
            if (i >= 15 && i < 25) {
                assert(!res.found);
            } else if (i >= 10 && i < 15) {
                assert(res.found && res.value == "updated_" + std::to_string(i));
            } else {
                assert(res.found && res.value == "initial_" + std::to_string(i));
            }
        }

        const auto range = db->scan(pad_key(12), pad_key(27));
        // Keys 12,13,14 (updated), 15..24 deleted, 25,26,27 (initial) => 6 entries.
        assert(range.size() == 6);
        assert(range[0].first == pad_key(12) && range[0].second == "updated_12");
        assert(range[3].first == pad_key(25) && range[3].second == "initial_25");
        assert(range[5].first == pad_key(27) && range[5].second == "initial_27");

        // Trigger missing-key lookups to verify Bloom filter skips increment.
        for (int i = 1000; i < 1050; ++i) {
            assert(!db->get(pad_key(i)).found);
        }
        assert(db->stats().bloom_skips > 0);
    }
}

void test_differential_fuzz_against_std_map() {
    TempDir tmp("fuzz");
    lsmkv::EngineOptions opts;
    opts.memtable_flush_bytes = 512;
    opts.sparse_index_interval = 4;
    opts.compaction_trigger_sstables = 4;

    std::unique_ptr<lsmkv::DB> db;
    assert(lsmkv::DB::open(tmp.path, opts, db));

    std::map<std::string, std::string> oracle;
    std::mt19937 rng(20261128U);
    std::uniform_int_distribution<int> key_dist(0, 149);
    std::uniform_int_distribution<int> op_dist(0, 99);

    for (int step = 0; step < 2000; ++step) {
        const int op = op_dist(rng);
        const std::string k = pad_key(key_dist(rng));

        if (op < 50) {
            const std::string v = "v_" + std::to_string(step);
            assert(db->put(k, v));
            oracle[k] = v;
        } else if (op < 72) {
            assert(db->remove(k));
            oracle.erase(k);
        } else if (op < 88) {
            const auto res = db->get(k);
            auto it = oracle.find(k);
            if (it == oracle.end()) {
                assert(!res.found);
            } else {
                assert(res.found && res.value == it->second);
            }
        } else if (op < 95) {
            const int a = key_dist(rng);
            const int b = key_dist(rng);
            const std::string sk = pad_key(std::min(a, b));
            const std::string ek = pad_key(std::max(a, b));
            const auto actual = db->scan(sk, ek);
            std::vector<lsmkv::KeyValue> expected;
            for (auto it = oracle.lower_bound(sk); it != oracle.end() && it->first <= ek; ++it) {
                expected.emplace_back(it->first, it->second);
            }
            assert(actual == expected);
        } else if (op < 98) {
            assert(db->flush());
        } else {
            db.reset();
            assert(lsmkv::DB::open(tmp.path, opts, db));
        }
    }

    assert(db->compact());
    for (int i = 0; i < 150; ++i) {
        const std::string k = pad_key(i);
        const auto res = db->get(k);
        auto it = oracle.find(k);
        if (it == oracle.end()) {
            assert(!res.found);
        } else {
            assert(res.found && res.value == it->second);
        }
    }
}

}  // namespace

int main() {
    test_crc32_known_vector();
    test_bloom_filter_accuracy_and_roundtrip();
    test_memtable_skiplist_and_tombstones();
    test_wal_crash_tail_recovery();
    test_sstable_lookup_bloom_and_corruption_detection();
    test_engine_persistence_scan_and_compaction();
    test_differential_fuzz_against_std_map();
    std::cout << "All 7 lsmkv test suites passed.\n";
    return 0;
}
