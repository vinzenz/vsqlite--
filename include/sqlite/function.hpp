/*##############################################################################
 VSQLite++ - virtuosic bytes SQLite3 C++ wrapper

 Copyright (c) 2006-2024 Vinzenz Feenstra
                         and contributors
 All rights reserved.

 Redistribution and use in source and binary forms, with or without modification,
 are permitted provided that the following conditions are met:

 * Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
 * Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
 * Neither the name of virtuosic bytes nor the names of its contributors may
   be used to endorse or promote products derived from this software without
   specific prior written permission.

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
 LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 POSSIBILITY OF SUCH DAMAGE.

##############################################################################*/
#ifndef GUARD_SQLITE_FUNCTION_HPP_INCLUDED
#define GUARD_SQLITE_FUNCTION_HPP_INCLUDED

#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <sqlite/database_exception.hpp>
#include <sqlite/detail/conversion.hpp>
#include <sqlite/detail/function_registration.hpp>

#include <sqlite3.h>

/**
 * @file sqlite/function.hpp
 * @brief Utilities for binding C++ callables as SQLite scalar, aggregate, or window functions.
 *
 * This header provides the heavy lifting to translate between `sqlite3_value*` arguments and
 * strongly typed C++ invocables, handling optional/nullable parameters and propagating errors.
 *
 * How C++ arguments and results map to SQL values - NULL handling, empty text and blobs, and
 * numeric casts - follows the one conversion policy documented in docs/conversions.md and
 * implemented in `sqlite/detail/conversion.hpp`. Exceptions thrown by the callable are
 * translated into SQLite errors and never cross the C boundary.
 */
