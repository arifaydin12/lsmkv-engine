#include "lsmkv/sstable.hpp"
#include "lsmkv/codec.hpp"
#include "lsmkv/crc32.hpp"

#include <algorithm>
#include <array>
#include <fstream>

namespace lsmkv {

namespace {

constexpr std::uint32_t kSstableMagic = 0x4C534D31U;  // "LSM1"
constexpr std::size_t kFooterBytes = 48;              // 5 * u64 + 2 * u32
constexpr std::size_t kRecordHeaderBytes = 17;        // key_len(4) + val_len(4) + seq(8) + tombstone(1)

bool decode_record_from_stream(std::ifstream& in, InternalRecord& out_rec, std::uint64_t& bytes_read) {
    std::array<std::uint8_t, kRecordHeaderBytes> hdr{};
    in.read(reinterpret_cast<char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
    if (in.gcount() != static_cast<std::streamsize>(hdr.size())) {
        return false;
    }

    const std::uint32_t key_len = codec::read_u32(hdr.data());
    const std::uint32_t val_len = codec::read_u32(hdr.data() + 4);
    const std::uint64_t seq = codec::read_u64(hdr.data() + 8);
    const bool tombstone = hdr[16] != 0U;

    const std::size_t payload_and_crc = static_cast<std::size_t>(key_len) + static_cast<std::size_t>(val_len) + 4U;
    std::vector<std::uint8_t> buf(payload_and_crc);
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    if (in.gcount() != static_cast<std::streamsize>(buf.size())) {
        return false;
    }

    const std::size_t payload_len = static_cast<std::size_t>(key_len) + static_cast<std::size_t>(val_len);
    const std::uint32_t expected_crc = codec::read_u32(buf.data() + payload_len);
    std::uint32_t actual_crc = crc32(hdr.data(), hdr.size());
    if (payload_len > 0) {
        actual_crc = crc32_extend(actual_crc, buf.data(), payload_len);
    }
    if (actual_crc != expected_crc) {
        return false;
    }

    out_rec.key = codec::read_string(buf.data(), key_len);
    out_rec.value = codec::read_string(buf.data() + key_len, val_len);
    out_rec.seq = seq;
    out_rec.tombstone = tombstone;
    bytes_read = kRecordHeaderBytes + payload_and_crc;
    return true;
}

}  // namespace

bool SSTable::write_from_sorted(
    const std::filesystem::path& target_path,
    const std::vector<InternalRecord>& records,
    std::size_t sparse_index_interval,
    double bloom_false_positive_rate,
    std::uint64_t id,
    std::optional<SSTable>& out_table) {

    const std::filesystem::path tmp_path = target_path.string() + ".tmp";
    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }

    const std::size_t interval = std::max<std::size_t>(sparse_index_interval, 1U);
    BloomFilter bloom(records.size(), bloom_false_positive_rate);
    std::vector<IndexEntry> sparse_index;

    std::uint64_t offset = 0;
    std::uint64_t max_seq = 0;

    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto& rec = records[i];
        max_seq = std::max(max_seq, rec.seq);
        if (i % interval == 0) {
            sparse_index.push_back(IndexEntry{rec.key, offset});
        }
        bloom.add(rec.key);

        std::vector<std::uint8_t> encoded;
        encoded.reserve(kRecordHeaderBytes + rec.key.size() + rec.value.size() + 4U);
        codec::append_u32(encoded, static_cast<std::uint32_t>(rec.key.size()));
        codec::append_u32(encoded, static_cast<std::uint32_t>(rec.value.size()));
        codec::append_u64(encoded, rec.seq);
        codec::append_u8(encoded, rec.tombstone ? 1U : 0U);
        codec::append_bytes(encoded, rec.key);
        codec::append_bytes(encoded, rec.value);

        const std::uint32_t checksum = crc32(encoded.data(), encoded.size());
        codec::append_u32(encoded, checksum);

