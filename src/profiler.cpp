#include "csvduck/profiler.hpp"

#include "csvduck/hll.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>

namespace csvduck {
namespace {

std::string_view trim(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return sv;
}

bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool is_leap(int year) noexcept {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int days_in_month(int year, int month) noexcept {
    static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 0;
    }
    if (month == 2 && is_leap(year)) {
        return 29;
    }
    return kDays[month - 1];
}

struct ColumnAccumulator {
    std::string name;
    std::size_t total = 0;
    std::size_t nulls = 0;
    bool can_int = true;
    bool can_double = true;
    bool can_bool = true;
    bool can_date = true;
    bool has_value = false;
    bool has_num = false;
    double min_num = std::numeric_limits<double>::infinity();
    double max_num = -std::numeric_limits<double>::infinity();
    double sum_num = 0.0;
    std::size_t num_count = 0;
    std::string min_str;
    std::string max_str;
    HyperLogLog hll;

    void observe(std::string_view raw) {
        ++total;
        if (is_null_token(raw)) {
            ++nulls;
            return;
        }
        std::string_view v = trim(raw);
        hll.add(v);

        if (!has_value) {
            min_str.assign(v);
            max_str.assign(v);
            has_value = true;
        } else {
            if (v < min_str) min_str.assign(v);
            if (v > max_str) max_str.assign(v);
        }

        std::int64_t iv = 0;
        double dv = 0.0;
        bool bv = false;

        if (can_int && !try_parse_int64(v, iv)) {
            can_int = false;
        }
        if (can_double) {
            if (try_parse_double(v, dv)) {
                has_num = true;
                min_num = std::min(min_num, dv);
                max_num = std::max(max_num, dv);
                sum_num += dv;
                ++num_count;
            } else {
                can_double = false;
                has_num = false;
            }
        }
        if (can_bool && !try_parse_bool(v, bv)) {
            can_bool = false;
        }
        if (can_date && !try_parse_date(v)) {
            can_date = false;
        }
    }

