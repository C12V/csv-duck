#include "csvduck/query.hpp"

#include "csvduck/profiler.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace csvduck {

namespace {

std::string_view trim_sv(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::string to_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string format_number(double v) {
    if (!std::isfinite(v)) {
        return "";
    }
    double rounded = std::round(v);
    if (std::fabs(v - rounded) < 1e-9 && std::fabs(v) < 1e15) {
        return std::to_string(static_cast<std::int64_t>(rounded));
    }
    std::ostringstream oss;
    oss << std::setprecision(10) << std::defaultfloat << v;
    return oss.str();
}

std::size_t find_column(const std::vector<std::string>& headers, std::string_view name) {
    for (std::size_t i = 0; i < headers.size(); ++i) {
        if (headers[i] == name) {
            return i;
        }
    }
    throw std::runtime_error("unknown column: " + std::string(name));
}

int compare_cells(std::string_view a, std::string_view b) noexcept {
    double da = 0.0, db = 0.0;
    if (try_parse_double(a, da) && try_parse_double(b, db)) {
        if (da < db) return -1;
        if (da > db) return 1;
        return 0;
    }
    if (a < b) return -1;
    if (a > b) return 1;
    return 0;
}

enum class CompOp { Eq, Ne, Lt, Le, Gt, Ge, Regex };

}  // namespace

struct ExprNode {
    enum class Kind { And, Or, Comp } kind = Kind::Comp;
    std::unique_ptr<ExprNode> left;
    std::unique_ptr<ExprNode> right;
    std::string column;
    CompOp op = CompOp::Eq;
    std::string literal;
    std::optional<std::regex> regex;
    bool has_numeric_lit = false;
    double numeric_lit = 0.0;

    bool eval(const std::vector<std::string>& headers, const std::vector<std::string>& row) const {
        if (kind == Kind::And) {
            return left->eval(headers, row) && right->eval(headers, row);
        }
        if (kind == Kind::Or) {
            return left->eval(headers, row) || right->eval(headers, row);
        }
        std::size_t idx = find_column(headers, column);
        std::string_view cell = idx < row.size() ? std::string_view(row[idx]) : std::string_view{};
        if (op == CompOp::Regex) {
            return std::regex_search(cell.begin(), cell.end(), *regex);
        }
        int cmp = 0;
        double cell_num = 0.0;
        if (has_numeric_lit && try_parse_double(cell, cell_num)) {
            if (cell_num < numeric_lit) cmp = -1;
            else if (cell_num > numeric_lit) cmp = 1;
            else cmp = 0;
        } else {
            if (cell < literal) cmp = -1;
            else if (cell > literal) cmp = 1;
            else cmp = 0;
        }
        switch (op) {
            case CompOp::Eq: return cmp == 0;
            case CompOp::Ne: return cmp != 0;
            case CompOp::Lt: return cmp < 0;
            case CompOp::Le: return cmp <= 0;
            case CompOp::Gt: return cmp > 0;
            case CompOp::Ge: return cmp >= 0;
            case CompOp::Regex: break;
        }
        return false;
    }
};

namespace {

class ExprParser {
public:
    explicit ExprParser(std::string_view src) : src_(src) {}

    std::unique_ptr<ExprNode> parse() {
        auto node = parse_or();
        skip_ws();
        if (pos_ != src_.size()) {
            throw std::runtime_error("unexpected token in filter expression near: " +
                                     std::string(src_.substr(pos_)));
        }
        return node;
    }

private:
    void skip_ws() {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
        }
    }

