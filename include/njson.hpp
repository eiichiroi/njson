// njson.hpp - a small single-header JSON library built on C++26 static reflection
//
// Copyright (c) 2026 eiichiroi
// SPDX-License-Identifier: MIT
//
//   struct Args { std::string path; std::optional<int> limit; };
//
//   njson::parse(text)          string -> std::expected<Json, ParseError>
//   njson::parse_as<Args>(text) string -> std::expected<Args, ParseError>
//   njson::from_json<Args>(j)   Json   -> std::expected<Args, ParseError>
//   njson::to_json(args)        struct -> Json
//   njson::schema_of<Args>()    type   -> JSON Schema (Json)
//   j.dump(), j.dump(2)         Json   -> string, on one line or indented by 2 spaces
//
// Requires GCC 16 or later with -std=c++26 -freflection
//
// Conventions:
//   - Never throws, except for what the standard library throws itself (such as out of memory).
//   - Strings are UTF-8. Parsing rejects invalid bytes, and dump() writes U+FFFD in place of each one.
//   - NaN and infinity have no JSON form and are written as null.
//   - Duplicate keys all stay in the DOM. Lookup returns the last one (last wins).
#pragma once

#ifndef __cpp_impl_reflection
#error "njson needs C++26 reflection: use GCC 16 or later with -std=c++26 -freflection"
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <initializer_list>
#include <limits>
#include <map>
#include <meta>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace njson {

inline constexpr int max_depth = 64;  // deepest allowed nesting of arrays and objects

// line and column start at 1 (column counts characters, not bytes).
// When mapping to a type fails rather than parsing, there is no position: both are 0
// and message starts with the path instead, as in "user.tags[1]: ...".
struct ParseError {
    std::size_t line = 0;
    std::size_t column = 0;
    std::string message;
};

// ───────────────────────────── DOM ─────────────────────────────

class Json;
using JsonArray = std::vector<Json>;

// Integer types, excluding bool and the character types
template <class T>
concept Integer = std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> && !std::same_as<T, wchar_t> &&
                  !std::same_as<T, char8_t> && !std::same_as<T, char16_t> && !std::same_as<T, char32_t>;

// Object that keeps insertion order. Lookup is a linear search from the back.
class JsonObject {
public:
    using Member = std::pair<std::string, Json>;

    JsonObject() = default;
    JsonObject(std::initializer_list<Member> members);
    explicit JsonObject(std::vector<Member> members);  // keeps duplicate keys, without checking for them

    const Json* find(std::string_view key) const;  // nullptr if missing
    Json* find(std::string_view key);
    void set(std::string key, Json value);  // overwrites, or adds at the end if missing

    std::size_t size() const;
    bool empty() const;
    std::vector<Member>::const_iterator begin() const;
    std::vector<Member>::const_iterator end() const;

    friend bool operator==(const JsonObject& a, const JsonObject& b);

private:
    std::vector<Member> members_;
};

class Json {
public:
    Json() = default;  // null
    Json(const Json&) = default;
    Json(Json&&) = default;
    // By value, so that j["new"] = j["old"] copies the right side before the left side adds a key and moves it
    Json& operator=(Json other) {
        value_ = std::move(other.value_);
        return *this;
    }
    Json(std::nullptr_t) {}
    template <std::same_as<bool> T>  // a template, so that pointers do not convert to bool
    Json(T b) : value_(b) {}
    template <Integer T>
    Json(T n) {
        if (std::in_range<std::int64_t>(n)) value_ = static_cast<std::int64_t>(n);
        else value_ = static_cast<std::uint64_t>(n);
    }
    template <std::floating_point T>
    Json(T n) : value_(static_cast<double>(n)) {}
    Json(const char* s) {  // a null pointer becomes null
        if (s) value_ = std::string(s);
    }
    Json(std::string_view s) : value_(std::string(s)) {}
    Json(std::string s) : value_(std::move(s)) {}
    Json(JsonArray a) : value_(std::move(a)) {}
    Json(JsonObject o) : value_(std::move(o)) {}

    bool is_null() const { return get_if<std::nullptr_t>() != nullptr; }
    bool is_bool() const { return get_if<bool>() != nullptr; }
    bool is_integer() const { return get_if<std::int64_t>() || get_if<std::uint64_t>(); }
    bool is_number() const { return is_integer() || get_if<double>(); }
    bool is_string() const { return get_if<std::string>() != nullptr; }
    bool is_array() const { return get_if<JsonArray>() != nullptr; }
    bool is_object() const { return get_if<JsonObject>() != nullptr; }

