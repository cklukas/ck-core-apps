// ck-seabattle: small deterministic random generator (SplitMix64), so that
// placements and computer moves are reproducible from a seed in the tests.
#ifndef CK_SEABATTLE_CORE_RNG_HPP
#define CK_SEABATTLE_CORE_RNG_HPP

#include <cstdint>

namespace cksb {

class Rng {
public:
    explicit Rng(uint64_t seed = 1) : s_(seed) {}
    uint64_t next()
    {
        uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    // Uniform integer in [0, n) without modulo bias.
    uint32_t below(uint32_t n)
    {
        if (n <= 1) return 0;
        uint64_t limit = UINT64_MAX - (UINT64_MAX % n);
        uint64_t v;
        do { v = next(); } while (v >= limit);
        return uint32_t(v % n);
    }

private:
    uint64_t s_;
};

} // namespace cksb

#endif
