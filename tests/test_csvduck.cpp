#include "csvduck/hll.hpp"
#include "csvduck/parser.hpp"
#include "csvduck/profiler.hpp"
#include "csvduck/query.hpp"

#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void require(bool cond, const char* expr, int line) {
    if (!cond) {
        throw std::runtime_error(std::string("line ") + std::to_string(line) + ": failed " + expr);
    }
}

#define CHECK(expr) require((expr), #expr, __LINE__)

void run_test(const char* name, const std::function<void()>& fn) {
    try {
        fn();
        std::cout << "[PASS] " << name << '\n';
        ++g_passed;
    } catch (const std::exception& e) {
        std::cout << "[FAIL] " << name << ": " << e.what() << '\n';
        ++g_failed;
    }
}

void test_rfc4180_quoted_and_escaped() {
    std::istringstream in("id,name,note\r\n1,\"Silva, Ana\",\"line1\r\nline2\"\r\n2,\"O\"\"Brien\",\"a, \"\"b\"\", c\"\r\n");
    auto t = csvduck::read_table(in);
    CHECK(t.headers.size() == 3);
    CHECK(t.rows.size() == 2);
    CHECK(t.rows[0][1] == "Silva, Ana");
    CHECK(t.rows[0][2] == "line1\r\nline2");
    CHECK(t.rows[1][1] == "O\"Brien");
    CHECK(t.rows[1][2] == "a, \"b\", c");
}

void test_custom_delimiter_and_missing_cols() {
    std::istringstream in("a;b;c\n1;2\n4;5;6\n7;;\n");
    csvduck::ParseOptions opts;
    opts.delimiter = ';';
    auto t = csvduck::read_table(in, opts);
    CHECK(t.rows.size() == 3);
    CHECK(t.rows[0].size() == 3);
    CHECK(t.rows[0][2].empty());
    CHECK(t.rows[1][2] == "6");
    CHECK(t.rows[2][1].empty());
    CHECK(t.rows[2][2].empty());
}