    // These return false, 0 or empty on a type mismatch. Use is_* or get_if to tell the difference.
    bool as_bool() const { return value_or_empty<bool>(); }
    std::int64_t as_int() const { return to_integer<std::int64_t>().value_or(0); }
    double as_double() const {
        if (auto* n = get_if<std::int64_t>()) return static_cast<double>(*n);
        if (auto* n = get_if<std::uint64_t>()) return static_cast<double>(*n);
        return value_or_empty<double>();
    }
    const std::string& as_string() const { return value_or_empty<std::string>(); }
    const JsonArray& as_array() const { return value_or_empty<JsonArray>(); }
    const JsonObject& as_object() const { return value_or_empty<JsonObject>(); }

    // On a const Json, a missing key or index or a type mismatch gives a reference to null. Nothing is changed.
    const Json& operator[](std::string_view key) const {
        const Json* found = as_object().find(key);
        return found ? *found : shared_null();
    }
    const Json& operator[](std::size_t index) const {
        const JsonArray& array = as_array();
        return index < array.size() ? array[index] : shared_null();
    }

    // On a non-const Json, a missing key is added with a null value, and a null Json becomes an object first.
    // Arrays never grow. A missing index or a type mismatch gives a temporary null, and writing to it has no effect.
    // Adding a key invalidates references to the other values of that object, as in std::vector.
    Json& operator[](std::string_view key) {
        if (is_null()) value_ = JsonObject();
        auto* object = get_if<JsonObject>();
        if (!object) return ignored();
        if (Json* found = object->find(key)) return *found;
        object->set(std::string(key), Json());
        return *object->find(key);
    }
    Json& operator[](std::size_t index) {
        auto* array = get_if<JsonArray>();
        return array && index < array->size() ? (*array)[index] : ignored();
    }

    // Direct access to the stored value, or nullptr if the type differs. Use the non-const one to modify.
    template <class T>
    const T* get_if() const {
        return std::get_if<T>(&value_);
    }
    template <class T>
    T* get_if() {
        return std::get_if<T>(&value_);
    }

    // Returns the value if it is an integer that fits in T. Integral values written as 3.0 or 1e2 count too.
    template <Integer T>
    std::optional<T> to_integer() const {
        auto fit = [](auto n) { return std::in_range<T>(n) ? std::optional(static_cast<T>(n)) : std::nullopt; };
        if (auto* i = get_if<std::int64_t>()) return fit(*i);
        if (auto* u = get_if<std::uint64_t>()) return fit(*u);
        if (auto* d = get_if<double>(); d && std::trunc(*d) == *d) {
            if (*d >= -0x1p63 && *d < 0x1p63) return fit(static_cast<std::int64_t>(*d));
            if (*d > 0 && *d < 0x1p64) return fit(static_cast<std::uint64_t>(*d));
        }
        return std::nullopt;
    }

    // One line by default. With an indent, puts each value on its own line, indented by that many spaces per level.
    std::string dump(int indent = 0) const {
        std::string out;
        write(out, indent, 0);
        return out;
    }

    friend bool operator==(const Json& a, const Json& b) { return a.value_ == b.value_; }

private:
    // uint64_t is used only for values too large for int64_t.
    std::variant<std::nullptr_t, bool, std::int64_t, std::uint64_t, double, std::string, JsonArray, JsonObject> value_;

    template <class T>
    const T& value_or_empty() const {
        static const T empty{};
        const T* value = get_if<T>();
        return value ? *value : empty;
    }

    static const Json& shared_null() {
        static const Json value;
        return value;
    }

    // A null that takes the writes that have nowhere to go
    static Json& ignored() {
        thread_local Json value;
        value = Json();
        return value;
    }

    void write(std::string& out, int indent, int depth) const;
};

// JsonObject is defined here because it needs the complete Json
inline JsonObject::JsonObject(std::initializer_list<Member> members) : members_(members) {}
inline JsonObject::JsonObject(std::vector<Member> members) : members_(std::move(members)) {}

inline std::size_t JsonObject::size() const { return members_.size(); }
inline bool JsonObject::empty() const { return members_.empty(); }
inline std::vector<JsonObject::Member>::const_iterator JsonObject::begin() const { return members_.begin(); }
inline std::vector<JsonObject::Member>::const_iterator JsonObject::end() const { return members_.end(); }