    bool match_keyword(std::string_view kw) {
        skip_ws();
        if (pos_ + kw.size() > src_.size()) {
            return false;
        }
        for (std::size_t i = 0; i < kw.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(src_[pos_ + i])) !=
                std::tolower(static_cast<unsigned char>(kw[i]))) {
                return false;
            }
        }
        std::size_t end = pos_ + kw.size();
        if (end < src_.size() && (std::isalnum(static_cast<unsigned char>(src_[end])) || src_[end] == '_')) {
            return false;
        }
        pos_ = end;
        return true;
    }

    std::unique_ptr<ExprNode> parse_or() {
        auto left = parse_and();
        while (match_keyword("OR")) {
            auto node = std::make_unique<ExprNode>();
            node->kind = ExprNode::Kind::Or;
            node->left = std::move(left);
            node->right = parse_and();
            left = std::move(node);
        }
        return left;
    }

    std::unique_ptr<ExprNode> parse_and() {
        auto left = parse_primary();
        while (match_keyword("AND")) {
            auto node = std::make_unique<ExprNode>();
            node->kind = ExprNode::Kind::And;
            node->left = std::move(left);
            node->right = parse_primary();
            left = std::move(node);
        }
        return left;
    }

    std::unique_ptr<ExprNode> parse_primary() {
        skip_ws();
        if (pos_ >= src_.size()) {
            throw std::runtime_error("unexpected end of filter expression");
        }
        if (src_[pos_] == '(') {
            ++pos_;
            auto inner = parse_or();
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ')') {
                throw std::runtime_error("missing closing parenthesis in filter expression");
            }
            ++pos_;
            return inner;
        }
        return parse_comparison();
    }

    std::string parse_value() {
        skip_ws();
        if (pos_ >= src_.size()) {
            throw std::runtime_error("expected value in filter expression");
        }
        if (src_[pos_] == '\'' || src_[pos_] == '"') {
            char quote = src_[pos_++];
            std::string out;
            while (pos_ < src_.size() && src_[pos_] != quote) {
                if (src_[pos_] == '\\' && pos_ + 1 < src_.size()) {
                    ++pos_;
                }
                out.push_back(src_[pos_++]);
            }
            if (pos_ >= src_.size() || src_[pos_] != quote) {
                throw std::runtime_error("unterminated string literal in filter expression");
            }
            ++pos_;
            return out;
        }
        std::size_t start = pos_;
        while (pos_ < src_.size() && !std::isspace(static_cast<unsigned char>(src_[pos_])) &&
               src_[pos_] != ')' && src_[pos_] != '(') {
            if (src_[pos_] == '=' || src_[pos_] == '!' || src_[pos_] == '<' ||
                src_[pos_] == '>' || src_[pos_] == '~') {
                break;
            }
            ++pos_;
        }
        if (pos_ == start) {
            throw std::runtime_error("expected identifier or literal in filter expression");
        }
        return std::string(src_.substr(start, pos_ - start));
    }

    CompOp parse_op() {
        skip_ws();
        if (pos_ >= src_.size()) {
            throw std::runtime_error("expected comparison operator");
        }
        if (src_.substr(pos_, 2) == "!=") { pos_ += 2; return CompOp::Ne; }
        if (src_.substr(pos_, 2) == "<=") { pos_ += 2; return CompOp::Le; }
        if (src_.substr(pos_, 2) == ">=") { pos_ += 2; return CompOp::Ge; }
        if (src_.substr(pos_, 2) == "==") { pos_ += 2; return CompOp::Eq; }
        char c = src_[pos_++];
        switch (c) {
            case '=': return CompOp::Eq;
            case '<': return CompOp::Lt;
            case '>': return CompOp::Gt;
            case '~': return CompOp::Regex;
            default:
                throw std::runtime_error(std::string("unsupported operator: ") + c);
        }
    }

    std::unique_ptr<ExprNode> parse_comparison() {
        auto node = std::make_unique<ExprNode>();
        node->kind = ExprNode::Kind::Comp;
        node->column = parse_value();
        node->op = parse_op();
        node->literal = parse_value();
        if (node->op == CompOp::Regex) {
            try {
                node->regex.emplace(node->literal, std::regex::ECMAScript);
            } catch (const std::regex_error& e) {
                throw std::runtime_error(std::string("invalid regex pattern: ") + e.what());
            }
        } else {
            double num = 0.0;
            if (try_parse_double(node->literal, num)) {
                node->has_numeric_lit = true;
                node->numeric_lit = num;
            }
        }
        return node;
    }

    std::string_view src_;
    std::size_t pos_ = 0;
};