    ColumnProfile finish() const {
        ColumnProfile p;
        p.name = name;
        p.total_rows = total;
        p.null_count = nulls;
        p.approx_distinct = static_cast<std::size_t>(std::llround(hll.estimate()));
        if (!has_value) {
            p.inferred_type = ColumnType::Null;
        } else if (can_int) {
            p.inferred_type = ColumnType::Int64;
        } else if (can_double) {
            p.inferred_type = ColumnType::Double;
        } else if (can_bool) {
            p.inferred_type = ColumnType::Bool;
        } else if (can_date) {
            p.inferred_type = ColumnType::Date;
        } else {
            p.inferred_type = ColumnType::String;
        }

        if ((p.inferred_type == ColumnType::Int64 || p.inferred_type == ColumnType::Double) &&
            has_num && num_count > 0) {
            p.has_numeric = true;
            p.min_num = min_num;
            p.max_num = max_num;
            p.sum_num = sum_num;
            p.mean_num = sum_num / static_cast<double>(num_count);
        }
        p.min_str = min_str;
        p.max_str = max_str;
        return p;
    }
};

}  // namespace

std::string_view type_name(ColumnType type) noexcept {
    switch (type) {
        case ColumnType::Null:   return "null";
        case ColumnType::Int64:  return "int64";
        case ColumnType::Double: return "double";
        case ColumnType::Bool:   return "bool";
        case ColumnType::Date:   return "date";
        case ColumnType::String: return "string";
    }
    return "string";
}

bool is_null_token(std::string_view value) noexcept {
    std::string_view v = trim(value);
    if (v.empty()) {
        return true;
    }
    return iequals(v, "null") || iequals(v, "na") || iequals(v, "n/a") ||
           iequals(v, "none") || iequals(v, "nan");
}

bool try_parse_int64(std::string_view value, std::int64_t& out) noexcept {
    std::string_view v = trim(value);
    if (v.empty()) {
        return false;
    }
    if (v.front() == '+') {
        v.remove_prefix(1);
        if (v.empty() || v.front() == '-' || v.front() == '+') {
            return false;
        }
    }
    auto res = std::from_chars(v.data(), v.data() + v.size(), out);
    return res.ec == std::errc{} && res.ptr == v.data() + v.size();
}

bool try_parse_double(std::string_view value, double& out) noexcept {
    std::string_view v = trim(value);
    if (v.empty()) {
        return false;
    }
    if (v.front() == '+') {
        v.remove_prefix(1);
        if (v.empty() || v.front() == '-' || v.front() == '+') {
            return false;
        }
    }
    double parsed = 0.0;
    auto res = std::from_chars(v.data(), v.data() + v.size(), parsed);
    if (res.ec != std::errc{} || res.ptr != v.data() + v.size() || !std::isfinite(parsed)) {
        return false;
    }
    out = parsed;
    return true;
}

bool try_parse_bool(std::string_view value, bool& out) noexcept {
    std::string_view v = trim(value);
    if (iequals(v, "true") || iequals(v, "yes")) {
        out = true;
        return true;
    }
    if (iequals(v, "false") || iequals(v, "no")) {
        out = false;
        return true;
    }
    return false;
}

bool try_parse_date(std::string_view value) noexcept {
    std::string_view v = trim(value);
    if (v.size() < 10 || v[4] != '-' || v[7] != '-') {
        return false;
    }
    auto parse_digits = [](std::string_view s, int& out) noexcept -> bool {
        auto res = std::from_chars(s.data(), s.data() + s.size(), out);
        return res.ec == std::errc{} && res.ptr == s.data() + s.size();
    };
    int year = 0, month = 0, day = 0;
    if (!parse_digits(v.substr(0, 4), year) ||
        !parse_digits(v.substr(5, 2), month) ||
        !parse_digits(v.substr(8, 2), day)) {
        return false;
    }
    if (year < 1 || month < 1 || month > 12 || day < 1 || day > days_in_month(year, month)) {
        return false;
    }
    if (v.size() == 10) {
        return true;
    }
    if (v[10] != 'T' && v[10] != ' ') {
        return false;
    }
    if (v.size() < 19 || v[13] != ':' || v[16] != ':') {
        return false;
    }
    int hh = 0, mm = 0, ss = 0;
    if (!parse_digits(v.substr(11, 2), hh) ||
        !parse_digits(v.substr(14, 2), mm) ||
        !parse_digits(v.substr(17, 2), ss)) {
        return false;
    }
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59) {
        return false;
    }
    std::string_view tail = v.substr(19);
    if (tail.empty() || tail == "Z" || tail == "z") {
        return true;
    }
    if (tail.front() == '.') {
        tail.remove_prefix(1);
        std::size_t digits = 0;
        while (digits < tail.size() && std::isdigit(static_cast<unsigned char>(tail[digits]))) {
            ++digits;
        }
        if (digits == 0) return false;
        tail.remove_prefix(digits);
        if (tail.empty() || tail == "Z" || tail == "z") return true;
    }
    if ((tail.front() == '+' || tail.front() == '-') && tail.size() == 6 && tail[3] == ':') {
        int oh = 0, om = 0;
        return parse_digits(tail.substr(1, 2), oh) && parse_digits(tail.substr(4, 2), om) &&
               oh >= 0 && oh <= 23 && om >= 0 && om <= 59;
    }
    return false;
}

std::vector<ColumnProfile> profile_stream(std::istream& input, ParseOptions options) {
    CsvReader reader(input, options);
    std::vector<ColumnAccumulator> accs;
    const auto& hdr = reader.header();
    accs.reserve(hdr.size());
    for (const auto& h : hdr) {
        ColumnAccumulator a;
        a.name = h;
        accs.push_back(std::move(a));
    }

    std::size_t row_count = 0;
    std::vector<std::string> row;
    while (reader.next(row)) {
        while (row.size() > accs.size()) {
            ColumnAccumulator a;
            a.name = "col_" + std::to_string(accs.size());
            a.total = row_count;
            a.nulls = row_count;
            accs.push_back(std::move(a));
        }
        for (std::size_t i = 0; i < accs.size(); ++i) {
            if (i < row.size()) {
                accs[i].observe(row[i]);
            } else {
                accs[i].observe("");
            }
        }
        ++row_count;
    }

    std::vector<ColumnProfile> out;
    out.reserve(accs.size());
    for (const auto& a : accs) {
        out.push_back(a.finish());
    }
    return out;
}

std::vector<ColumnProfile> profile_table(const CsvTable& table) {
    std::vector<ColumnAccumulator> accs;
    accs.reserve(table.headers.size());
    for (const auto& h : table.headers) {
        ColumnAccumulator a;
        a.name = h;
        accs.push_back(std::move(a));
    }
    for (const auto& row : table.rows) {
        for (std::size_t i = 0; i < accs.size(); ++i) {
            accs[i].observe(i < row.size() ? std::string_view(row[i]) : std::string_view{});
        }
    }
    std::vector<ColumnProfile> out;
    out.reserve(accs.size());
    for (const auto& a : accs) {
        out.push_back(a.finish());
    }
    return out;
}

}  // namespace csvduck
