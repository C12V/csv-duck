#pragma once

#include <cstddef>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace csvduck {

struct ParseOptions {
    char delimiter = ',';
    bool has_header = true;
};

class CsvReader {
public:
    explicit CsvReader(std::istream& input, ParseOptions options = {});

    bool next(std::vector<std::string>& row);
    const std::vector<std::string>& header() const noexcept { return header_; }
    std::size_t line_number() const noexcept { return line_; }

private:
    bool read_record(std::vector<std::string>& row);
    int get_char();
    int peek_char();

    std::istream& input_;
    ParseOptions options_;
    std::vector<std::string> header_;
    std::size_t line_ = 1;
    bool eof_ = false;
};

struct CsvTable {
    std::vector<std::string> headers;
    std::vector<std::vector<std::string>> rows;
};

CsvTable read_table(std::istream& input, ParseOptions options = {});
void write_csv_row(std::ostream& output, const std::vector<std::string>& row, char delimiter = ',');

}  // namespace csvduck
