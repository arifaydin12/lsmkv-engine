# lsmkv-engine

[![CI](https://github.com/arifaydin12/lsmkv-engine/actions/workflows/ci.yml/badge.svg)](https://github.com/arifaydin12/lsmkv-engine/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)
![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)

A zero-dependency **Log-Structured Merge-Tree (LSM-Tree)** key-value storage engine implemented from scratch in **C++20**.

`lsmkv-engine` is engineered for write-heavy workloads, deterministic crash recovery, and space-efficient point/range queries. Every persistent record is checksummed with IEEE 802.3 CRC32, immutable SSTables use Bloom filters and sparse indexes to minimize disk I/O, and K-way min-heap compaction reclaims overwritten values and delete tombstones.

---

## Architecture Overview

```text
  put / remove
       │
       ├──▶ Write-Ahead Log (wal.log, CRC32-framed append-only)
       │
       └──▶ MemTable (Probabilistic Skip List, O(log N))
                 │
                 │ flush when size >= memtable_flush_bytes
                 ▼
       Immutable SSTables (sst_000001.sst, sst_000002.sst, ...)
         ├── Sorted Data Records (CRC32 verified)
         ├── Sparse Key Index (binary-searched in memory)
         ├── Double-Hashed Bloom Filter (FNV-1a + SplitMix64)
         └── 48-byte Fixed Footer (magic "LSM1" + max_seq)
                 │
                 │ K-way min-heap merge (key ASC, seq DESC)
                 ▼
       Compacted SSTable (deduplicated latest versions, tombstones pruned)
```

### Core Components

| Component | File(s) | Responsibility |
| :--- | :--- | :--- |
| **SkipList MemTable** | [`memtable.hpp`](include/lsmkv/memtable.hpp), [`memtable.cpp`](src/memtable.cpp) | In-memory sorted buffer supporting $O(\log N)$ inserts, overwrites, and delete tombstones. |
| **Write-Ahead Log (WAL)** | [`wal.hpp`](include/lsmkv/wal.hpp), [`wal.cpp`](src/wal.cpp) | Append-only binary log with per-record CRC32 framing; ignores torn/corrupted tail writes on crash replay. |
| **SSTable** | [`sstable.hpp`](include/lsmkv/sstable.hpp), [`sstable.cpp`](src/sstable.cpp) | Atomic `.tmp` -> `.sst` write, sparse index block binary search, Bloom filter pre-check, and 48-byte footer. |
| **Bloom Filter** | [`bloom_filter.hpp`](include/lsmkv/bloom_filter.hpp), [`bloom_filter.cpp`](src/bloom_filter.cpp) | Kirsch-Mitzenmacher double hashing over FNV-1a + SplitMix64 with optimal $(m, k)$ sizing and binary serialization. |
| **CRC32 Checksum** | [`crc32.hpp`](include/lsmkv/crc32.hpp), [`crc32.cpp`](src/crc32.cpp) | Lookup-table IEEE 802.3 CRC32 (`0xEDB88320`) verified against the standard `"123456789"` vector (`0xCBF43926`). |
| **Storage Engine (`DB`)** | [`engine.hpp`](include/lsmkv/engine.hpp), [`engine.cpp`](src/engine.cpp) | Coordinates monotonic sequence numbers across restarts, WAL replay, flushes, range scans, and K-way compaction. |

---

## On-Disk Binary Formats

All multi-byte integers are serialized explicitly in **little-endian** byte order without compiler-dependent struct packing.

### WAL Record Frame
```text
+------------+----------+---------------+-------------+-------------+-----------+-------------+
| crc32 (4B) | seq (8B) | tombstone(1B) | key_len(4B) | val_len(4B) | key bytes | value bytes |
+------------+----------+---------------+-------------+-------------+-----------+-------------+
  └── checksum covers [seq .. value bytes]
```

### SSTable File Layout
```text
[ Data Records: (key_len:4B | val_len:4B | seq:8B | tombstone:1B | key | value | crc32:4B) * N ]
[ Sparse Index: (key_len:4B | key | byte_offset:8B) * M ]
[ Bloom Filter: (num_bits:4B | num_hashes:4B | bitset_len:4B | bitset bytes) ]
[ Footer (48B): index_offset:8B | index_size:8B | bloom_offset:8B | bloom_size:8B | max_seq:8B | entry_count:4B | magic:4B ("LSM1") ]
```

---

## Complexity Analysis

Let $N$ be total keys across $L$ active runs (1 MemTable + $S$ SSTables), $B$ be the sparse index interval, and $k$ be the number of Bloom filter hash probes:

| Operation | Time Complexity | Notes |
| :--- | :--- | :--- |
| `put(k, v)` / `remove(k)` | $O(\log M + |k| + |v|)$ | Sequential WAL append + SkipList upsert ($M$ = MemTable entries). |
| `get(k)` (hit) | $O(\log M + S \cdot (k + \log(N_i/B) + B))$ | MemTable checked first, then SSTables newest-to-oldest. |
| `get(k)` (miss) | $O(\log M + S \cdot k)$ | Bloom filters eliminate $>99\%$ of unnecessary SSTable disk seeks. |
| `scan(start, end)` | $O(\sum \log N_i + K \log L)$ | K-way min-heap merge ordered by `(key ASC, seq DESC)` over $K$ output records. |
| `compact()` | $O(N \log S)$ | Full K-way min-heap merge across all SSTables; prunes stale versions and tombstones. |

---

## Build, Test & Benchmark

Requires a C++20 compiler (`clang++` or `g++`) and GNU `make`. Zero external libraries are needed.

```bash
# Build CLI, tests, and benchmark binaries
make all

# Run the 7 deterministic unit, crash-recovery, and differential fuzz test suites
make test

# Run UndefinedBehaviorSanitizer (macOS) or AddressSanitizer + UBSan (Linux)
make test-san

# Run the performance benchmark
make bench
```

### Interactive CLI Example

```bash
./build/lsmkv_cli ./my_db
```

```text
lsmkv> put university_city munich
OK
lsmkv> put major computer_science
OK
lsmkv> get major
computer_science
lsmkv> scan a z
major = computer_science
university_city = munich
(2 entries)
lsmkv> flush
OK
lsmkv> compact
OK
lsmkv> stats
memtable_entries=0 memtable_bytes=0 sstables=1 sstable_bytes=184 next_seq=3 bloom_skips=0 sstable_reads=0 compactions=1
lsmkv> quit
```

---

## Test Coverage

The test suite in [`tests/test_engine.cpp`](tests/test_engine.cpp) validates:
1. **IEEE 802.3 CRC32 Vector Verification** (`"123456789"` $\rightarrow$ `0xCBF43926`).
2. **Bloom Filter Accuracy & Serialization Roundtrip** (0 false negatives across 5,000 keys; $<3\%$ false positive rate at $p=0.01$).
3. **SkipList MemTable Ordering & Tombstones** (sorted snapshots, updates, and delete markers).
4. **WAL Crash Tail Recovery** (appends torn/corrupted bytes at the tail and verifies valid prefix recovery).
5. **SSTable Sparse Index, Bloom Pre-check & Bit-Flip Detection** (mutates a byte on disk and confirms `kIoOrCorruptError`).
6. **Durability, Range Scans & Sequence Monotonicity Across Restarts** (reopens compacted DB and validates post-reopen writes).
7. **Differential Fuzz Oracle (`std::map`)** (2,000 randomized `put`, `remove`, `get`, `scan`, `flush`, and `open` restarts verified against `std::map`).

---

## Benchmark Results

Measured on **Apple Silicon (arm64, Apple clang 16.0.0, `-O2`)** with 128-byte payloads, 128 KB MemTable flush threshold, sparse index interval `16`, and $p=0.01$ Bloom filters:

| Workload | Operations | Throughput | Avg Latency | Details |
| :--- | ---: | ---: | ---: | :--- |
| **Sequential Put** | 10,000 | 159,132.8 ops/s | 6.28 us/op | WAL append + SkipList insert |
| **Random Put + Flush** | 10,000 | 104,138.2 ops/s | 9.60 us/op | Shuffled updates + SSTable flush |
| **Random Get (Hit)** | 10,000 | 46,202.9 ops/s | 21.64 us/op | 10,000 / 10,000 hits |
| **Random Get (Miss)** | 10,000 | 1,591,628.0 ops/s | 0.63 us/op | 19,813 Bloom skips / 187 disk reads (99.07% avoided) |
| **Range Scan (100 keys)** | 200 | 180.2 ops/s | 5.55 ms/op | 20,000 total rows merged |
| **Full Compaction** | 1 | 63.4 ops/s | 15.76 ms/op | Merged to 1 SSTable (1,690,167 bytes) |

---

## License

MIT License — see [`LICENSE`](LICENSE).

