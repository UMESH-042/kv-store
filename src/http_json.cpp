// Keep JSON templates separate from the HTTP implementation to reduce compiler memory.
#include "http_json.h"
#include <json.hpp>
#include <stdexcept>

namespace http_json {
using Json = nlohmann::json;

Result error(int status, const std::string& reason) {
    return {status, Json{{"error", reason}}.dump()};
}

Result put(KVStore& db, const std::string& key, const std::string& payload) {
    Json body;
    try {
        body = Json::parse(payload, [](int depth, Json::parse_event_t, Json&) {
            if (depth > 32) throw std::invalid_argument("too deep");
            return true;
        });
    } catch (const Json::exception&) {
        return error(400, "invalid JSON or excessive nesting");
    } catch (const std::invalid_argument&) {
        return error(400, "invalid JSON or excessive nesting");
    }
    if (!body.is_object() || body.size() != 1 || !body.contains("value"))
        return error(400, "expected a single value field");
    db.put(key, body["value"].dump());
    return {204, {}};
}

Result get(KVStore& db, const std::string& key) {
    auto value = db.get(key);
    if (!value) return error(404, "missing key");
    return {200, Json{{"key", key}, {"value", Json::parse(*value)}}.dump()};
}

Result scan(KVStore& db, const std::string& prefix) {
    auto rows = db.scan(prefix);
    if (rows.size() > 100) return error(422, "more than 100 matches, narrow prefix");
    auto items = Json::array();
    for (const auto& [key, value] : rows)
        items.push_back({{"key", key}, {"value", Json::parse(*value)}});
    return {200, Json{{"items", std::move(items)}}.dump()};
}

Result stats(KVStore& db) {
    auto s = db.stats();
    return {200, Json{{"runs", s.runs}, {"table_records", s.records},
                      {"cache_hits", s.cache_hits}, {"cache_misses", s.cache_misses},
                      {"bloom_checks", s.bloom_checks}}.dump()};
}
}