inline const Json* JsonObject::find(std::string_view key) const {
    for (std::size_t i = members_.size(); i-- > 0;) {
        if (members_[i].first == key) return &members_[i].second;
    }
    return nullptr;
}

inline Json* JsonObject::find(std::string_view key) { return const_cast<Json*>(std::as_const(*this).find(key)); }

inline void JsonObject::set(std::string key, Json value) {
    if (Json* found = find(key)) *found = std::move(value);
    else members_.emplace_back(std::move(key), std::move(value));
}

inline bool operator==(const JsonObject& a, const JsonObject& b) { return a.members_ == b.members_; }

// ───────────────────────────── Writing ─────────────────────────────

namespace detail {

// Length in bytes of the UTF-8 character at the start of s, or 0 if it is invalid. s must not be empty.
inline std::size_t utf8_length(std::string_view s) {
    const auto lead = static_cast<unsigned char>(s[0]);
    if (lead < 0x80) return 1;
    if (lead < 0xC0 || lead > 0xF7) return 0;  // a continuation byte, or never used in UTF-8
    const std::size_t length = lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    if (s.size() < length) return 0;

    std::uint32_t code = lead & (0x7Fu >> length);
    for (char c : s.substr(1, length - 1)) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte & 0xC0) != 0x80) return 0;
        code = code << 6 | (byte & 0x3F);
    }
    const std::uint32_t smallest = length == 2 ? 0x80 : length == 3 ? 0x800 : 0x10000;  // less is an overlong form
    const bool surrogate = code >= 0xD800 && code <= 0xDFFF;
    return code >= smallest && code <= 0x10FFFF && !surrogate ? length : 0;
}

inline void write_ascii(std::string& out, char c) {
    switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) out += std::format("\\u{:04x}", static_cast<int>(c));
            else out += c;
    }
}

inline void write_string(std::string& out, std::string_view s) {
    out += '"';
    while (!s.empty()) {
        const std::size_t length = utf8_length(s);
        if (length == 0) out += "\uFFFD";
        else if (length == 1) write_ascii(out, s[0]);
        else out += s.substr(0, length);
        s.remove_prefix(length == 0 ? 1 : length);
    }
    out += '"';
}

inline void write_number(std::string& out, auto n) {
    char buffer[32];
    // Cannot fail: the shortest form fits in 24 characters
    auto [end, ec] = std::to_chars(buffer, buffer + sizeof buffer, n);
    std::string_view digits(buffer, end);
    out += digits;
    // Keep 1.0 from becoming "1", which would read back as an integer
    if (std::floating_point<decltype(n)> && digits.find_first_of(".e") == digits.npos) out += ".0";
}

}  // namespace detail

inline void Json::write(std::string& out, int indent, int depth) const {
    auto new_line = [&](int level) {
        if (indent <= 0) return;
        out += '\n';
        out.append(static_cast<std::size_t>(indent) * static_cast<std::size_t>(level), ' ');
    };
    auto write_list = [&](char open, const auto& items, char close, auto write_item) {
        out += open;
        for (bool first = true; const auto& item : items) {
            if (!std::exchange(first, false)) out += ',';
            new_line(depth + 1);
            write_item(item);
        }
        if (!items.empty()) new_line(depth);
        out += close;
    };

    if (auto* b = get_if<bool>()) {
        out += *b ? "true" : "false";
    } else if (auto* i = get_if<std::int64_t>()) {
        detail::write_number(out, *i);
    } else if (auto* u = get_if<std::uint64_t>()) {
        detail::write_number(out, *u);
    } else if (auto* d = get_if<double>(); d && std::isfinite(*d)) {
        detail::write_number(out, *d);
    } else if (auto* s = get_if<std::string>()) {
        detail::write_string(out, *s);
    } else if (auto* array = get_if<JsonArray>()) {
        write_list('[', *array, ']', [&](const Json& item) { item.write(out, indent, depth + 1); });
    } else if (auto* object = get_if<JsonObject>()) {
        write_list('{', *object, '}', [&](const JsonObject::Member& member) {
            detail::write_string(out, member.first);
            out += indent > 0 ? ": " : ":";
            member.second.write(out, indent, depth + 1);
        });
    } else {
        out += "null";
    }
}

// ───────────────────────────── Parsing (RFC 8259) ─────────────────────────────

namespace detail {

// Each function returns true on success. On failure it fills in error and returns false, and callers just return.
class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    ParseError error;

    bool parse_document(Json& out) {
        skip_whitespace();
        if (!parse_value(out)) return false;
        skip_whitespace();
        return pos_ == text_.size() || fail("unexpected characters after JSON value");
    }

private:
    std::string_view text_;
    std::size_t pos_ = 0;
    int depth_ = 0;

