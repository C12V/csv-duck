#include "csvduck/hll.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace csvduck {

std::uint64_t HyperLogLog::hash64(std::string_view value) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : value) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    // SplitMix64 finalizer improves bit avalanche for sequential keys
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31;
    return h;
}

void HyperLogLog::add(std::string_view value) {
    const std::uint64_t x = hash64(value);
    const std::size_t idx = static_cast<std::size_t>(x >> (64 - kPrecision));
    const std::uint64_t w = (x << kPrecision) | (std::uint64_t{1} << (kPrecision - 1));
    const std::uint8_t rank = static_cast<std::uint8_t>(std::countl_zero(w) + 1);
    if (rank > registers_[idx]) {
        registers_[idx] = rank;
    }
}

void HyperLogLog::merge(const HyperLogLog& other) {
    for (std::size_t i = 0; i < kRegisters; ++i) {
        registers_[i] = std::max(registers_[i], other.registers_[i]);
    }
}

void HyperLogLog::reset() {
    registers_.fill(0);
}

double HyperLogLog::estimate() const {
    constexpr double m = static_cast<double>(kRegisters);
    constexpr double alpha = 0.7213 / (1.0 + 1.079 / m);

    double harmonic_sum = 0.0;
    std::size_t zeros = 0;
    for (std::uint8_t r : registers_) {
        harmonic_sum += std::ldexp(1.0, -static_cast<int>(r));
        if (r == 0) {
            ++zeros;
        }
    }

    double raw = alpha * m * m / harmonic_sum;
    if (raw <= 2.5 * m && zeros > 0) {
        return m * std::log(m / static_cast<double>(zeros));
    }

    constexpr double two32 = 4294967296.0;
    if (raw > (two32 / 30.0)) {
        return -two32 * std::log(1.0 - (raw / two32));
    }
    return raw;
}

}  // namespace csvduck
