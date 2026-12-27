#include "csvduck/parser.hpp"
#include "csvduck/profiler.hpp"
#include "csvduck/query.hpp"

#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::vector<std::string> split_csv_arg(const std::string& arg) {
    std::vector<std::string> out;
    std::string cur;
    int depth = 0;
    for (char c : arg) {
        if (c == '(') ++depth;
        else if (c == ')' && depth > 0) --depth;
        if (c == ',' && depth == 0) {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

char parse_delimiter(const std::string& s) {
    if (s == "\\t" || s == "tab") return '\t';
    if (s.size() != 1) {
        throw std::runtime_error("delimiter must be a single character or '\\t'");
    }
    return s[0];
}

void print_usage(std::ostream& out) {
    out << "usage: csv-duck <file.csv> [options]\n"
        << "options:\n"
        << "  --profile                 infer column types, nulls and cardinality\n"
        << "  --delimiter <char>        field delimiter (default ',', supports '\\t')\n"
        << "  --no-header               treat first row as data\n"
        << "  --select <cols>           comma-separated columns\n"
        << "  --where <expr>            filter (=, !=, <, <=, >, >=, ~, AND, OR)\n"
        << "  --group-by <cols>         comma-separated group columns\n"
        << "  --agg <exprs>             COUNT(*),SUM(c),AVG(c),MIN(c),MAX(c)\n"
        << "  --sort <keys>             col[:asc|desc],...\n"
        << "  --limit <n>               max output rows\n"
        << "  --join <file.csv>         hash join with second CSV\n"
        << "  --on <left=right|col>     join key columns\n"
        << "  --join-type <inner|left>  join mode (default inner)\n"
        << "  --format <fmt>            table|csv|markdown|jsonl (default table)\n"
        << "  --help                    show this help\n";
}

csvduck::CsvTable profile_to_table(const std::vector<csvduck::ColumnProfile>& profiles) {
    csvduck::CsvTable t;
    t.headers = {"column", "type", "rows", "nulls", "distinct~", "min", "max", "mean"};
    auto fmt = [](double v) {
        std::ostringstream oss;
        oss << std::setprecision(6) << std::defaultfloat << v;
        return oss.str();
    };
    for (const auto& p : profiles) {
        t.rows.push_back({
            p.name,
            std::string(csvduck::type_name(p.inferred_type)),
            std::to_string(p.total_rows),
            std::to_string(p.null_count),
            std::to_string(p.approx_distinct),
            p.has_numeric ? fmt(p.min_num) : p.min_str,
            p.has_numeric ? fmt(p.max_num) : p.max_str,
            p.has_numeric ? fmt(p.mean_num) : "",
        });
    }
    return t;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        std::string input_path;
        std::string join_path;
        std::string on_expr;
        csvduck::ParseOptions opts;
        csvduck::QueryPlan plan;
        csvduck::JoinType join_type = csvduck::JoinType::Inner;
        csvduck::OutputFormat format = csvduck::OutputFormat::Table;
        bool do_profile = false;

        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto require_val = [&](const char* flag) -> std::string {
                if (i + 1 >= argc) {
                    throw std::runtime_error(std::string("missing value for ") + flag);
                }
                return argv[++i];
            };

            if (arg == "--help" || arg == "-h") {
                print_usage(std::cout);
                return 0;
            } else if (arg == "--profile") {
                do_profile = true;
            } else if (arg == "--no-header") {
                opts.has_header = false;
            } else if (arg == "--delimiter" || arg == "-d") {
                opts.delimiter = parse_delimiter(require_val("--delimiter"));
            } else if (arg == "--select") {
                plan.select_columns = split_csv_arg(require_val("--select"));
            } else if (arg == "--where") {
                plan.where_expr = require_val("--where");
            } else if (arg == "--group-by") {
                plan.group_by = split_csv_arg(require_val("--group-by"));
            } else if (arg == "--agg") {
                for (const auto& item : split_csv_arg(require_val("--agg"))) {
                    plan.aggregations.push_back(csvduck::parse_agg_spec(item));
                }
            } else if (arg == "--sort") {
                for (const auto& item : split_csv_arg(require_val("--sort"))) {
                    plan.sort_keys.push_back(csvduck::parse_sort_key(item));
                }
            } else if (arg == "--limit") {
                std::string val = require_val("--limit");
                std::size_t pos = 0;
                long long n = std::stoll(val, &pos);
                if (pos != val.size() || n < 0) {
                    throw std::runtime_error("invalid limit: " + val);
                }
                plan.limit = static_cast<std::size_t>(n);
            } else if (arg == "--join") {
                join_path = require_val("--join");
            } else if (arg == "--on") {
                on_expr = require_val("--on");
            } else if (arg == "--join-type") {
                join_type = csvduck::parse_join_type(require_val("--join-type"));
            } else if (arg == "--format") {
                format = csvduck::parse_output_format(require_val("--format"));
            } else if (!arg.empty() && arg[0] == '-') {
                throw std::runtime_error("unknown option: " + arg);
            } else if (input_path.empty()) {
                input_path = arg;
            } else {
                throw std::runtime_error("unexpected positional argument: " + arg);
            }
        }

        if (input_path.empty()) {
            print_usage(std::cerr);
            return 2;
        }

        std::ifstream in(input_path);
        if (!in) {
            throw std::runtime_error("cannot open file: " + input_path);
        }

        if (do_profile) {
            auto profiles = csvduck::profile_stream(in, opts);
            csvduck::write_table(std::cout, profile_to_table(profiles), format, opts.delimiter);
            return 0;
        }

        csvduck::CsvTable table = csvduck::read_table(in, opts);
        if (!join_path.empty()) {
            if (on_expr.empty()) {
                throw std::runtime_error("--join requires --on");
            }
            std::ifstream jin(join_path);
            if (!jin) {
                throw std::runtime_error("cannot open join file: " + join_path);
            }
            csvduck::CsvTable right = csvduck::read_table(jin, opts);
            csvduck::JoinSpec jspec;
            jspec.type = join_type;
            std::size_t eq = on_expr.find('=');
            if (eq == std::string::npos) {
                jspec.left_key = on_expr;
                jspec.right_key = on_expr;
            } else {
                jspec.left_key = on_expr.substr(0, eq);
                jspec.right_key = on_expr.substr(eq + 1);
            }
            table = csvduck::hash_join(table, right, jspec);
        }

        csvduck::CsvTable out = csvduck::run_query(table, plan);
        csvduck::write_table(std::cout, out, format, opts.delimiter);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "csv-duck: " << e.what() << '\n';
        return 1;
    }
}