struct AggState {
    std::size_t count = 0;
    std::size_t num_count = 0;
    double sum = 0.0;
    double min_num = std::numeric_limits<double>::infinity();
    double max_num = -std::numeric_limits<double>::infinity();
    bool has_num = false;
    bool has_str = false;
    std::string min_str;
    std::string max_str;

    void add(const AggSpec& spec, const std::vector<std::string>& row, std::size_t col_idx) {
        if (spec.func == AggFunc::Count && spec.wildcard) {
            ++count;
            return;
        }
        std::string_view cell = col_idx < row.size() ? std::string_view(row[col_idx]) : std::string_view{};
        if (is_null_token(cell)) {
            return;
        }
        ++count;
        double dv = 0.0;
        bool is_num = try_parse_double(cell, dv);
        if (is_num) {
            sum += dv;
            min_num = std::min(min_num, dv);
            max_num = std::max(max_num, dv);
            ++num_count;
            has_num = true;
        }
        if (!has_str) {
            min_str.assign(cell);
            max_str.assign(cell);
            has_str = true;
        } else {
            if (cell < min_str) min_str.assign(cell);
            if (cell > max_str) max_str.assign(cell);
        }
    }

    std::string finish(const AggSpec& spec) const {
        switch (spec.func) {
            case AggFunc::Count:
                return std::to_string(count);
            case AggFunc::Sum:
                return has_num ? format_number(sum) : "0";
            case AggFunc::Avg:
                return num_count > 0 ? format_number(sum / static_cast<double>(num_count)) : "";
            case AggFunc::Min:
                if (has_num && num_count == count) return format_number(min_num);
                return has_str ? min_str : "";
            case AggFunc::Max:
                if (has_num && num_count == count) return format_number(max_num);
                return has_str ? max_str : "";
        }
        return "";
    }
};

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out.append("\\\""); break;
            case '\\': out.append("\\\\"); break;
            case '\b': out.append("\\b"); break;
            case '\f': out.append("\\f"); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            case '\t': out.append("\\t"); break;
            default:
                if (c < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out.append("\\u00");
                    out.push_back(kHex[(c >> 4) & 0x0f]);
                    out.push_back(kHex[c & 0x0f]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string markdown_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '|') out.append("\\|");
        else if (c == '\n') out.append(" ");
        else if (c == '\r') continue;
        else out.push_back(c);
    }
    return out;
}

std::string make_group_key(const std::vector<std::string>& row, const std::vector<std::size_t>& idxs) {
    // Length-prefix each component to prevent delimiter collisions across columns
    std::string key;
    for (std::size_t idx : idxs) {
        std::string_view v = idx < row.size() ? std::string_view(row[idx]) : std::string_view{};
        key.append(std::to_string(v.size()));
        key.push_back(':');
        key.append(v);
        key.push_back(';');
    }
    return key;
}

}  // namespace

FilterExpr::FilterExpr(std::string_view expression) {
    ExprParser parser(expression);
    root_ = parser.parse();
}

FilterExpr::~FilterExpr() = default;
FilterExpr::FilterExpr(FilterExpr&&) noexcept = default;
FilterExpr& FilterExpr::operator=(FilterExpr&&) noexcept = default;

bool FilterExpr::evaluate(const std::vector<std::string>& headers,
                          const std::vector<std::string>& row) const {
    return root_->eval(headers, row);
}