    // Line and column are counted from the start of the text, only when an error occurs
    bool fail(std::string message) {
        error = {1, 1, std::move(message)};
        for (char c : text_.substr(0, pos_)) {
            if (c == '\n') {
                ++error.line;
                error.column = 1;
            } else if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) {  // skip UTF-8 continuation bytes
                ++error.column;
            }
        }
        return false;
    }

    char peek() const { return pos_ < text_.size() ? text_[pos_] : '\0'; }
    bool consume(char c) {
        if (pos_ >= text_.size() || text_[pos_] != c) return false;
        ++pos_;
        return true;
    }
    void skip_whitespace() {
        while (consume(' ') || consume('\t') || consume('\n') || consume('\r')) {
        }
    }

    bool parse_value(Json& out) {
        if (pos_ == text_.size()) return fail("unexpected end of input");
        switch (peek()) {
            case '{': return parse_object(out);
            case '[': return parse_array(out);
            case '"': {
                std::string s;
                if (!parse_string(s)) return false;
                out = std::move(s);
                return true;
            }
            case 't': return parse_literal("true", true, out);
            case 'f': return parse_literal("false", false, out);
            case 'n': return parse_literal("null", nullptr, out);
            default: return parse_number(out);
        }
    }

    bool parse_literal(std::string_view word, Json value, Json& out) {
        if (!text_.substr(pos_).starts_with(word)) return fail("invalid literal");
        pos_ += word.size();
        out = std::move(value);
        return true;
    }

    bool parse_array(Json& out) {
        if (depth_ == max_depth) return fail("nesting too deep");
        ++depth_;
        ++pos_;  // '['
        JsonArray array;
        skip_whitespace();
        if (!consume(']')) {
            do {
                skip_whitespace();
                if (!parse_value(array.emplace_back())) return false;
                skip_whitespace();
            } while (consume(','));
            if (!consume(']')) return fail("expected ',' or ']'");
        }
        --depth_;
        out = std::move(array);
        return true;
    }

    bool parse_object(Json& out) {
        if (depth_ == max_depth) return fail("nesting too deep");
        ++depth_;
        ++pos_;  // '{'
        std::vector<JsonObject::Member> members;
        skip_whitespace();
        if (!consume('}')) {
            do {
                std::string key;
                Json value;
                skip_whitespace();
                if (peek() != '"') return fail("expected string key");
                if (!parse_string(key)) return false;
                skip_whitespace();
                if (!consume(':')) return fail("expected ':'");
                skip_whitespace();
                if (!parse_value(value)) return false;
                members.emplace_back(std::move(key), std::move(value));
                skip_whitespace();
            } while (consume(','));
            if (!consume('}')) return fail("expected ',' or '}'");
        }
        --depth_;
        out = JsonObject(std::move(members));
        return true;
    }

    bool skip_digits() {
        const std::size_t start = pos_;
        while (peek() >= '0' && peek() <= '9') ++pos_;
        return pos_ > start;
    }

    // Checks the grammar here, then leaves the conversion to std::from_chars
    bool parse_number(Json& out) {
        const std::size_t start = pos_;
        const bool negative = consume('-');
        if (!consume('0') && !skip_digits()) return fail(negative ? "expected digit" : "unexpected character");
        bool integer = true;
        if (consume('.')) {
            integer = false;
            if (!skip_digits()) return fail("expected digit after '.'");
        }
        if (consume('e') || consume('E')) {
            integer = false;
            if (!consume('+')) consume('-');
            if (!skip_digits()) return fail("expected digit in exponent");
        }

        const char* first = text_.data() + start;
        const char* last = text_.data() + pos_;
        auto convert = [&](auto n) {
            if (std::from_chars(first, last, n).ec != std::errc{}) return false;
            out = n;
            return true;
        };
        // Integers that do not fit in 64 bits are approximated as double
        if (integer && (convert(std::int64_t{}) || convert(std::uint64_t{}))) return true;
        if (convert(double{})) return true;
        pos_ = start;
        return fail("number out of range");
    }

    bool parse_string(std::string& out) {
        ++pos_;  // '"'
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (static_cast<unsigned char>(c) < 0x20) return fail("unescaped control character in string");
            if (c == '\\') {
                if (!parse_escape(out)) return false;
                continue;
            }
            if (c == '"') {
                ++pos_;
                return true;
            }
            const std::size_t length = utf8_length(text_.substr(pos_));
            if (length == 0) return fail("invalid UTF-8 in string");
            out += text_.substr(pos_, length);
            pos_ += length;
        }
        return fail("unterminated string");
    }

    bool parse_escape(std::string& out) {
        ++pos_;  // '\'
        const char c = peek();
        switch (c) {
            case '"':
            case '\\':
            case '/': out += c; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': return parse_unicode_escape(out);
            default: return fail("invalid escape sequence");
        }
        ++pos_;
        return true;
    }

    // \uXXXX. Characters from U+10000 up take a surrogate pair, such as \uD83D\uDE00.
    bool parse_unicode_escape(std::string& out) {
        std::uint32_t code = 0;
        if (!parse_hex4(code)) return false;
        if (code >= 0xDC00 && code <= 0xDFFF) return fail("unpaired low surrogate");
        if (code >= 0xD800 && code <= 0xDBFF) {
            std::uint32_t low = 0;
            if (!consume('\\') || peek() != 'u') return fail("unpaired high surrogate");
            if (!parse_hex4(low)) return false;
            if (low < 0xDC00 || low > 0xDFFF) return fail("unpaired high surrogate");
            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
        }
        append_utf8(out, code);
        return true;
    }

    bool parse_hex4(std::uint32_t& code) {
        ++pos_;  // 'u'
        const std::string_view digits = text_.substr(pos_, 4);
        auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), code, 16);
        if (ec != std::errc{} || end != digits.data() + 4) return fail("expected 4 hex digits after \\u");
        pos_ += 4;
        return true;
    }

    static void append_utf8(std::string& out, std::uint32_t code) {
        auto tail = [&](int shift) { out += static_cast<char>(0x80 | ((code >> shift) & 0x3F)); };
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            tail(0);
        } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | (code >> 12));
            tail(6), tail(0);
        } else {
            out += static_cast<char>(0xF0 | (code >> 18));
            tail(12), tail(6), tail(0);
        }
    }
};

}  // namespace detail

