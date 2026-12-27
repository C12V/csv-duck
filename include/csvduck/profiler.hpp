#pragma once

#include "csvduck/parser.hpp"

#include <cstddef>
#include <cstdint>
#include <istream>
#include <string>
#include <string_view>
#include <vector>

namespace csvduck {

enum class ColumnType {
    Null,
    Int64,
    Double,
    Bool,
    Date,
    String,
};

std::string_view type_name(ColumnType type) noexcept;
bool is_null_token(std::string_view value) noexcept;
bool try_parse_int64(std::string_view value, std::int64_t& out) noexcept;
bool try_parse_double(std::string_view value, double& out) noexcept;
bool try_parse_bool(std::string_view value, bool& out) noexcept;
bool try_parse_date(std::string_view value) noexcept;

struct ColumnProfile {
    std::string name;
    ColumnType inferred_type = ColumnType::Null;
    std::size_t total_rows = 0;
    std::size_t null_count = 0;
    std::size_t approx_distinct = 0;
    bool has_numeric = false;
    double min_num = 0.0;
    double max_num = 0.0;
    double sum_num = 0.0;
    double mean_num = 0.0;
    std::string min_str;
    std::string max_str;
};

std::vector<ColumnProfile> profile_stream(std::istream& input, ParseOptions options = {});
std::vector<ColumnProfile> profile_table(const CsvTable& table);

}  // namespace csvduck
