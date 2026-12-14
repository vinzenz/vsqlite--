#pragma once

#include <string>
#include <string_view>

namespace sqlite {
inline namespace v2 {
    namespace detail {
        /// Quotes @p identifier as an SQL identifier ("name"), doubling embedded double
        /// quotes, so names containing spaces, keywords, or quotes can be spliced into SQL
        /// text safely. Internal helper shared by the translation units of the library.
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
    } // namespace detail
} // namespace v2
} // namespace sqlite
