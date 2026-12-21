// Build from the repository root using the commands in docs/user-guide.md.
#include "kv_store.h"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::cerr << "Usage: attendance-demo NEW_DIRECTORY\n";
        return 2;
    }
    const std::string prefix = "att:000001:";
    const std::string first = prefix + "000007";
    const std::string second = prefix + "000042";
    {
        KVStore db(argv[1]);
        // One caller owns this example. A scan followed by a put is not atomic.
        if (!db.scan(prefix).empty()) {
            std::cerr << "Session already contains data. Choose a fresh directory.\n";
            return 2;
        }
        db.put(first, "present");
        db.put(second, "late");
        db.flush();  // Put the original versions in a sorted table.
        db.put(second, "present");
        db.erase(first);
    } // Release the directory lock. The last two changes are in the log.

    KVStore reopened(argv[1]);
    const auto status = reopened.get(second);
    const auto roster = reopened.scan(prefix);
    if (reopened.get(first) || !status || *status != "present" ||
        roster.size() != 1 || roster.at(second) != status) {
        throw std::runtime_error("Unexpected roster after reopening");
    }

    for (const auto& [key, value] : roster) {
        std::cout << key << '\t' << *value << '\n';
    }
    reopened.compact();
    if (reopened.scan(prefix) != roster) {
        throw std::runtime_error("Roster changed during compaction");
    }
    std::cout << "Verified after reopen and compaction.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
