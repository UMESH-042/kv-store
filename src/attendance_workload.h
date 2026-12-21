#pragma once
#include "memtable.h"
#include <charconv>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace attendance {
using std::string;
constexpr size_t flush_bytes = 16 * 1024 * 1024;
constexpr size_t cache_bytes = 1024 * 1024;

inline void require(bool ok, const string& why) {
    if (!ok) throw std::runtime_error(why);
}
inline int number(const string& text, int limit) {
    int n = 0;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, n);
    require(result.ec == std::errc{} && result.ptr == end && n > 0 && n <= limit,
            "Expected a positive integer up to " + std::to_string(limit));
    return n;
}
inline string padded(int id) {
    auto digits = std::to_string(id);
    return string(6 - digits.size(), '0') + digits;
}
inline string prefix(int session) { return "att:" + padded(session) + ":"; }
inline string key(int session, int trainee) { return prefix(session) + padded(trainee); }

// Session summaries include absences. Missing keys are unknown trainees.
inline string summary(int session, int trainee) {
    const int bucket = (session * 17 + trainee * 31) % 100;
    if (bucket < 5) return "absent";
    return bucket < 15 ? "late" : "present";
}
struct Query { string id; Value answer; };
inline std::vector<Query> trace(int people, int sessions, int count, bool recent, unsigned seed_id) {
    std::mt19937 rng(seed_id);
    std::vector<Query> queries;
    queries.reserve(count);
    for (int i = 0; i < count; ++i) {
        const int s = recent ? sessions : static_cast<int>(rng() % sessions) + 1;
        const int t = static_cast<int>(rng() % people) + 1;
        queries.push_back({key(s,t),summary(s,t)});
    }
    return queries;
}

// Two calls are safe here only because a single application thread owns this store.
template<class Store>
bool checkin(Store& db, const string& id, const string& stamp) {
    if (db.get(id)) return false;
    db.put(id, stamp);
    return true;
}
} // namespace attendance