        out.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
        if (!out.good()) {
            return false;
        }
        offset += encoded.size();
    }

    const std::uint64_t index_offset = offset;
    std::vector<std::uint8_t> index_buf;
    for (const auto& entry : sparse_index) {
        codec::append_u32(index_buf, static_cast<std::uint32_t>(entry.key.size()));
        codec::append_bytes(index_buf, entry.key);
        codec::append_u64(index_buf, entry.offset);
    }
    if (!index_buf.empty()) {
        out.write(reinterpret_cast<const char*>(index_buf.data()), static_cast<std::streamsize>(index_buf.size()));
        if (!out.good()) {
            return false;
        }
    }
    const std::uint64_t index_size = index_buf.size();
    offset += index_size;

    const std::uint64_t bloom_offset = offset;
    const std::vector<std::uint8_t> bloom_buf = bloom.serialize();
    out.write(reinterpret_cast<const char*>(bloom_buf.data()), static_cast<std::streamsize>(bloom_buf.size()));
    if (!out.good()) {
        return false;
    }
    const std::uint64_t bloom_size = bloom_buf.size();
    offset += bloom_size;

    std::vector<std::uint8_t> footer;
    footer.reserve(kFooterBytes);
    codec::append_u64(footer, index_offset);
    codec::append_u64(footer, index_size);
    codec::append_u64(footer, bloom_offset);
    codec::append_u64(footer, bloom_size);
    codec::append_u64(footer, max_seq);
    codec::append_u32(footer, static_cast<std::uint32_t>(records.size()));
    codec::append_u32(footer, kSstableMagic);

    out.write(reinterpret_cast<const char*>(footer.data()), static_cast<std::streamsize>(footer.size()));
    out.flush();
    if (!out.good()) {
        return false;
    }
    out.close();

    std::error_code ec;
    std::filesystem::rename(tmp_path, target_path, ec);
    if (ec) {
        return false;
    }

    SSTable table;
    table.id_ = id;
    table.path_ = target_path;
    table.data_end_offset_ = index_offset;
    table.file_size_ = offset + kFooterBytes;
    table.entry_count_ = static_cast<std::uint32_t>(records.size());
    table.sparse_index_ = std::move(sparse_index);
    table.bloom_ = std::move(bloom);
    out_table = std::move(table);
    return true;
}