inline std::expected<Json, ParseError> parse(std::string_view text) {
    Json out;
    detail::Parser parser(text);
    if (!parser.parse_document(out)) return std::unexpected(std::move(parser.error));
    return out;
}

// ───────────────────────────── Reflection helpers ─────────────────────────────

// Annotation that adds a description to the schema. Works on members and on the struct itself.
//   struct [[=njson::Description("Read a file")]] Args {
//       [[=njson::Description("Path of the file to read")]] std::string path;
//   };
struct Description {
    const char* text;
    consteval Description(std::string_view s) : text(std::define_static_string(s)) {}
};

// Annotation that sets the name used in JSON, for names that C++ does not allow. Works on members and enumerators.
//   [[=njson::Name("class")]] std::string class_name;
//   enum class Effort { low, extra_high [[=njson::Name("extra-high")]] };
struct Name {
    const char* text;
    consteval Name(std::string_view s) : text(std::define_static_string(s)) {}
};

namespace detail {

// Whether T is some Template<...>, for example is_specialization<T>(^^std::vector)
template <class T>
consteval bool is_specialization(std::meta::info template_info) {
    constexpr std::meta::info type = std::meta::dealias(^^T);
    return std::meta::has_template_arguments(type) && std::meta::template_of(type) == template_info;
}

template <class T>
concept Optional = is_specialization<T>(^^std::optional);
template <class T>
concept Vector = is_specialization<T>(^^std::vector);
template <class T>
concept Array = is_specialization<T>(^^std::array) || std::is_bounded_array_v<T>;
template <class T>
concept CharArray = std::is_bounded_array_v<T> && std::same_as<std::remove_extent_t<T>, char>;  // a string
template <class T>
concept StringMap = (is_specialization<T>(^^std::map) || is_specialization<T>(^^std::unordered_map)) &&
                    std::same_as<typename T::key_type, std::string>;
template <class T>
concept Enum = std::is_enum_v<T>;
template <class T>
concept Struct = std::is_class_v<T> && std::is_aggregate_v<T>;

template <class T>
inline constexpr bool unsupported = false;  // makes static_assert depend on T, so the error names the type

// Element type of a vector, std::array or C array
template <class T>
struct ElementOf {
    using type = typename T::value_type;
};
template <class T, std::size_t N>
struct ElementOf<T[N]> {
    using type = T;
};
template <class T>
using Element = typename ElementOf<T>::type;

template <Array T>
inline constexpr std::size_t array_size = std::tuple_size_v<T>;
template <class T, std::size_t N>
inline constexpr std::size_t array_size<T[N]> = N;

// Name of a member or an enumerator in JSON
consteval std::string_view json_name(std::meta::info entity) {
    const auto names = std::meta::annotations_of_with_type(entity, ^^Name);
    return names.empty() ? std::meta::identifier_of(entity) : std::meta::extract<Name>(names[0]).text;
}

consteval bool has_duplicate_names(std::span<const std::meta::info> entities) {
    for (std::size_t i = 0; i < entities.size(); ++i) {
        for (std::size_t k = 0; k < i; ++k) {
            if (json_name(entities[i]) == json_name(entities[k])) return true;
        }
    }
    return false;
}

// Members of the base classes first, in the order they are laid out
template <Struct T>
consteval std::vector<std::meta::info> all_members() {
    constexpr auto access = std::meta::access_context::unprivileged();
    std::vector<std::meta::info> all;
    template for (constexpr auto base : std::define_static_array(std::meta::bases_of(^^T, access))) {
        using Base = typename[:std::meta::type_of(base):];
        static_assert(Struct<Base>, "njson: a base class must be a plain struct too");
        all.append_range(all_members<Base>());
    }
    all.append_range(std::meta::nonstatic_data_members_of(^^T, access));
    return all;
}

// Members of a struct and enumerators of an enum, as static arrays that template for can iterate.
template <Struct T>
consteval auto members() {
    constexpr auto all = std::define_static_array(all_members<T>());
    static_assert(!has_duplicate_names(all), "njson: two members have the same name in JSON");
    return all;
}
template <Enum E>
consteval auto enumerators() {
    constexpr auto all = std::define_static_array(std::meta::enumerators_of(^^E));
    static_assert(!has_duplicate_names(all), "njson: two enumerators have the same name in JSON");
    return all;
}

// Wide enough for every value of the enum, whatever its underlying type is (including char and bool)
template <Enum E>
using EnumNumber = std::conditional_t<std::is_signed_v<std::underlying_type_t<E>>, std::int64_t, std::uint64_t>;

template <std::meta::info Member>
using MemberType = std::remove_cv_t<typename[:std::meta::type_of(Member):]>;

// Members whose key may be absent from the JSON: optionals and those with a default value
template <std::meta::info Member>
inline constexpr bool may_be_missing =
    Optional<MemberType<Member>> || std::meta::has_default_member_initializer(Member);

template <std::meta::info Entity>
void add_description(JsonObject& schema) {
    template for (constexpr auto note :
                  std::define_static_array(std::meta::annotations_of_with_type(Entity, ^^Description))) {
        schema.set("description", std::meta::extract<Description>(note).text);
    }
}

}  // namespace detail

