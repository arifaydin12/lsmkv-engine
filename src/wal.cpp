#include "lsmkv/wal.hpp"
#include "lsmkv/codec.hpp"
#include "lsmkv/crc32.hpp"

#include <array>

namespace lsmkv {

namespace {
constexpr std::size_t kWalHeaderBytes = 4 + 8 + 1 + 4 + 4;  // crc32 + seq + tombstone + key_len + val_len
constexpr std::uint32_t kMaxWalFieldBytes = 64U * 1024U * 1024U;
}  // namespace

WriteAheadLog::WriteAheadLog(std::filesystem::path path, bool sync_on_write)
    : path_(std::move(path)), sync_on_write_(sync_on_write) {}

bool WriteAheadLog::open_append() {
    close();
    out_.open(path_, std::ios::binary | std::ios::app);
    return out_.is_open();
}

bool WriteAheadLog::append(const InternalRecord& record) {
    if (!out_.is_open() && !open_append()) {
        return false;
    }

    std::vector<std::uint8_t> payload;
    payload.reserve(17 + record.key.size() + record.value.size());
    codec::append_u64(payload, record.seq);
    codec::append_u8(payload, record.tombstone ? 1U : 0U);
    codec::append_u32(payload, static_cast<std::uint32_t>(record.key.size()));
    codec::append_u32(payload, static_cast<std::uint32_t>(record.value.size()));
    codec::append_bytes(payload, record.key);
    codec::append_bytes(payload, record.value);

    const std::uint32_t checksum = crc32(payload.data(), payload.size());

    std::vector<std::uint8_t> frame;
    frame.reserve(4 + payload.size());
    codec::append_u32(frame, checksum);
    frame.insert(frame.end(), payload.begin(), payload.end());

    out_.write(reinterpret_cast<const char*>(frame.data()), static_cast<std::streamsize>(frame.size()));
    if (!out_.good()) {
        return false;
    }
    (void)sync_on_write_;
    out_.flush();
    return out_.good();
}

void WriteAheadLog::close() {
    if (out_.is_open()) {
        out_.flush();
        out_.close();
    }
}

bool WriteAheadLog::reset() {
    close();
    out_.open(path_, std::ios::binary | std::ios::trunc);
    if (!out_.is_open()) {
        return false;
    }
    out_.flush();
    return out_.good();
}

bool WriteAheadLog::replay(const std::filesystem::path& path, std::vector<InternalRecord>& out_records) {
    out_records.clear();
    if (!std::filesystem::exists(path)) {
        return true;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }

    while (true) {
        std::array<std::uint8_t, kWalHeaderBytes> hdr{};
        in.read(reinterpret_cast<char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
        if (in.gcount() == 0) {
            break;  // Clean EOF.
        }
        if (in.gcount() != static_cast<std::streamsize>(hdr.size())) {
            break;  // Truncated tail record ignored on crash recovery.
        }

        const std::uint32_t expected_crc = codec::read_u32(hdr.data());
        const std::uint64_t seq = codec::read_u64(hdr.data() + 4);
        const bool tombstone = hdr[12] != 0U;
        const std::uint32_t key_len = codec::read_u32(hdr.data() + 13);
        const std::uint32_t val_len = codec::read_u32(hdr.data() + 17);

        if (key_len > kMaxWalFieldBytes || val_len > kMaxWalFieldBytes) {
            break;
        }

        std::vector<std::uint8_t> body(static_cast<std::size_t>(key_len) + static_cast<std::size_t>(val_len));
        if (!body.empty()) {
            in.read(reinterpret_cast<char*>(body.data()), static_cast<std::streamsize>(body.size()));
            if (in.gcount() != static_cast<std::streamsize>(body.size())) {
                break;  // Partial payload at tail ignored.
            }
        }

        std::uint32_t actual_crc = crc32(hdr.data() + 4, kWalHeaderBytes - 4);
        if (!body.empty()) {
            actual_crc = crc32_extend(actual_crc, body.data(), body.size());
        }
        if (actual_crc != expected_crc) {
            break;  // Corrupted tail record ignored.
        }

        InternalRecord rec;
        rec.key = codec::read_string(body.data(), key_len);
        rec.value = codec::read_string(body.data() + key_len, val_len);
        rec.seq = seq;
        rec.tombstone = tombstone;
        out_records.push_back(std::move(rec));
    }

    return true;
}

}  // namespace lsmkv