AggSpec parse_agg_spec(std::string_view text) {
    text = trim_sv(text);
    AggSpec spec;

    std::size_t paren_open = text.find('(');
    std::size_t paren_close = text.find(')');
    if (paren_open == std::string_view::npos || paren_close == std::string_view::npos ||
        paren_close <= paren_open) {
        throw std::runtime_error("invalid aggregation expression: " + std::string(text));
    }

    std::string fn = to_lower(trim_sv(text.substr(0, paren_open)));
    if (fn == "count") spec.func = AggFunc::Count;
    else if (fn == "sum") spec.func = AggFunc::Sum;
    else if (fn == "avg") spec.func = AggFunc::Avg;
    else if (fn == "min") spec.func = AggFunc::Min;
    else if (fn == "max") spec.func = AggFunc::Max;
    else throw std::runtime_error("unknown aggregate function: " + fn);

    std::string_view arg = trim_sv(text.substr(paren_open + 1, paren_close - paren_open - 1));
    if (arg == "*") {
        if (spec.func != AggFunc::Count) {
            throw std::runtime_error("wildcard '*' is only valid with COUNT");
        }
        spec.wildcard = true;
    } else if (arg.empty()) {
        throw std::runtime_error("empty column name in aggregation: " + std::string(text));
    } else {
        spec.column.assign(arg);
    }

    std::string_view rest = trim_sv(text.substr(paren_close + 1));
    if (!rest.empty()) {
        if (rest.size() > 3 && to_lower(rest.substr(0, 3)) == "as ") {
            spec.alias.assign(trim_sv(rest.substr(3)));
        } else {
            throw std::runtime_error("unexpected trailing text in aggregation: " + std::string(text));
        }
    } else {
        spec.alias = fn + "(" + std::string(arg) + ")";
    }
    return spec;
}

SortKey parse_sort_key(std::string_view text) {
    text = trim_sv(text);
    SortKey key;
    std::size_t colon = text.rfind(':');
    if (colon != std::string_view::npos) {
        key.column.assign(trim_sv(text.substr(0, colon)));
        std::string dir = to_lower(trim_sv(text.substr(colon + 1)));
        if (dir == "desc") key.descending = true;
        else if (dir == "asc") key.descending = false;
        else throw std::runtime_error("invalid sort direction: " + dir);
    } else {
        key.column.assign(text);
    }
    if (key.column.empty()) {
        throw std::runtime_error("empty sort column");
    }
    return key;
}

OutputFormat parse_output_format(std::string_view text) {
    std::string f = to_lower(trim_sv(text));
    if (f == "table") return OutputFormat::Table;
    if (f == "csv") return OutputFormat::Csv;
    if (f == "markdown" || f == "md") return OutputFormat::Markdown;
    if (f == "jsonl" || f == "ndjson") return OutputFormat::Jsonl;
    throw std::runtime_error("unsupported output format: " + std::string(text));
}

JoinType parse_join_type(std::string_view text) {
    std::string t = to_lower(trim_sv(text));
    if (t == "inner") return JoinType::Inner;
    if (t == "left") return JoinType::Left;
    throw std::runtime_error("unsupported join type: " + std::string(text));
}

CsvTable hash_join(const CsvTable& left, const CsvTable& right, const JoinSpec& spec) {
    const std::size_t lkey = find_column(left.headers, spec.left_key);
    const std::size_t rkey = find_column(right.headers, spec.right_key);

    CsvTable result;
    result.headers = left.headers;
    std::unordered_map<std::string, bool> left_names;
    for (const auto& h : left.headers) {
        left_names[h] = true;
    }
    std::vector<std::size_t> right_keep;
    for (std::size_t i = 0; i < right.headers.size(); ++i) {
        if (i == rkey && spec.left_key == spec.right_key) {
            continue;
        }
        right_keep.push_back(i);
        const std::string& rh = right.headers[i];
        result.headers.push_back(left_names.contains(rh) ? spec.right_prefix + rh : rh);
    }

    std::unordered_map<std::string, std::vector<std::size_t>> index;
    index.reserve(right.rows.size() * 2 + 1);
    for (std::size_t r = 0; r < right.rows.size(); ++r) {
        const auto& row = right.rows[r];
        std::string k = rkey < row.size() ? row[rkey] : std::string{};
        index[k].push_back(r);
    }

    for (const auto& lrow : left.rows) {
        std::string k = lkey < lrow.size() ? lrow[lkey] : std::string{};
        auto it = index.find(k);
        if (it == index.end()) {
            if (spec.type == JoinType::Left) {
                std::vector<std::string> out = lrow;
                out.resize(left.headers.size());
                out.resize(left.headers.size() + right_keep.size());
                result.rows.push_back(std::move(out));
            }
            continue;
        }
        for (std::size_t ridx : it->second) {
            const auto& rrow = right.rows[ridx];
            std::vector<std::string> out = lrow;
            out.resize(left.headers.size());
            out.reserve(left.headers.size() + right_keep.size());
            for (std::size_t ri : right_keep) {
                out.push_back(ri < rrow.size() ? rrow[ri] : std::string{});
            }
            result.rows.push_back(std::move(out));
        }
    }
    return result;
}

