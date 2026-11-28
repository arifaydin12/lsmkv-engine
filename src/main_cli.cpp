#include "lsmkv/engine.hpp"

#include <iostream>
#include <memory>
#include <sstream>
#include <string>

namespace {

void print_help() {
    std::cout
        << "lsmkv-cli commands:\n"
        << "  put <key> <value>           Insert or update a key\n"
        << "  get <key>                   Retrieve value for a key\n"
        << "  del <key>                   Delete a key (writes tombstone)\n"
        << "  scan <start_key> <end_key>  Range scan inclusive [start_key, end_key]\n"
        << "  flush                       Flush MemTable to an immutable SSTable\n"
        << "  compact                     Compact all SSTables via K-way merge\n"
        << "  stats                       Display storage engine metrics\n"
        << "  help                        Show this help message\n"
        << "  quit                        Exit CLI\n";
}

}  // namespace

int main(int argc, char** argv) {
    const std::string db_dir = (argc >= 2) ? argv[1] : "./lsmkv_data";

    lsmkv::EngineOptions opts;
    std::unique_ptr<lsmkv::DB> db;
    if (!lsmkv::DB::open(db_dir, opts, db)) {
        std::cerr << "Error: failed to open database at " << db_dir << '\n';
        return 1;
    }

    std::cout << "Opened lsmkv database at '" << db_dir << "'. Type 'help' for commands.\n";

    std::string line;
    while (std::cout << "lsmkv> " && std::getline(std::cin, line)) {
        std::istringstream iss(line);
        std::string cmd;
        if (!(iss >> cmd)) {
            continue;
        }

        if (cmd == "quit" || cmd == "exit") {
            break;
        }
        if (cmd == "help") {
            print_help();
            continue;
        }
        if (cmd == "put") {
            std::string key;
            if (!(iss >> key)) {
                std::cout << "Usage: put <key> <value>\n";
                continue;
            }
            std::string rest;
            std::getline(iss, rest);
            if (!rest.empty() && rest.front() == ' ') {
                rest.erase(0, 1);
            }
            std::cout << (db->put(std::move(key), std::move(rest)) ? "OK\n" : "ERR\n");
        } else if (cmd == "get") {
            std::string key;
            if (!(iss >> key)) {
                std::cout << "Usage: get <key>\n";
                continue;
            }
            const auto res = db->get(key);
            if (res.found) {
                std::cout << res.value << '\n';
            } else {
                std::cout << "(not found)\n";
            }
        } else if (cmd == "del") {
            std::string key;
            if (!(iss >> key)) {
                std::cout << "Usage: del <key>\n";
                continue;
            }
            std::cout << (db->remove(std::move(key)) ? "OK\n" : "ERR\n");
        } else if (cmd == "scan") {
            std::string start_k, end_k;
            if (!(iss >> start_k >> end_k)) {
                std::cout << "Usage: scan <start_key> <end_key>\n";
                continue;
            }
            const auto items = db->scan(start_k, end_k);
            for (const auto& [k, v] : items) {
                std::cout << k << " = " << v << '\n';
            }
            std::cout << "(" << items.size() << " entries)\n";
        } else if (cmd == "flush") {
            std::cout << (db->flush() ? "OK\n" : "ERR\n");
        } else if (cmd == "compact") {
            std::cout << (db->compact() ? "OK\n" : "ERR\n");
        } else if (cmd == "stats") {
            const auto st = db->stats();
            std::cout
                << "memtable_entries=" << st.memtable_entries
                << " memtable_bytes=" << st.memtable_bytes
                << " sstables=" << st.sstable_count
                << " sstable_bytes=" << st.total_sstable_bytes
                << " next_seq=" << st.next_sequence
                << " bloom_skips=" << st.bloom_skips
                << " sstable_reads=" << st.sstable_reads
                << " compactions=" << st.compactions << '\n';
        } else {
            std::cout << "Unknown command '" << cmd << "'. Type 'help'.\n";
        }
    }

    return 0;
}