// ───────────────────────────── C++ values <-> Json ─────────────────────────────

// Calls that pass a value of the user's type are qualified (njson::, detail::). Otherwise a function with the same name
// in the user's namespace could be called instead.

template <detail::Enum E>
std::optional<std::string_view> enum_to_string(E value) {
    template for (constexpr auto e : detail::enumerators<E>()) {
        if (value == [:e:]) return detail::json_name(e);
    }
    return std::nullopt;
}

template <detail::Enum E>
std::optional<E> enum_from_string(std::string_view name) {
    template for (constexpr auto e : detail::enumerators<E>()) {
        if (name == detail::json_name(e)) return [:e:];
    }
    return std::nullopt;
}

template <class T>
Json to_json(const T& value) {
    if constexpr (detail::CharArray<T>) {  // up to the null character, if there is one
        const std::string_view text(value, std::size(value));
        return text.substr(0, text.find('\0'));
    } else if constexpr (std::constructible_from<Json, const T&>) {  // bool, numbers, strings, Json itself
        return Json(value);
    } else if constexpr (detail::Enum<T>) {  // values without a name are written as numbers
        auto name = njson::enum_to_string(value);
        return name ? Json(*name) : Json(static_cast<detail::EnumNumber<T>>(value));
    } else if constexpr (detail::Optional<T>) {
        return value ? njson::to_json(*value) : Json();
    } else if constexpr (detail::Vector<T> || detail::Array<T>) {
        JsonArray array;
        for (const detail::Element<T>& item : value) array.push_back(njson::to_json(item));
        return array;
    } else if constexpr (detail::StringMap<T>) {
        std::vector<JsonObject::Member> members;
        for (const auto& [key, item] : value) members.emplace_back(key, njson::to_json(item));
        return JsonObject(std::move(members));
    } else if constexpr (detail::Struct<T>) {
        std::vector<JsonObject::Member> members;
        template for (constexpr auto member : detail::members<T>()) {
            const auto& field = value.[:member:];
            if constexpr (detail::Optional<detail::MemberType<member>>) {
                if (!field) continue;  // nullopt omits the key
            }
            members.emplace_back(detail::json_name(member), njson::to_json(field));
        }
        return JsonObject(std::move(members));
    } else {
        static_assert(detail::unsupported<T>, "njson: type not supported by to_json");
    }
}