CsvTable run_query(const CsvTable& input, const QueryPlan& plan) {
    CsvTable working;
    working.headers = input.headers;

    if (!plan.where_expr.empty()) {
        FilterExpr expr(plan.where_expr);
        for (const auto& row : input.rows) {
            if (expr.evaluate(input.headers, row)) {
                working.rows.push_back(row);
            }
        }
    } else {
        working.rows = input.rows;
    }

    CsvTable result;
    if (!plan.group_by.empty() || !plan.aggregations.empty()) {
        std::vector<std::size_t> group_idxs;
        group_idxs.reserve(plan.group_by.size());
        for (const auto& g : plan.group_by) {
            group_idxs.push_back(find_column(working.headers, g));
            result.headers.push_back(g);
        }
        std::vector<std::size_t> agg_idxs;
        agg_idxs.reserve(plan.aggregations.size());
        for (const auto& a : plan.aggregations) {
            agg_idxs.push_back(a.wildcard ? 0 : find_column(working.headers, a.column));
            result.headers.push_back(a.alias);
        }

        struct GroupBucket {
            std::vector<std::string> keys;
            std::vector<AggState> aggs;
        };
        std::vector<GroupBucket> buckets;
        std::unordered_map<std::string, std::size_t> map;

        if (group_idxs.empty()) {
            GroupBucket b;
            b.aggs.resize(plan.aggregations.size());
            for (const auto& row : working.rows) {
                for (std::size_t i = 0; i < plan.aggregations.size(); ++i) {
                    b.aggs[i].add(plan.aggregations[i], row, agg_idxs[i]);
                }
            }
            buckets.push_back(std::move(b));
        } else {
            for (const auto& row : working.rows) {
                std::string k = make_group_key(row, group_idxs);
                auto it = map.find(k);
                std::size_t bi = 0;
                if (it == map.end()) {
                    bi = buckets.size();
                    map.emplace(std::move(k), bi);
                    GroupBucket b;
                    b.keys.reserve(group_idxs.size());
                    for (std::size_t gi : group_idxs) {
                        b.keys.push_back(gi < row.size() ? row[gi] : std::string{});
                    }
                    b.aggs.resize(plan.aggregations.size());
                    buckets.push_back(std::move(b));
                } else {
                    bi = it->second;
                }
                for (std::size_t i = 0; i < plan.aggregations.size(); ++i) {
                    buckets[bi].aggs[i].add(plan.aggregations[i], row, agg_idxs[i]);
                }
            }
        }

        result.rows.reserve(buckets.size());
        for (const auto& b : buckets) {
            std::vector<std::string> row = b.keys;
            row.reserve(b.keys.size() + b.aggs.size());
            for (std::size_t i = 0; i < plan.aggregations.size(); ++i) {
                row.push_back(b.aggs[i].finish(plan.aggregations[i]));
            }
            result.rows.push_back(std::move(row));
        }
    } else if (!plan.select_columns.empty()) {
        std::vector<std::size_t> idxs;
        idxs.reserve(plan.select_columns.size());
        for (const auto& c : plan.select_columns) {
            idxs.push_back(find_column(working.headers, c));
            result.headers.push_back(c);
        }
        result.rows.reserve(working.rows.size());
        for (const auto& row : working.rows) {
            std::vector<std::string> out;
            out.reserve(idxs.size());
            for (std::size_t i : idxs) {
                out.push_back(i < row.size() ? row[i] : std::string{});
            }
            result.rows.push_back(std::move(out));
        }
    } else {
        result = std::move(working);
    }

    if (!plan.sort_keys.empty()) {
        std::vector<std::pair<std::size_t, bool>> keys;
        keys.reserve(plan.sort_keys.size());
        for (const auto& sk : plan.sort_keys) {
            keys.emplace_back(find_column(result.headers, sk.column), sk.descending);
        }
        std::stable_sort(result.rows.begin(), result.rows.end(),
                         [&keys](const auto& a, const auto& b) {
                             for (const auto& [idx, desc] : keys) {
                                 std::string_view va = idx < a.size() ? a[idx] : std::string_view{};
                                 std::string_view vb = idx < b.size() ? b[idx] : std::string_view{};
                                 bool ea = va.empty();
                                 bool eb = vb.empty();
                                 if (ea != eb) {
                                     return !ea;
                                 }
                                 int c = compare_cells(va, vb);
                                 if (c != 0) {
                                     return desc ? (c > 0) : (c < 0);
                                 }
                             }
                             return false;
                         });
    }

    if (plan.limit.has_value() && *plan.limit < result.rows.size()) {
        result.rows.resize(*plan.limit);
    }
    return result;
}

