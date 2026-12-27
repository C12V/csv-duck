#include "csvduck/parser.hpp"

#include <stdexcept>

namespace csvduck {

CsvReader::CsvReader(std::istream& input, ParseOptions options)
    : input_(input), options_(options) {
    if (options_.has_header) {
        read_record(header_);
    }
}

int CsvReader::get_char() {
    int ch = input_.get();
    if (ch == std::char_traits<char>::eof()) {
        eof_ = true;
        return -1;
    }
    if (ch == '\r') {
        if (input_.peek() == '\n') {
            input_.get();
        }
        ++line_;
        return '\n';
    }
    if (ch == '\n') {
        ++line_;
    }
    return ch;
}

int CsvReader::peek_char() {
    int ch = input_.peek();
    if (ch == std::char_traits<char>::eof()) {
        return -1;
    }
    return ch;
}

bool CsvReader::read_record(std::vector<std::string>& row) {
    row.clear();
    if (eof_) {
        return false;
    }

    int ch = peek_char();
    while (ch == '\r' || ch == '\n') {
        get_char();
        ch = peek_char();
    }
    if (ch == -1) {
        eof_ = true;
        return false;
    }

    std::string field;
    bool in_quotes = false;
    bool field_quoted = false;
    bool expect_field = true;

    while (true) {
        int c = input_.get();
        if (c == std::char_traits<char>::eof()) {
            eof_ = true;
            if (in_quotes) {
                throw std::runtime_error("unterminated quoted field at line " + std::to_string(line_));
            }
            if (expect_field || !row.empty() || !field.empty()) {
                row.push_back(std::move(field));
            }
            return !row.empty();
        }

        if (in_quotes) {
            if (c == '"') {
                if (input_.peek() == '"') {
                    input_.get();
                    field.push_back('"');
                } else {
                    in_quotes = false;
                }
            } else if (c == '\r') {
                if (input_.peek() == '\n') {
                    input_.get();
                    field.append("\r\n");
                } else {
                    field.push_back('\r');
                }
                ++line_;
            } else if (c == '\n') {
                field.push_back('\n');
                ++line_;
            } else {
                field.push_back(static_cast<char>(c));
            }
            continue;
        }

        if (c == '"') {
            if (!field.empty() || field_quoted) {
                throw std::runtime_error("unexpected quote inside unquoted field at line " + std::to_string(line_));
            }
            in_quotes = true;
            field_quoted = true;
            expect_field = true;
        } else if (c == options_.delimiter) {
            row.push_back(std::move(field));
            field.clear();
            field_quoted = false;
            expect_field = true;
        } else if (c == '\r' || c == '\n') {
            if (c == '\r' && input_.peek() == '\n') {
                input_.get();
            }
            ++line_;
            row.push_back(std::move(field));
            return true;
        } else {
            field.push_back(static_cast<char>(c));
            expect_field = true;
        }
    }
}

bool CsvReader::next(std::vector<std::string>& row) {
    return read_record(row);
}

CsvTable read_table(std::istream& input, ParseOptions options) {
    CsvTable table;
    CsvReader reader(input, options);
    table.headers = reader.header();

    std::vector<std::string> row;
    while (reader.next(row)) {
        if (!options.has_header && table.headers.empty()) {
            for (std::size_t i = 0; i < row.size(); ++i) {
                table.headers.push_back("col_" + std::to_string(i));
            }
        }
        while (row.size() > table.headers.size()) {
            table.headers.push_back("col_" + std::to_string(table.headers.size()));
        }
        if (row.size() < table.headers.size()) {
            row.resize(table.headers.size());
        }
        table.rows.push_back(std::move(row));
    }
    return table;
}

void write_csv_row(std::ostream& output, const std::vector<std::string>& row, char delimiter) {
    for (std::size_t i = 0; i < row.size(); ++i) {
        if (i > 0) {
            output.put(delimiter);
        }
        const std::string& field = row[i];
        bool needs_quote = false;
        for (char c : field) {
            if (c == delimiter || c == '"' || c == '\n' || c == '\r') {
                needs_quote = true;
                break;
            }
        }
        if (!needs_quote) {
            output << field;
            continue;
        }
        output.put('"');
        for (char c : field) {
            if (c == '"') {
                output.put('"');
            }
            output.put(c);
        }
        output.put('"');
    }
    output.put('\n');
}

}  // namespace csvduck
