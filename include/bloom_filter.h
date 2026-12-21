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
        // Larger filters round up to a whole 512-bit group. Keep tiny runs small.
        groups_=words<8 ? 1 : (words+7)/8;
        bits_.resize(words>=8 ? groups_*8 : (words ? words : 1));
    }

    static uint64_t hash(std::string_view key) {
        uint64_t h=14695981039346656037ull;
        for (unsigned char c:key) h=(h^c)*1099511628211ull;
        return mix(h);
    }

    void add(std::string_view key) { add_hash(hash(key)); }
    void add_hash(uint64_t h) {
        probes(h,[&](size_t word,uint64_t mask) {
            bits_[word]|=mask;
            return true;
        });
    }

    bool might_contain(std::string_view key) const {
        return might_contain_hash(hash(key));
    }

    bool might_contain_hash(uint64_t h) const {
        return probes(h,[&](size_t word,uint64_t mask) { return (bits_[word]&mask)!=0; });
    }

    size_t bytes() const { return bits_.size()*sizeof(uint64_t); }

private:
    std::vector<uint64_t> bits_;
    size_t groups_=1;

    // Keep all seven probes in one contiguous region. Nine bits per probe
    // select a position in that group. Scale down for tiny filters.
    template<class Probe>
    bool probes(uint64_t hash, Probe probe) const {
        const size_t base=static_cast<size_t>(mix(hash)%groups_)*8;
        const size_t width=bits_.size()<8 ? bits_.size()*64 : 512;
        for (int i=0;i<7;++i,hash>>=9) {
            const size_t bit=(static_cast<size_t>(hash&511)*width)>>9;
            if (!probe(base+bit/64,uint64_t(1)<<(bit%64))) return false;
        }
        return true;
    }
    static uint64_t mix(uint64_t x) {
        x=(x^(x>>30))*0xbf58476d1ce4e5b9ull;
        x=(x^(x>>27))*0x94d049bb133111ebull;
        return x^(x>>31);
    }
};
