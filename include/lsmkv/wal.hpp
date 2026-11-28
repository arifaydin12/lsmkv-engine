#ifndef LSMKV_WAL_HPP
#define LSMKV_WAL_HPP

#include "lsmkv/types.hpp"

#include <filesystem>
#include <fstream>
#include <vector>

namespace lsmkv {

/**
 * Append-only Write-Ahead Log protecting uncommitted MemTable mutations.
 * Each record carries a CRC32 checksum over its header and payload so partial
 * tail writes from crashes can be safely detected and ignored during recovery.
 */
class WriteAheadLog {
public:
    explicit WriteAheadLog(std::filesystem::path path, bool sync_on_write = false);

    bool open_append();
    bool append(const InternalRecord& record);
    void close();
    bool reset();

    static bool replay(const std::filesystem::path& path, std::vector<InternalRecord>& out_records);

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
    bool sync_on_write_ = false;
    std::ofstream out_;
};

}  // namespace lsmkv

#endif  // LSMKV_WAL_HPP

