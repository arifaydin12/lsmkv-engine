#include "lsmkv/engine.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

std::string make_key(int i) {
    std::ostringstream oss;
    oss << "bench_key_" << std::setw(7) << std::setfill('0') << i;
    return oss.str();
}

void print_metric(const std::string& label, std::size_t ops, double elapsed_sec, const std::string& extra = "") {
    const double ops_per_sec = static_cast<double>(ops) / std::max(elapsed_sec, 1e-9);
    const double us_per_op = (elapsed_sec * 1e6) / static_cast<double>(ops);
    std::cout << std::left << std::setw(28) << label
              << std::right << std::setw(10) << ops << " ops  | "
              << std::setw(10) << std::fixed << std::setprecision(1) << ops_per_sec << " ops/s | "
              << std::setw(8) << std::setprecision(2) << us_per_op << " us/op";
    if (!extra.empty()) {
        std::cout << " | " << extra;
    }
    std::cout << '\n';
}

}  // namespace

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "lsmkv_bench_dir";
    std::filesystem::remove_all(dir);

    lsmkv::EngineOptions opts;
    opts.memtable_flush_bytes = 128 * 1024;
    opts.sparse_index_interval = 16;
    opts.bloom_false_positive_rate = 0.01;
    opts.compaction_trigger_sstables = 6;

    std::unique_ptr<lsmkv::DB> db;
    if (!lsmkv::DB::open(dir, opts, db)) {
        std::cerr << "Failed to open benchmark DB.\n";
        return 1;
    }

    constexpr int kNumKeys = 10000;
    const std::string payload(128, 'x');

    // 1. Sequential write benchmark.
    auto t0 = Clock::now();
    for (int i = 0; i < kNumKeys; ++i) {
        if (!db->put(make_key(i), payload)) {
            return 1;
        }
    }
    auto t1 = Clock::now();
    print_metric("Sequential Put", kNumKeys, std::chrono::duration<double>(t1 - t0).count());

    // 2. Random overwrite benchmark.
    std::vector<int> indices(kNumKeys);
    std::iota(indices.begin(), indices.end(), 0);
    std::mt19937 rng(42U);
    std::shuffle(indices.begin(), indices.end(), rng);

    t0 = Clock::now();
    for (int idx : indices) {
        if (!db->put(make_key(idx), payload)) {
            return 1;
        }
    }
    db->flush();
    t1 = Clock::now();
    print_metric("Random Put + Flush", kNumKeys, std::chrono::duration<double>(t1 - t0).count());

    // 3. Point lookup hits (random order).
    std::shuffle(indices.begin(), indices.end(), rng);
    std::size_t found_count = 0;
    t0 = Clock::now();
    for (int idx : indices) {
        if (db->get(make_key(idx)).found) {
            ++found_count;
        }
    }
    t1 = Clock::now();
    print_metric("Random Get (Hit)", kNumKeys, std::chrono::duration<double>(t1 - t0).count(),
                 "hits=" + std::to_string(found_count));

    // 4. Missing-key lookup (Bloom filter effectiveness).
    const auto before_stats = db->stats();
    t0 = Clock::now();
    for (int i = 0; i < kNumKeys; ++i) {
        if (db->get(make_key(kNumKeys + i)).found) {
            return 1;
        }
    }
    t1 = Clock::now();
    const auto after_stats = db->stats();
    const auto skips = after_stats.bloom_skips - before_stats.bloom_skips;
    const auto reads = after_stats.sstable_reads - before_stats.sstable_reads;
    print_metric("Random Get (Miss)", kNumKeys, std::chrono::duration<double>(t1 - t0).count(),
                 "bloom_skips=" + std::to_string(skips) + " disk_reads=" + std::to_string(reads));

    // 5. Range scans (100-key windows).
    constexpr int kScanOps = 200;
    std::size_t scanned = 0;
    t0 = Clock::now();
    for (int i = 0; i < kScanOps; ++i) {
        const int start = (i * 40) % (kNumKeys - 100);
        scanned += db->scan(make_key(start), make_key(start + 99)).size();
    }
    t1 = Clock::now();
    print_metric("Range Scan (100 keys)", kScanOps, std::chrono::duration<double>(t1 - t0).count(),
                 "rows=" + std::to_string(scanned));

    // 6. Full K-way merge compaction.
    t0 = Clock::now();
    db->compact();
    t1 = Clock::now();
    const auto final_stats = db->stats();
    print_metric("Full Compaction", 1, std::chrono::duration<double>(t1 - t0).count(),
                 "sstables=" + std::to_string(final_stats.sstable_count) +
                     " bytes=" + std::to_string(final_stats.total_sstable_bytes));

    db.reset();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return 0;
}

