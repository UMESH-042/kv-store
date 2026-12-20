// One process, one application writer. Every operation uses the public KVStore API.
#include "kv_store.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using std::string;
namespace fs = std::filesystem;
constexpr size_t flush_bytes = 16 * 1024 * 1024;
constexpr size_t cache_bytes = 1024 * 1024;
constexpr int trials = 3;

void require(bool ok, const string& why) {
    if (!ok) throw std::runtime_error(why);
}
int number(const string& text, int limit) {
    int n = 0;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, n);
    require(result.ec == std::errc{} && result.ptr == end && n > 0 && n <= limit,
            "Expected a positive integer up to " + std::to_string(limit));
    return n;
}
string padded(int id) {
    auto digits = std::to_string(id);
    return string(6 - digits.size(), '0') + digits;
}
string prefix(int session) { return "att:" + padded(session) + ":"; }
string key(int session, int trainee) { return prefix(session) + padded(trainee); }

// Session summaries include absences. Missing keys are unknown trainees.
string summary(int session, int trainee) {
    const int bucket = (session * 17 + trainee * 31) % 100;
    if (bucket < 5) return "absent";
    return bucket < 15 ? "late" : "present";
}
double us(Clock::time_point start) {
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

void seed(const string& dir, int people, int sessions) {
    KVStore db(dir, flush_bytes, cache_bytes);
    for (int s = 1; s <= sessions; ++s) {
        for (int t = 1; t <= people; ++t) db.put(key(s,t), summary(s,t));
        if (s % std::max(1,sessions/10) == 0)
            std::cout << "seeded_sessions=" << s << std::endl;
    }
    db.flush();
}

struct Samples {
    std::vector<double> durations;
    explicit Samples(int count) { durations.reserve(count); }
    void report(const string& phase, double wall_us) {
        std::sort(durations.begin(), durations.end());
        const auto n = durations.size();
        auto pct = [&](size_t p) { return durations[(n * p - 1) / 100]; };
        std::cout << "phase=" << phase << " ops=" << n << " wall_ms=" << wall_us / 1000
                  << " ops_per_sec=" << static_cast<double>(n) * 1e6 / wall_us
                  << " p50_us=" << pct(50) << " p95_us=" << pct(95)
                  << " p99_us=" << pct(99) << std::endl;
    }
};

struct Query { string id; Value answer; };
void lookups(KVStore& db, int people, int sessions, int count, bool recent, unsigned seed_id) {
    std::mt19937 rng(seed_id);
    std::vector<Query> queries;
    queries.reserve(count);
    for (int i = 0; i < count; ++i) {
        const int s = recent ? sessions : static_cast<int>(rng() % sessions) + 1;
        const int t = static_cast<int>(rng() % people) + 1;
        queries.push_back({key(s,t),summary(s,t)});
    }
    Samples samples(count);
    const auto previous = db.stats();
    const auto begin = Clock::now();
    for (const auto& q : queries) {
        const auto start = Clock::now();
        const auto value = db.get(q.id);
        samples.durations.push_back(us(start));
        if (value != q.answer) throw std::runtime_error("Wrong answer for " + q.id);
    }
    const double elapsed = us(begin);
    const auto next = db.stats();
    samples.report(recent ? "last_session" : "all_sessions", elapsed);
    std::cout << "  hits=" << next.cache_hits - previous.cache_hits
              << " misses=" << next.cache_misses - previous.cache_misses
              << " block_reads=" << next.block_reads - previous.block_reads << '\n';
}

// Validate every historical key and time only the scan call for each roster.
void verify(KVStore& db, int people, int sessions) {
    Samples rosters(sessions);
    double total = 0;
    for (int s = 1; s <= sessions; ++s) {
        const auto p = prefix(s);
        const auto start = Clock::now();
        const auto rows = db.scan(p);
        const double elapsed = us(start);
        total += elapsed;
        rosters.durations.push_back(elapsed);
        require(rows.size() == static_cast<size_t>(people), "Wrong roster size");
        int t = 0;
        for (const auto& row : rows) {
            ++t;
            if (row.first != key(s,t) || row.second != summary(s,t))
                throw std::runtime_error("Wrong roster entry " + row.first);
        }
        require(!db.get(key(s,people+1)), "Unknown trainee found");
    }
    rosters.report("roster_scan_only", total);
    std::cout << "verified_history=" << int64_t(people)*sessions << std::endl;
}

// Two calls are safe here only because a single application thread owns this store.
bool checkin(KVStore& db, const string& id, const string& stamp) {
    if (db.get(id)) return false;
    db.put(id, stamp);
    return true;
}
void live(KVStore& db, int session, int count) {
    Samples samples(count);
    const string stamp = "present@09:00";
    const auto begin = Clock::now();
    for (int t = 1; t <= count; ++t) {
        const auto id = key(session,t);
        const auto start = Clock::now();
        if (!checkin(db,id,stamp)) throw std::runtime_error("Unexpected duplicate");
        samples.durations.push_back(us(start));
    }
    samples.report("new_checkin",us(begin));
    const auto before = db.write_stats().wal_bytes;
    for (int t = 1; t <= count; ++t)
        require(!checkin(db,key(session,t),"present@09:15"), "Retry overwrote original");
    require(db.write_stats().wal_bytes == before, "Retry wrote to log");
    std::cout << "ignored_retries=" << count << " log_bytes=" << before << std::endl;
}
} // namespace

