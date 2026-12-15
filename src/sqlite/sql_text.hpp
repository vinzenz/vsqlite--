#pragma once

// Internal helpers for inspecting and building SQL text, shared by the translation units of
// the library. Not installed and not part of the public API.

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>

namespace sqlite {
inline namespace v2 {
    namespace detail {
        /// Quotes @p identifier as an SQL identifier ("name"), doubling embedded double
        /// quotes, so names containing spaces, keywords, or quotes can be spliced into SQL
        /// text safely.
        inline std::string quote_identifier(std::string_view identifier) {
            std::string quoted;
            quoted.reserve(identifier.size() + 2);
            quoted.push_back('"');
            for (char c : identifier) {
                if (c == '"') {
                    quoted.push_back('"');
                }
                quoted.push_back(c);
            }
            quoted.push_back('"');
            return quoted;
        }

        /// Returns @p sql without leading whitespace, statement separators (';'), and
        /// comments ("-- ..." up to the end of the line and "/* ... */", where an
        /// unterminated block comment runs to the end, as in SQLite). An empty result
        /// means the text holds no further statement.
        inline std::string_view skip_sql_trivia(std::string_view sql) {
            while (!sql.empty()) {
                unsigned char c = static_cast<unsigned char>(sql.front());
                if (std::isspace(c) || c == ';') {
                    sql.remove_prefix(1);
                } else if (sql.starts_with("--")) {
                    auto eol = sql.find('\n');
                    sql.remove_prefix(eol == std::string_view::npos ? sql.size() : eol + 1);
                } else if (sql.starts_with("/*")) {
                    auto close = sql.find("*/", 2);
                    sql.remove_prefix(close == std::string_view::npos ? sql.size() : close + 2);
                } else {
                    break;
                }
            }
            return sql;
        }

        /// Reports whether the statement at the start of @p sql changes the schema
        /// (ATTACH, DETACH, CREATE, DROP, ALTER), skipping leading comments.
        inline bool is_schema_changing_statement(std::string_view sql) {
            static constexpr std::array<std::string_view, 5> keywords = {"ATTACH", "DETACH",
                                                                         "CREATE", "DROP", "ALTER"};
            sql                                                       = skip_sql_trivia(sql);
            std::size_t length                                        = 0;
            while (length < sql.size() && std::isalpha(static_cast<unsigned char>(sql[length]))) {
                ++length;
            }
            auto token = sql.substr(0, length);
            for (auto keyword : keywords) {
                if (token.size() == keyword.size() &&
                    std::equal(token.begin(), token.end(), keyword.begin(), [](char a, char b) {
                        return std::toupper(static_cast<unsigned char>(a)) == b;
                    })) {
                    return true;
                }
            }
            return false;
        }
    } // namespace detail
} // namespace v2
} // namespace sqlite