namespace detail {

// Where reading failed. path is built by prepending while returning from the inside out.
struct ReadError {
    std::string path;
    std::string message;

    bool fail(std::string text) {
        message = std::move(text);
        return false;
    }
    bool inside(std::string_view parent) {
        path.insert(0, parent);
        return false;
    }
};

template <Enum E>
bool read_enum(const Json& j, E& out, ReadError& error) {
    if (j.is_string()) {
        auto value = enum_from_string<E>(j.as_string());
        if (!value) return error.fail(std::format("unknown enum value '{}'", j.as_string()));
        out = *value;
        return true;
    }
    if (!j.is_number()) return error.fail("expected string");
    // to_json writes values without a name as numbers
    auto number = j.to_integer<EnumNumber<E>>();
    if (!number || static_cast<EnumNumber<E>>(static_cast<E>(*number)) != *number) {
        return error.fail("enum number out of range or not integral");
    }
    out = static_cast<E>(*number);
    return true;
}

template <class T>
bool read(const Json& j, T& out, ReadError& error);

// Replaces the default value of a member or an element. C arrays cannot be assigned, so their elements are replaced.
template <class T>
bool replace(const Json& j, T& out, ReadError& error) {
    if constexpr (std::is_bounded_array_v<T>) {
        return detail::read(j, out, error);
    } else {
        T value{};
        if (!detail::read(j, value, error)) return false;
        out = std::move(value);
        return true;
    }
}

template <std::meta::info Member, class T>
bool read_member(const Json& j, T& out, ReadError& error) {
    if constexpr (std::meta::is_bit_field(Member)) {  // no reference can be bound to it, and it may be too narrow
        MemberType<Member> value{};
        if (!detail::read(j, value, error)) return false;
        out.[:Member:] = value;
        return out.[:Member:] == value || error.fail("value does not fit in the bit-field");
    } else {
        return detail::replace(j, out.[:Member:], error);
    }
}

template <class T>
bool read(const Json& j, T& out, ReadError& error) {
    if constexpr (std::same_as<T, Json>) {
        out = j;
    } else if constexpr (std::same_as<T, bool> || std::same_as<T, std::string>) {
        auto* value = j.get_if<T>();
        if (!value) return error.fail(std::same_as<T, bool> ? "expected boolean" : "expected string");
        out = *value;
    } else if constexpr (Integer<T>) {
        auto value = j.to_integer<T>();
        if (!value) return error.fail(j.is_number() ? "integer out of range or not integral" : "expected integer");
        out = *value;
    } else if constexpr (std::floating_point<T>) {
        if (!j.is_number()) return error.fail("expected number");
        if (std::abs(j.as_double()) > std::numeric_limits<T>::max()) return error.fail("number out of range");
        out = static_cast<T>(j.as_double());
    } else if constexpr (Enum<T>) {
        return detail::read_enum(j, out, error);
    } else if constexpr (Optional<T>) {
        if (j.is_null()) out.reset();
        else return detail::read(j, out.emplace(), error);
    } else if constexpr (Vector<T>) {
        if (!j.is_array()) return error.fail("expected array");
        for (std::size_t i = 0; i < j.as_array().size(); ++i) {
            Element<T> item{};
            if (!detail::read(j[i], item, error)) return error.inside(std::format("[{}]", i));
            out.push_back(std::move(item));
        }
    } else if constexpr (CharArray<T>) {  // leaves room for the null character at the end
        if (!j.is_string()) return error.fail("expected string");
        const std::string& text = j.as_string();
        if (text.size() >= std::size(out)) {
            return error.fail(std::format("expected at most {} bytes, got {}", std::size(out) - 1, text.size()));
        }
        if (text.contains('\0')) return error.fail("null character in a char array");
        std::ranges::fill(out, '\0');
        std::ranges::copy(text, out);
    } else if constexpr (Array<T>) {
        if (!j.is_array()) return error.fail("expected array");
        if (j.as_array().size() != std::size(out)) {
            return error.fail(std::format("expected {} elements, got {}", std::size(out), j.as_array().size()));
        }
        for (std::size_t i = 0; i < std::size(out); ++i) {
            if (!detail::replace(j[i], out[i], error)) return error.inside(std::format("[{}]", i));
        }
    } else if constexpr (StringMap<T>) {
        if (!j.is_object()) return error.fail("expected object");
        for (const auto& [key, value] : j.as_object()) {
            typename T::mapped_type item{};
            if (!detail::read(value, item, error)) return error.inside("." + key);
            out.insert_or_assign(key, std::move(item));
        }
    } else if constexpr (Struct<T>) {  // keys the struct does not have are ignored
        if (!j.is_object()) return error.fail("expected object");
        template for (constexpr auto member : members<T>()) {
            constexpr std::string_view name = detail::json_name(member);
            if (const Json* value = j.as_object().find(name)) {
                if (!detail::read_member<member>(*value, out, error)) return error.inside(std::format(".{}", name));
            } else if constexpr (Optional<MemberType<member>>) {
                out.[:member:].reset();  // a missing key means nullopt, even with a default value
            } else if constexpr (!may_be_missing<member>) {
                error.fail("missing required field");
                return error.inside(std::format(".{}", name));
            }
        }
    } else {
        static_assert(unsupported<T>, "njson: type not supported by from_json");
    }
    return true;
}

}  // namespace detail

