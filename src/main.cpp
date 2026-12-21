#include "kv_store.h"
#include <iostream>

void print_stats(const ReadStats& s) {
    std::cout << "runs=" << s.runs
              << " records=" << s.records
              << " index_entries=" << s.index_entries
              << " lookup_index_bytes=" << s.lookup_index_bytes
              << " mapped_bytes=" << s.mapped_bytes
              << " point_decodes=" << s.point_decodes
              << " bloom_bytes=" << s.bloom_bytes << '\n'
              << "bloom_checks=" << s.bloom_checks
              << " bloom_negatives=" << s.bloom_negatives
              << " block_reads=" << s.block_reads << '\n'
              << "cache_hits=" << s.cache_hits
              << " cache_misses=" << s.cache_misses
              << " cache_evictions=" << s.cache_evictions
              << " cache_bytes=" << s.cache_bytes << '\n';
}

void print_writes(const WriteStats& s) {
    std::cout << "wal_bytes=" << s.wal_bytes
              << " sstable_bytes=" << s.sstable_bytes
              << " manifest_bytes=" << s.manifest_bytes
              << " flushes=" << s.flushes
              << " compactions=" << s.compactions
              << " active_sstable_bytes=" << s.active_sstable_bytes << '\n';
}

int main(int argc, char** argv) try {
    std::string cmd = argc>=3 ? argv[2] : "";
    if (argc>=3) {
        KVStore db(argv[1]);
        if (cmd=="put" && argc==5) db.put(argv[3],argv[4]);
        else if (cmd=="del" && argc==4) db.erase(argv[3]);
        else if (cmd=="flush" && argc==3) db.flush();
        else if (cmd=="compact" && argc==3) db.compact();
        else if (cmd=="get" && argc==4) {
            auto v=db.get(argv[3]);
            if (!v) return 1;
            std::cout << *v << '\n';
        } else if (cmd=="stats" && argc==3) {
            print_stats(db.stats());
            print_writes(db.write_stats());
        }
        else if (cmd=="probe" && argc>=4) {
            for (int i=3;i<argc;++i) {
                auto v=db.get(argv[i]);
                std::cout << argv[i] << '\t' << (v ? *v : "(missing)") << '\n';
            }
            print_stats(db.stats());
        } else if (cmd=="scan" && (argc==3 || argc==4)) {
            for (auto& [key,value] : db.scan(argc==4 ? argv[3] : ""))
                std::cout << key << '\t' << *value << '\n';
        } else throw std::invalid_argument("invalid command or arguments");
        return 0;
    }
    throw std::invalid_argument("kv DIR {put KEY VALUE|get KEY|del KEY|scan [PREFIX]|flush|compact|stats|probe KEY ...}");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