void test_unterminated_quote_throws() {
    std::istringstream in("a,b\n1,\"open");
    bool threw = false;
    try {
        (void)csvduck::read_table(in);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

void test_streaming_reader_no_header() {
    std::istringstream in("10,foo\n20,bar\n");
    csvduck::ParseOptions opts;
    opts.has_header = false;
    csvduck::CsvReader reader(in, opts);
    std::vector<std::string> row;
    CHECK(reader.next(row) && row[0] == "10" && row[1] == "foo");
    CHECK(reader.next(row) && row[0] == "20" && row[1] == "bar");
    CHECK(!reader.next(row));
}

void test_csv_roundtrip_writer() {
    std::ostringstream oss;
    std::vector<std::string> row = {"plain", "has,comma", "has\"quote", "multi\nline"};
    csvduck::write_csv_row(oss, row);
    std::istringstream in(oss.str());
    csvduck::ParseOptions opts;
    opts.has_header = false;
    auto t = csvduck::read_table(in, opts);
    CHECK(t.rows.size() == 1);
    CHECK(t.rows[0] == row);
}

void test_type_inference_and_nulls() {
    std::istringstream in(
        "id,score,active,created,note,empty_col\n"
        "1,9.5,true,2026-01-15,alpha,\n"
        "2,NA,false,2026-02-28T10:30:00Z,beta,null\n"
        "3,10,yes,2024-02-29,,N/A\n"
        ",8.5,no,2025-12-31,gamma,none\n");
    auto p = csvduck::profile_stream(in);
    CHECK(p.size() == 6);
    CHECK(p[0].inferred_type == csvduck::ColumnType::Int64 && p[0].null_count == 1);
    CHECK(p[1].inferred_type == csvduck::ColumnType::Double && p[1].null_count == 1);
    CHECK(std::fabs(p[1].mean_num - (28.0 / 3.0)) < 1e-6);
    CHECK(p[2].inferred_type == csvduck::ColumnType::Bool && p[2].null_count == 0);
    CHECK(p[3].inferred_type == csvduck::ColumnType::Date && p[3].null_count == 0);
    CHECK(p[4].inferred_type == csvduck::ColumnType::String && p[4].null_count == 1);
    CHECK(p[5].inferred_type == csvduck::ColumnType::Null && p[5].null_count == 4);
}

void test_invalid_date_falls_back_to_string() {
    std::istringstream in("d\n2025-02-29\n2025-03-01\n");
    auto p = csvduck::profile_stream(in);
    CHECK(p[0].inferred_type == csvduck::ColumnType::String);
}

void test_hll_error_under_4pct_on_50k_keys() {
    csvduck::HyperLogLog hll;
    CHECK(hll.register_count() == 4096);
    constexpr std::size_t kTotal = 50000;
    for (std::size_t i = 0; i < kTotal; ++i) {
        hll.add("user_" + std::to_string(i));
    }
    double est = hll.estimate();
    double rel_err = std::fabs(est - static_cast<double>(kTotal)) / static_cast<double>(kTotal);
    CHECK(rel_err < 0.04);
}

void test_hll_duplicates_and_merge() {
    csvduck::HyperLogLog a, b;
    for (std::size_t i = 0; i < 4000; ++i) {
        a.add("k:" + std::to_string(i));
        a.add("k:" + std::to_string(i));
    }
    for (std::size_t i = 2000; i < 6000; ++i) {
        b.add("k:" + std::to_string(i));
    }
    a.merge(b);
    double rel_err = std::fabs(a.estimate() - 6000.0) / 6000.0;
    CHECK(rel_err < 0.05);
}

void test_where_compound_and_precedence() {
    std::istringstream in(
        "dept,role,salary\n"
        "eng,dev,100\n"
        "eng,qa,80\n"
        "sales,rep,120\n"
        "ops,sre,95\n");
    auto t = csvduck::read_table(in);
    csvduck::QueryPlan plan;
    plan.where_expr = "(dept = eng AND salary >= 90) OR role = rep";
    auto out = csvduck::run_query(t, plan);
    CHECK(out.rows.size() == 2);
    CHECK(out.rows[0][1] == "dev");
    CHECK(out.rows[1][1] == "rep");
}

void test_where_regex_and_neq() {
    std::istringstream in(
        "host,status\n"
        "api-01,ok\n"
        "api-02,err\n"
        "db-01,ok\n");
    auto t = csvduck::read_table(in);
    csvduck::QueryPlan plan;
    plan.where_expr = "host ~ ^api- AND status != err";
    auto out = csvduck::run_query(t, plan);
    CHECK(out.rows.size() == 1);
    CHECK(out.rows[0][0] == "api-01");
}

void test_group_by_all_aggregations() {
    std::istringstream in(
        "cat,price\n"
        "a,10\n"
        "a,20\n"
        "a,30\n"
        "b,5\n"
        "b,\n"
        "b,15\n");
    auto t = csvduck::read_table(in);
    csvduck::QueryPlan plan;
    plan.group_by = {"cat"};
    plan.aggregations = {
        csvduck::parse_agg_spec("COUNT(*) AS n"),
        csvduck::parse_agg_spec("SUM(price) AS total"),
        csvduck::parse_agg_spec("AVG(price) AS avg_p"),
        csvduck::parse_agg_spec("MIN(price) AS min_p"),
        csvduck::parse_agg_spec("MAX(price) AS max_p"),
    };
    plan.sort_keys = {csvduck::parse_sort_key("cat:asc")};
    auto out = csvduck::run_query(t, plan);
    CHECK(out.rows.size() == 2);
    CHECK(out.rows[0][0] == "a" && out.rows[0][1] == "3" && out.rows[0][2] == "60" &&
          out.rows[0][3] == "20" && out.rows[0][4] == "10" && out.rows[0][5] == "30");
    CHECK(out.rows[1][0] == "b" && out.rows[1][1] == "3" && out.rows[1][2] == "20" &&
          out.rows[1][3] == "10" && out.rows[1][4] == "5" && out.rows[1][5] == "15");
}

void test_sort_numeric_vs_textual_and_limit() {
    std::istringstream in(
        "name,val\n"
        "c,100\n"
        "a,2\n"
        "b,20\n");
    auto t = csvduck::read_table(in);
    csvduck::QueryPlan p1;
    p1.sort_keys = {csvduck::parse_sort_key("val:desc")};
    p1.limit = 2;
    auto o1 = csvduck::run_query(t, p1);
    CHECK(o1.rows.size() == 2);
    CHECK(o1.rows[0][1] == "100");
    CHECK(o1.rows[1][1] == "20");

    csvduck::QueryPlan p2;
    p2.sort_keys = {csvduck::parse_sort_key("name:asc")};
    p2.select_columns = {"name"};
    auto o2 = csvduck::run_query(t, p2);
    CHECK(o2.rows.size() == 3);
    CHECK(o2.rows[0][0] == "a" && o2.rows[1][0] == "b" && o2.rows[2][0] == "c");
}

void test_inner_hash_join() {
    std::istringstream lin("id,name\n1,ana\n2,bruno\n3,caio\n");
    std::istringstream rin("user_id,city\n2,SP\n1,RJ\n2,BH\n");
    auto left = csvduck::read_table(lin);
    auto right = csvduck::read_table(rin);
    csvduck::JoinSpec spec;
    spec.type = csvduck::JoinType::Inner;
    spec.left_key = "id";
    spec.right_key = "user_id";
    auto joined = csvduck::hash_join(left, right, spec);
    CHECK(joined.rows.size() == 3);
    CHECK(joined.headers.size() == 4);
    CHECK(joined.rows[0][1] == "ana" && joined.rows[0][3] == "RJ");
}

void test_left_hash_join_and_collision_prefix() {
    std::istringstream lin("id,name\n1,ana\n2,bruno\n3,caio\n");
    std::istringstream rin("id,name\n1,alpha\n4,delta\n");
    auto left = csvduck::read_table(lin);
    auto right = csvduck::read_table(rin);
    csvduck::JoinSpec spec;
    spec.type = csvduck::JoinType::Left;
    spec.left_key = "id";
    spec.right_key = "id";
    auto joined = csvduck::hash_join(left, right, spec);
    CHECK(joined.rows.size() == 3);
    CHECK(joined.headers[2] == "right.name");
    CHECK(joined.rows[0][2] == "alpha");
    CHECK(joined.rows[1][2].empty());
    CHECK(joined.rows[2][2].empty());
}

void test_output_formats() {
    csvduck::CsvTable t;
    t.headers = {"k", "n", "flag", "note"};
    t.rows = {{"a", "42", "true", "hi \"x\""}, {"b", "", "false", "c|d"}};

    std::ostringstream md, jsonl, tbl;
    csvduck::write_table(md, t, csvduck::OutputFormat::Markdown);
    CHECK(md.str().find("| --- |") != std::string::npos);
    CHECK(md.str().find("c\\|d") != std::string::npos);

    csvduck::write_table(jsonl, t, csvduck::OutputFormat::Jsonl);
    CHECK(jsonl.str().find("\"n\":42") != std::string::npos);
    CHECK(jsonl.str().find("\"flag\":true") != std::string::npos);
    CHECK(jsonl.str().find("\"n\":null") != std::string::npos);
    CHECK(jsonl.str().find("\\\"x\\\"") != std::string::npos);

    csvduck::write_table(tbl, t, csvduck::OutputFormat::Table);
    CHECK(tbl.str().find("+---") != std::string::npos);
}

void test_where_with_commas_in_quoted_fields() {
    std::istringstream in("id,city,amount\n1,\"Rio, RJ\",50\n2,\"Sao Paulo, SP\",150\n");
    auto t = csvduck::read_table(in);
    csvduck::QueryPlan plan;
    plan.where_expr = "city = 'Sao Paulo, SP' AND amount > 100";
    auto out = csvduck::run_query(t, plan);
    CHECK(out.rows.size() == 1 && out.rows[0][0] == "2");
}

}  // namespace

int main() {
    run_test("rfc4180_quoted_and_escaped", test_rfc4180_quoted_and_escaped);
    run_test("custom_delimiter_and_missing_cols", test_custom_delimiter_and_missing_cols);
    run_test("unterminated_quote_throws", test_unterminated_quote_throws);
    run_test("streaming_reader_no_header", test_streaming_reader_no_header);
    run_test("csv_roundtrip_writer", test_csv_roundtrip_writer);
    run_test("type_inference_and_nulls", test_type_inference_and_nulls);
    run_test("invalid_date_falls_back_to_string", test_invalid_date_falls_back_to_string);
    run_test("hll_error_under_4pct_on_50k_keys", test_hll_error_under_4pct_on_50k_keys);
    run_test("hll_duplicates_and_merge", test_hll_duplicates_and_merge);
    run_test("where_compound_and_precedence", test_where_compound_and_precedence);
    run_test("where_regex_and_neq", test_where_regex_and_neq);
    run_test("group_by_all_aggregations", test_group_by_all_aggregations);
    run_test("sort_numeric_vs_textual_and_limit", test_sort_numeric_vs_textual_and_limit);
    run_test("inner_hash_join", test_inner_hash_join);
    run_test("left_hash_join_and_collision_prefix", test_left_hash_join_and_collision_prefix);
    run_test("output_formats", test_output_formats);
    run_test("where_with_commas_in_quoted_fields", test_where_with_commas_in_quoted_fields);

    std::cout << "\nTotal: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed == 0 ? 0 : 1;
}
