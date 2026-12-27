#pragma once

#include "csvduck/parser.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace csvduck {

enum class OutputFormat {
    Table,
    Csv,
    Markdown,
    Jsonl,
};

enum class JoinType {
    Inner,
    Left,
};

enum class AggFunc {
    Count,
    Sum,
    Avg,
    Min,
    Max,
};

struct AggSpec {
    AggFunc func = AggFunc::Count;
    std::string column;
    std::string alias;
    bool wildcard = false;
};

struct SortKey {
    std::string column;
    bool descending = false;
};

struct JoinSpec {
    JoinType type = JoinType::Inner;
    std::string left_key;
    std::string right_key;
    std::string right_prefix = "right.";
};

struct QueryPlan {
    std::vector<std::string> select_columns;
    std::string where_expr;
    std::vector<std::string> group_by;
    std::vector<AggSpec> aggregations;
    std::vector<SortKey> sort_keys;
    std::optional<std::size_t> limit;
};

struct ExprNode;

class FilterExpr {
public:
    explicit FilterExpr(std::string_view expression);
    ~FilterExpr();
    FilterExpr(FilterExpr&&) noexcept;
    FilterExpr& operator=(FilterExpr&&) noexcept;
    FilterExpr(const FilterExpr&) = delete;
    FilterExpr& operator=(const FilterExpr&) = delete;

    bool evaluate(const std::vector<std::string>& headers, const std::vector<std::string>& row) const;

private:
    std::unique_ptr<ExprNode> root_;
};

CsvTable hash_join(const CsvTable& left, const CsvTable& right, const JoinSpec& spec);
CsvTable run_query(const CsvTable& input, const QueryPlan& plan);
AggSpec parse_agg_spec(std::string_view text);
SortKey parse_sort_key(std::string_view text);
OutputFormat parse_output_format(std::string_view text);
JoinType parse_join_type(std::string_view text);
void write_table(std::ostream& out, const CsvTable& table, OutputFormat format, char delimiter = ',');

}  // namespace csvduck
