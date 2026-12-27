#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace csvduck {

class HyperLogLog {
public:
    static constexpr std::size_t kPrecision = 12;
    static constexpr std::size_t kRegisters = std::size_t{1} << kPrecision;

    HyperLogLog() = default;

    void add(std::string_view value);
    void merge(const HyperLogLog& other);
    void reset();
    double estimate() const;
    static constexpr std::size_t register_count() noexcept { return kRegisters; }

private:
    static std::uint64_t hash64(std::string_view value) noexcept;
    std::array<std::uint8_t, kRegisters> registers_{};
};

}  // namespace csvduck