bool SSTable::open(const std::filesystem::path& path, std::uint64_t id, std::optional<SSTable>& out_table) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return false;
    }

    const std::streamoff total_size_off = in.tellg();
    if (total_size_off < static_cast<std::streamoff>(kFooterBytes)) {
        return false;
    }
    const std::uint64_t total_size = static_cast<std::uint64_t>(total_size_off);

    in.seekg(static_cast<std::streamoff>(total_size - kFooterBytes), std::ios::beg);
    std::array<std::uint8_t, kFooterBytes> footer{};
    in.read(reinterpret_cast<char*>(footer.data()), static_cast<std::streamsize>(footer.size()));
    if (!in.good()) {
        return false;
    }

    const std::uint64_t index_offset = codec::read_u64(footer.data());
    const std::uint64_t index_size = codec::read_u64(footer.data() + 8);
    const std::uint64_t bloom_offset = codec::read_u64(footer.data() + 16);
    const std::uint64_t bloom_size = codec::read_u64(footer.data() + 24);
    const std::uint32_t entry_count = codec::read_u32(footer.data() + 40);
    const std::uint32_t magic = codec::read_u32(footer.data() + 44);

    if (magic != kSstableMagic) {
        return false;
    }
    if (index_offset + index_size != bloom_offset || bloom_offset + bloom_size != total_size - kFooterBytes) {
        return false;
    }

    std::vector<IndexEntry> sparse_index;
    if (index_size > 0) {
        std::vector<std::uint8_t> idx_buf(static_cast<std::size_t>(index_size));
        in.seekg(static_cast<std::streamoff>(index_offset), std::ios::beg);
        in.read(reinterpret_cast<char*>(idx_buf.data()), static_cast<std::streamsize>(idx_buf.size()));
        if (!in.good()) {
            return false;
        }
        std::size_t pos = 0;
        while (pos < idx_buf.size()) {
            if (pos + 4 > idx_buf.size()) {
                return false;
            }
            const std::uint32_t klen = codec::read_u32(idx_buf.data() + pos);
            pos += 4;
            if (pos + klen + 8 > idx_buf.size()) {
                return false;
            }
            std::string key = codec::read_string(idx_buf.data() + pos, klen);
            pos += klen;
            const std::uint64_t off = codec::read_u64(idx_buf.data() + pos);
            pos += 8;
            sparse_index.push_back(IndexEntry{std::move(key), off});
        }
    }

    std::vector<std::uint8_t> bloom_buf(static_cast<std::size_t>(bloom_size));
    in.seekg(static_cast<std::streamoff>(bloom_offset), std::ios::beg);
    in.read(reinterpret_cast<char*>(bloom_buf.data()), static_cast<std::streamsize>(bloom_buf.size()));
    if (!in.good()) {
        return false;
    }

    BloomFilter bloom;
    if (!BloomFilter::deserialize(bloom_buf.data(), bloom_buf.size(), bloom)) {
        return false;
    }

    SSTable table;
    table.id_ = id;
    table.path_ = path;
    table.data_end_offset_ = index_offset;
    table.file_size_ = total_size;
    table.entry_count_ = entry_count;
    table.sparse_index_ = std::move(sparse_index);
    table.bloom_ = std::move(bloom);
    out_table = std::move(table);
    return true;
}

SSTable::LookupStatus SSTable::get(std::string_view key, InternalRecord& out_record) const {
    if (!bloom_.may_contain(key)) {
        return LookupStatus::kBloomMiss;
    }
    if (sparse_index_.empty() || key < sparse_index_.front().key) {
        return LookupStatus::kIndexMiss;
    }

    auto it = std::upper_bound(
        sparse_index_.begin(),
        sparse_index_.end(),
        key,
        [](std::string_view target, const IndexEntry& entry) { return target < entry.key; });

    const std::size_t idx = static_cast<std::size_t>(std::distance(sparse_index_.begin(), it)) - 1U;
    const std::uint64_t start_off = sparse_index_[idx].offset;
    const std::uint64_t end_off = (idx + 1U < sparse_index_.size()) ? sparse_index_[idx + 1U].offset : data_end_offset_;

    std::ifstream in(path_, std::ios::binary);
    if (!in.is_open()) {
        return LookupStatus::kIoOrCorruptError;
    }
    in.seekg(static_cast<std::streamoff>(start_off), std::ios::beg);

    std::uint64_t cursor = start_off;
    while (cursor < end_off) {
        InternalRecord rec;
        std::uint64_t bytes_read = 0;
        if (!decode_record_from_stream(in, rec, bytes_read)) {
            return LookupStatus::kIoOrCorruptError;
        }
        cursor += bytes_read;
        if (rec.key == key) {
            out_record = std::move(rec);
            return LookupStatus::kFound;
        }
        if (rec.key > key) {
            return LookupStatus::kIndexMiss;
        }
    }

    return LookupStatus::kIndexMiss;
}

bool SSTable::read_all(std::vector<InternalRecord>& out_records) const {
    out_records.clear();
    out_records.reserve(entry_count_);
    if (data_end_offset_ == 0) {
        return true;
    }

    std::ifstream in(path_, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }

    std::uint64_t cursor = 0;
    while (cursor < data_end_offset_) {
        InternalRecord rec;
        std::uint64_t bytes_read = 0;
        if (!decode_record_from_stream(in, rec, bytes_read)) {
            return false;
        }
        cursor += bytes_read;
        out_records.push_back(std::move(rec));
    }
    return true;
}

}  // namespace lsmkv