void write_table(std::ostream& out, const CsvTable& table, OutputFormat format, char delimiter) {
    if (format == OutputFormat::Csv) {
        write_csv_row(out, table.headers, delimiter);
        for (const auto& row : table.rows) {
            write_csv_row(out, row, delimiter);
        }
        return;
    }

    if (format == OutputFormat::Jsonl) {
        for (const auto& row : table.rows) {
            out.put('{');
            for (std::size_t i = 0; i < table.headers.size(); ++i) {
                if (i > 0) out.put(',');
                out << json_escape(table.headers[i]) << ':';
                std::string_view v = i < row.size() ? std::string_view(row[i]) : std::string_view{};
                std::int64_t iv = 0;
                double dv = 0.0;
                bool bv = false;
                if (is_null_token(v)) {
                    out << "null";
                } else if (try_parse_int64(v, iv) && !(v.size() > 1 && v[0] == '0')) {
                    out << iv;
                } else if (try_parse_double(v, dv) && !(v.size() > 1 && v[0] == '0' && v[1] != '.')) {
                    out << v;
                } else if (try_parse_bool(v, bv) && (to_lower(v) == "true" || to_lower(v) == "false")) {
                    out << (bv ? "true" : "false");
                } else {
                    out << json_escape(v);
                }
            }
            out << "}\n";
        }
        return;
    }

    if (format == OutputFormat::Markdown) {
        out << '|';
        for (const auto& h : table.headers) {
            out << ' ' << markdown_escape(h) << " |";
        }
        out << "\n|";
        for (std::size_t i = 0; i < table.headers.size(); ++i) {
            out << " --- |";
        }
        out << '\n';
        for (const auto& row : table.rows) {
            out << '|';
            for (std::size_t i = 0; i < table.headers.size(); ++i) {
                std::string_view v = i < row.size() ? std::string_view(row[i]) : std::string_view{};
                out << ' ' << markdown_escape(v) << " |";
            }
            out << '\n';
        }
        return;
    }

    std::vector<std::size_t> widths(table.headers.size(), 0);
    for (std::size_t i = 0; i < table.headers.size(); ++i) {
        widths[i] = table.headers[i].size();
    }
    for (const auto& row : table.rows) {
        for (std::size_t i = 0; i < widths.size(); ++i) {
            std::size_t len = i < row.size() ? row[i].size() : 0;
            widths[i] = std::max(widths[i], len);
        }
    }

    auto print_sep = [&]() {
        out.put('+');
        for (std::size_t w : widths) {
            out << std::string(w + 2, '-') << '+';
        }
        out.put('\n');
    };

    print_sep();
    out.put('|');
    for (std::size_t i = 0; i < table.headers.size(); ++i) {
        out << ' ' << std::left << std::setw(static_cast<int>(widths[i])) << table.headers[i] << " |";
    }
    out.put('\n');
    print_sep();
    for (const auto& row : table.rows) {
        out.put('|');
        for (std::size_t i = 0; i < widths.size(); ++i) {
            std::string_view v = i < row.size() ? std::string_view(row[i]) : std::string_view{};
            out << ' ' << std::left << std::setw(static_cast<int>(widths[i])) << v << " |";
        }
        out.put('\n');
    }
    print_sep();
}

}  // namespace csvduck
