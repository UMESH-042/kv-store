// Run with a new directory. Existing stores are never opened or deleted.
#include "kv_store.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) try {
    if (argc != 2 || !std::filesystem::create_directory(argv[1]))
        throw std::runtime_error("Give a new directory under an existing parent");
    const std::string path = argv[1];
    auto check = [](bool ok) {
        if (!ok) throw std::runtime_error("Unexpected database state");
    };
    {
        KVStore db(path);
        db.put("shop:stock", "7");
        db.flush();
        check(db.get("shop:stock") == "7" && db.stats().runs == 1);
        std::cout << "1  Flushed stock=7 to one sorted table\n";

        // The value 6 is supplied by this single writer. No conditional update.
        WriteBatch sale;
        sale.put("shop:stock", "6").put("shop:sale:42", "paid");
        db.write(sale);
        const auto rows = db.scan("shop:");
        check(rows.size() == 2 && rows.at("shop:stock") == "6" &&
              rows.at("shop:sale:42") == "paid");
        const auto s = db.write_stats();
        check(s.operations == 3 && s.write_requests == 2 && s.wal_syncs == 2);
        std::cout << "2  Sold one item. 3 changes, 2 requests, 2 WAL syncs\n";
    } // No flush of the batch. Reopening must replay it.
    {
        KVStore db(path);
        check(db.get("shop:stock") == "6" && db.get("shop:sale:42") == "paid");
        std::cout << "3  Reopened stock=6, sale=paid\n";
        db.flush();
        db.erase("shop:sale:42");
        db.flush();
        check(!db.get("shop:sale:42") && db.stats().runs == 3);
        std::cout << "4  A tombstone hides the old receipt across three tables\n";
        db.compact();
        check(db.stats().runs == 1 && db.stats().records == 1);
    }
    {
        KVStore db(path);
        check(db.get("shop:stock") == "6" && !db.get("shop:sale:42"));
        std::cout << "5  Reopened one compacted table. Only stock=6 remains\n";
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
