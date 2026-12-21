#pragma once
#include "kv_store.h"

namespace http_json {
struct Result {
    int status;
    std::string body;
};
Result error(int status, const std::string& reason);
Result put(KVStore& db, const std::string& key, const std::string& payload);
Result get(KVStore& db, const std::string& key);
Result scan(KVStore& db, const std::string& prefix);
Result stats(KVStore& db);
}