namespace sqlite {
inline namespace v2 {

    /// Options passed alongside a callable when registering it with `sqlite3_create_function_v2`.
    struct function_options {
        int arity               = -1;
        int text_representation = SQLITE_UTF8;
        bool deterministic      = false;
        bool direct_only        = false;
        bool innocuous          = false;
    };

    struct null_type;

    namespace detail {
        template <typename Callable> struct function_holder {
            std::decay_t<Callable> callable;
        };

        template <typename Callable, typename Enable = void> struct callable_traits;

        template <typename R, typename... Args> struct callable_traits<R(Args...), void> {
            using return_type                  = R;
            using arguments_tuple              = std::tuple<Args...>;
            static constexpr std::size_t arity = sizeof...(Args);

            template <std::size_t Index>
            using argument = std::tuple_element_t<Index, arguments_tuple>;
        };

        template <typename R, typename... Args>
        struct callable_traits<R (*)(Args...), void> : callable_traits<R(Args...)> {};

        template <typename R, typename... Args>
        struct callable_traits<R (&)(Args...), void> : callable_traits<R(Args...)> {};

        template <typename Class, typename R, typename... Args>
        struct callable_traits<R (Class::*)(Args...), void> : callable_traits<R(Args...)> {};

        template <typename Class, typename R, typename... Args>
        struct callable_traits<R (Class::*)(Args...) const, void> : callable_traits<R(Args...)> {};

#if defined(__cpp_noexcept_function_type) && __cpp_noexcept_function_type >= 201510
        template <typename Class, typename R, typename... Args>
        struct callable_traits<R (Class::*)(Args...) noexcept, void> : callable_traits<R(Args...)> {
        };

        template <typename Class, typename R, typename... Args>
        struct callable_traits<R (Class::*)(Args...) const noexcept, void>
            : callable_traits<R(Args...)> {};

        template <typename R, typename... Args>
        struct callable_traits<R (*)(Args...) noexcept, void> : callable_traits<R(Args...)> {};

        template <typename R, typename... Args>
        struct callable_traits<R (&)(Args...) noexcept, void> : callable_traits<R(Args...)> {};
#endif

        template <typename Callable>
        struct callable_traits<Callable, std::void_t<decltype(&Callable::operator())>>
            : callable_traits<decltype(&Callable::operator())> {};

        template <typename Callable>
        struct callable_traits<Callable const,
                               std::enable_if_t<!std::is_function_v<Callable>, void>>
            : callable_traits<Callable> {};

        template <typename Callable>
        struct callable_traits<Callable volatile,
                               std::enable_if_t<!std::is_function_v<Callable>, void>>
            : callable_traits<Callable> {};

        template <typename Callable>
        struct callable_traits<Callable const volatile,
                               std::enable_if_t<!std::is_function_v<Callable>, void>>
            : callable_traits<Callable> {};

        template <typename Callable>
        struct callable_traits<
            Callable &,
            std::enable_if_t<!std::is_function_v<std::remove_reference_t<Callable>>, void>>
            : callable_traits<std::remove_reference_t<Callable>> {};

        template <typename Callable>
        struct callable_traits<
            Callable &&,
            std::enable_if_t<!std::is_function_v<std::remove_reference_t<Callable>>, void>>
            : callable_traits<std::remove_reference_t<Callable>> {};

        template <typename T> using decay_t = std::remove_cvref_t<T>;

        template <typename T> struct is_optional : std::false_type {};

        template <typename U> struct is_optional<std::optional<U>> : std::true_type {};

        inline void throw_null_argument_error() {
            throw database_exception(
                "NULL passed to SQL function argument but callable parameter is not nullable.");
        }

        template <typename T, typename Enable = void> struct argument_converter;

        template <typename T>
            requires(std::is_integral_v<decay_t<T>> && !std::is_same_v<decay_t<T>, bool>)
        struct argument_converter<T> {
            static decay_t<T> convert(sqlite3_value *value) {
                conversion::value_adapter adapted{value};
                if (adapted.is_null()) {
                    throw_null_argument_error();
                }
                return conversion::legacy_narrow<decay_t<T>>(adapted.int64_value());
            }
        };

        template <> struct argument_converter<bool> {
            static bool convert(sqlite3_value *value) {
                conversion::value_adapter adapted{value};
                if (adapted.is_null()) {
                    throw_null_argument_error();
                }
                return adapted.int_value() != 0;
            }
        };

        template <typename T>
            requires std::is_floating_point_v<decay_t<T>>
        struct argument_converter<T> {
            static decay_t<T> convert(sqlite3_value *value) {
                conversion::value_adapter adapted{value};
                if (adapted.is_null()) {
                    throw_null_argument_error();
                }
                return static_cast<decay_t<T>>(adapted.double_value());
            }
        };

        template <> struct argument_converter<std::string_view> {
            static std::string_view convert(sqlite3_value *value) {
                conversion::value_adapter adapted{value};
                if (adapted.is_null()) {
                    throw_null_argument_error();
                }
                // SQLite's documented safe order: fetch the pointer first, then the
                // size, so a type conversion cannot invalidate the length.
                auto const *text = adapted.text_value();
                if (!text) {
                    return std::string_view();
                }
                auto const len = adapted.byte_count();
                return std::string_view(text, static_cast<std::size_t>(len));
            }
        };

        template <typename Text>
            requires(!std::is_same_v<decay_t<Text>, std::string_view> &&
                     std::constructible_from<decay_t<Text>, std::string_view>)
        struct argument_converter<Text> {
            static decay_t<Text> convert(sqlite3_value *value) {
                return decay_t<Text>(argument_converter<std::string_view>::convert(value));
            }
        };

        template <> struct argument_converter<std::span<const unsigned char>> {
            static std::span<const unsigned char> convert(sqlite3_value *value) {
                conversion::value_adapter adapted{value};
                if (adapted.is_null()) {
                    throw_null_argument_error();
                }
                auto const *data = adapted.blob_value(); // pointer first, then size
                if (!data) {
                    return {};
                }
                auto const len = adapted.byte_count();
                return std::span<const unsigned char>(data, static_cast<std::size_t>(len));
            }
        };

        template <> struct argument_converter<std::span<const std::byte>> {
            static std::span<const std::byte> convert(sqlite3_value *value) {
                auto bytes = argument_converter<std::span<const unsigned char>>::convert(value);
                auto ptr   = reinterpret_cast<std::byte const *>(bytes.data());
                return std::span<const std::byte>(ptr, bytes.size());
            }
        };

        template <typename Vector>
            requires(std::is_same_v<decay_t<Vector>, std::vector<unsigned char>> ||
                     std::is_same_v<decay_t<Vector>, std::vector<std::byte>>)
        struct argument_converter<Vector> {
            static decay_t<Vector> convert(sqlite3_value *value) {
                auto span = argument_converter<std::conditional_t<
                    std::is_same_v<decay_t<Vector>, std::vector<unsigned char>>,
                    std::span<const unsigned char>, std::span<const std::byte>>>::convert(value);
                return decay_t<Vector>(span.begin(), span.end());
            }
        };

        template <> struct argument_converter<sqlite3_value *> {
            static sqlite3_value *convert(sqlite3_value *value) {
                return value;
            }
        };

        template <> struct argument_converter<sqlite3_value const *> {
            static sqlite3_value const *convert(sqlite3_value *value) {
                return value;
            }
        };

        template <typename T> struct argument_converter<std::optional<T>> {
            static_assert(!is_optional<decay_t<T>>::value,
                          "Nested std::optional values are not supported.");
            static std::optional<T> convert(sqlite3_value *value) {
                conversion::value_adapter adapted{value};
                if (adapted.is_null()) {
                    return std::nullopt;
                }
                return argument_converter<T>::convert(value);
            }
        };

        template <typename T, typename Enable = void> struct result_writer;

        template <> struct result_writer<void> {
            static void apply(sqlite3_context *ctx, void const *) {
                conversion::context_adapter{ctx}.result_null();
            }
        };

        template <> struct result_writer<null_type> {
            static void apply(sqlite3_context *ctx, null_type const &) {
                conversion::context_adapter{ctx}.result_null();
            }
        };

        template <> struct result_writer<std::nullptr_t> {
            static void apply(sqlite3_context *ctx, std::nullptr_t) {
                conversion::context_adapter{ctx}.result_null();
            }
        };

        template <typename T>
            requires(std::is_integral_v<decay_t<T>> && !std::is_same_v<decay_t<T>, bool>)
        struct result_writer<T> {
            static void apply(sqlite3_context *ctx, T value) {
                conversion::context_adapter{ctx}.result_int64(static_cast<std::int64_t>(value));
            }
        };

        template <> struct result_writer<bool> {
            static void apply(sqlite3_context *ctx, bool value) {
                conversion::context_adapter{ctx}.result_int(value ? 1 : 0);
            }
        };

        template <typename T>
            requires std::is_floating_point_v<decay_t<T>>
        struct result_writer<T> {
            static void apply(sqlite3_context *ctx, T value) {
                conversion::context_adapter{ctx}.result_double(static_cast<double>(value));
            }
        };

        template <> struct result_writer<std::string_view> {
            static void apply(sqlite3_context *ctx, std::string_view value) {
                conversion::context_adapter{ctx}.result_text(value);
            }
        };

        template <typename Text>
            requires(!std::is_same_v<decay_t<Text>, std::string_view> &&
                     std::constructible_from<std::string_view, decay_t<Text>>)
        struct result_writer<Text> {
            static void apply(sqlite3_context *ctx, Text const &value) {
                conversion::context_adapter{ctx}.result_text(std::string_view(value));
            }
        };

        template <> struct result_writer<std::span<const unsigned char>> {
            static void apply(sqlite3_context *ctx, std::span<const unsigned char> value) {
                conversion::context_adapter{ctx}.result_blob(value.data(), value.size());
            }
        };

        template <> struct result_writer<std::span<const std::byte>> {
            static void apply(sqlite3_context *ctx, std::span<const std::byte> value) {
                conversion::context_adapter{ctx}.result_blob(value.data(), value.size());
            }
        };

        template <typename Vector>
            requires(std::is_same_v<decay_t<Vector>, std::vector<unsigned char>> ||
                     std::is_same_v<decay_t<Vector>, std::vector<std::byte>>)
        struct result_writer<Vector> {
            static void apply(sqlite3_context *ctx, Vector const &value) {
                conversion::context_adapter{ctx}.result_blob(value.data(), value.size());
            }
        };

        template <typename T> struct result_writer<std::optional<T>> {
            static void apply(sqlite3_context *ctx, std::optional<T> const &value) {
                if (!value) {
                    conversion::context_adapter{ctx}.result_null();
                    return;
                }
                result_writer<T>::apply(ctx, *value);
            }
        };

        template <typename Callable, std::size_t... Index>
        decltype(auto) invoke_with_arguments(function_holder<Callable> &holder,
                                             sqlite3_value **argv, std::index_sequence<Index...>) {
            using traits = callable_traits<Callable>;
            if constexpr (sizeof...(Index) == 0) {
                return std::invoke(holder.callable);
            } else {
                return std::invoke(
                    holder.callable,
                    argument_converter<decay_t<typename traits::template argument<Index>>>::convert(
                        argv[Index])...);
            }
        }

        template <typename Callable> void destroy_holder(void *data) {
            delete static_cast<function_holder<Callable> *>(data);
        }

        template <typename Callable>
        void function_entry(sqlite3_context *ctx, int argc, sqlite3_value **argv) {
            using traits = callable_traits<Callable>;
            auto *holder = static_cast<function_holder<Callable> *>(sqlite3_user_data(ctx));
            if (!holder) {
                sqlite3_result_error(ctx, "SQL function metadata missing.", -1);
                return;
            }
            if (argc != static_cast<int>(traits::arity)) {
                sqlite3_result_error(ctx, "Unexpected number of arguments for SQL function.", -1);
                return;
            }
            try {
                if constexpr (std::is_void_v<typename traits::return_type>) {
                    invoke_with_arguments<Callable>(*holder, argv,
                                                    std::make_index_sequence<traits::arity>{});
                    sqlite3_result_null(ctx);
                } else {
                    auto result = invoke_with_arguments<Callable>(
                        *holder, argv, std::make_index_sequence<traits::arity>{});
                    result_writer<typename traits::return_type>::apply(ctx, result);
                }
            } catch (database_exception const &ex) {
                sqlite3_result_error(ctx, ex.what(), -1);
            } catch (std::exception const &ex) {
                sqlite3_result_error(ctx, ex.what(), -1);
            } catch (...) {
                sqlite3_result_error(ctx, "Unhandled exception in SQL function.", -1);
            }
        }

        inline int compose_text_rep(function_options const &options) {
            int rep = options.text_representation;
#ifdef SQLITE_DETERMINISTIC
            if (options.deterministic) {
                rep |= SQLITE_DETERMINISTIC;
            }
#endif
#ifdef SQLITE_DIRECTONLY
            if (options.direct_only) {
                rep |= SQLITE_DIRECTONLY;
            }
#endif
#ifdef SQLITE_INNOCUOUS
            if (options.innocuous) {
                rep |= SQLITE_INNOCUOUS;
            }
#endif
            return rep;
        }
    } // namespace detail

    template <typename Callable>
    void create_function(connection &con, std::string_view name, Callable &&callable,
                         function_options options = {}) {
        using callable_t = std::decay_t<Callable>;
        using traits     = detail::callable_traits<callable_t>;
        static_assert(traits::arity <= static_cast<std::size_t>(std::numeric_limits<int>::max()),
                      "SQL functions cannot expose more than INT_MAX parameters.");

        constexpr auto max_arity = static_cast<int>(traits::arity);
        int arity                = options.arity;
        if (arity < 0) {
            arity = max_arity;
        }
        if (arity != max_arity) {
            throw database_exception("Explicit arity override does not match callable signature.");
        }

        auto holder =
            std::make_unique<detail::function_holder<callable_t>>(std::forward<Callable>(callable));

        auto text_rep = detail::compose_text_rep(options);

        // Hand the callback to the registration helper as an owned token: once the request
        // reaches SQLite, its xDestroy callback runs on failed registration, on replacement,
        // and on connection close alike. On earlier failures the token cleans up instead.
        detail::register_scalar_function(
            con, name, arity, text_rep,
            detail::function_user_data(holder.release(), &detail::destroy_holder<callable_t>),
            &detail::function_entry<callable_t>);
    }

} // namespace v2
} // namespace sqlite

#endif // GUARD_SQLITE_FUNCTION_HPP_INCLUDED
