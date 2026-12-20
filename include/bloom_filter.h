#pragma once

#include <cstdint>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

// Seven probes with ten bits per expected key. Rebuilt from the immutable run.
class BloomFilter {
public:
    explicit BloomFilter(size_t expected=0) {
        if (expected>(std::numeric_limits<size_t>::max()-63)/10)
            throw std::length_error("Bloom filter too large");
        size_t words=(expected*10+63)/64;
        bits_.resize(words ? words : 1);
    }

    static uint64_t hash(std::string_view key) {
        uint64_t h=14695981039346656037ull;
        for (unsigned char c:key) h=(h^c)*1099511628211ull;
        return mix(h);
    }

    void add(std::string_view key) { add_hash(hash(key)); }
    void add_hash(uint64_t h) {
        const uint64_t step=mix(h^0x9e3779b97f4a7c15ull)|1;
        for (int i=0;i<7;++i,h+=step) {
            auto bit=h%(uint64_t(bits_.size())*64);
            bits_[size_t(bit/64)] |= uint64_t(1)<<(bit%64);
        }
    }

    bool might_contain(std::string_view key) const {
        uint64_t h=hash(key), step=mix(h^0x9e3779b97f4a7c15ull)|1;
        for (int i=0;i<7;++i,h+=step) {
            auto bit=h%(uint64_t(bits_.size())*64);
            if (!(bits_[size_t(bit/64)] & (uint64_t(1)<<(bit%64)))) return false;
        }
        return true;
    }

    size_t bytes() const { return bits_.size()*sizeof(uint64_t); }

private:
    std::vector<uint64_t> bits_;
    static uint64_t mix(uint64_t x) {
        x=(x^(x>>30))*0xbf58476d1ce4e5b9ull;
        x=(x^(x>>27))*0x94d049bb133111ebull;
        return x^(x>>31);
    }
};