template <class T>
std::expected<T, ParseError> from_json(const Json& j) {
    T out{};
    detail::ReadError error;
    if (detail::read(j, out, error)) return out;
    std::string_view path = error.path;
    if (path.starts_with('.')) path.remove_prefix(1);
    return std::unexpected(
        ParseError{.message = path.empty() ? error.message : std::format("{}: {}", path, error.message)});
}

template <class T>
std::expected<T, ParseError> parse_as(std::string_view text) {
    return parse(text).and_then([](const Json& j) { return from_json<T>(j); });
}

// ───────────────────────────── JSON Schema ─────────────────────────────

namespace detail {

// Parents lists the enclosing structs, so that a type containing itself is a compile error, not infinite recursion.
template <class T, class... Parents>
JsonObject schema() {
    if constexpr (std::same_as<T, Json>) {
        return {};  // an empty schema accepts anything
    } else if constexpr (std::same_as<T, bool>) {
        return {{"type", "boolean"}};
    } else if constexpr (Integer<T>) {
        JsonObject object{{"type", "integer"}};
        if (std::unsigned_integral<T>) object.set("minimum", 0);
        return object;
    } else if constexpr (std::floating_point<T>) {
        return {{"type", "number"}};
    } else if constexpr (std::same_as<T, std::string> || CharArray<T>) {
        return {{"type", "string"}};
    } else if constexpr (Enum<T>) {
        JsonArray names;
        template for (constexpr auto e : enumerators<T>()) names.push_back(json_name(e));
        return {{"type", "string"}, {"enum", std::move(names)}};
    } else if constexpr (Optional<T>) {  // shown as optional by leaving it out of required
        return schema<typename T::value_type, Parents...>();
    } else if constexpr (Vector<T> || Array<T>) {
        JsonObject object{{"type", "array"}, {"items", schema<Element<T>, Parents...>()}};
        if constexpr (Array<T>) {
            object.set("minItems", array_size<T>);
            object.set("maxItems", array_size<T>);
        }
        return object;
    } else if constexpr (StringMap<T>) {
        return {{"type", "object"}, {"additionalProperties", schema<typename T::mapped_type, Parents...>()}};
    } else if constexpr (Struct<T>) {
        static_assert(!(std::same_as<T, Parents> || ...), "njson: cannot generate a schema for a recursive struct");
        JsonObject object{{"type", "object"}};
        add_description<^^T>(object);
        JsonObject properties;
        JsonArray required;
        template for (constexpr auto member : members<T>()) {
            const std::string name(json_name(member));
            JsonObject property = schema<MemberType<member>, T, Parents...>();
            add_description<member>(property);
            properties.set(name, std::move(property));
            if (!may_be_missing<member>) required.push_back(name);
        }
        object.set("properties", std::move(properties));
        object.set("required", std::move(required));
        object.set("additionalProperties", false);
        return object;
    } else {
        static_assert(unsupported<T>, "njson: type not supported by schema_of");
    }
}

}  // namespace detail

template <class T>
Json schema_of() {
    return detail::schema<T>();
}

}  // namespace njson