int main(int argc, char** argv) try {
    require(argc == 5 || argc == 6,
            "Usage: attendance NEW_DB TRAINEES SESSIONS READS_PER_TRIAL [NEW_SEED_DIR]");
    const string path = argv[1];
    const int people = number(argv[2], 999998);
    const int sessions = number(argv[3], 999998);
    const int reads = number(argv[4], 1000000);
    const int arrivals = std::min(people, 1000);
    const int64_t rows = int64_t(people) * sessions;
    require(rows <= 50000000, "Use at most 50 million history rows");
    require(fs::create_directory(path), "Choose a fresh database path");
    const string source = argc == 6 ? argv[5] : path;
    if (argc == 6) require(fs::create_directory(source), "Choose a fresh seed path");
    std::cout << std::fixed << std::setprecision(2)
              << "history=" << rows << " trainees=" << people << " sessions=" << sessions
              << " reads_per_trial=" << reads << " trials=" << trials
              << " cache_bytes=" << cache_bytes << " flush_bytes=" << flush_bytes
              << " seed_mode=" << (argc == 6 ? "staged" : "direct") << std::endl;
    seed(source, people, sessions);
    // The fixture is closed and flushed before copying. No seed time counts as throughput.
    if (argc == 6) {
        for (const auto& item : fs::directory_iterator(source)) {
            const auto name = item.path().filename();
            if (name == "MANIFEST" || name.extension() == ".sst")
                fs::copy_file(item.path(), fs::path(path) / name);
        }
    }
    {
        const auto start = Clock::now();
        KVStore db(path, flush_bytes, cache_bytes);
        std::cout << "open_ms=" << us(start)/1000 << " runs=" << db.stats().runs
                  << " active_bytes=" << db.write_stats().active_sstable_bytes << std::endl;
        require(db.stats().records == static_cast<size_t>(rows), "Record count mismatch");
        verify(db, people, sessions);
        for (unsigned trial = 0; trial < trials; ++trial) {
            std::cout << "trial=" << trial+1 << " seed=" << 42+trial << '\n';
            lookups(db, people, sessions, reads, false, 42+trial);
            lookups(db, people, sessions, reads, true, 42+trial);
        }
        live(db, sessions+1, arrivals);
    }
    // No explicit flush of the final session. Reopen to exercise log replay.
    const auto start = Clock::now();
    KVStore db(path, flush_bytes, cache_bytes);
    std::cout << "reopen_ms=" << us(start)/1000 << std::endl;
    const auto latest = db.scan(prefix(sessions+1));
    require(latest.size() == static_cast<size_t>(arrivals), "Missing check-ins after reopen");
    for (int t = 1; t <= arrivals; ++t)
        require(latest.at(key(sessions+1,t)) == "present@09:00", "Wrong first check-in");
    std::cout << "verified_after_reopen=" << arrivals << "\nAttendance checks passed\n";
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "attendance: " << ex.what() << '\n';
    return 1;
}
