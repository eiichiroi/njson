// Tests for njson.hpp. Build and run:
//   g++ -std=c++26 -freflection -Wall -Wextra -Iinclude tests/njson_test.cpp -o njson_test && ./njson_test
#include "njson.hpp"

#include <print>

namespace {

int checks = 0;
int failures = 0;

#define CHECK(...)                                                    \
    do {                                                              \
        ++checks;                                                     \
        if (!(__VA_ARGS__)) {                                         \
            ++failures;                                               \
            std::println("FAIL line {}: {}", __LINE__, #__VA_ARGS__); \
        }                                                             \
    } while (false)

using njson::Json;
using njson::JsonArray;
using njson::JsonObject;

bool accepts(std::string_view text) { return njson::parse(text).has_value(); }
bool rejects(std::string_view text) { return !accepts(text); }
std::string roundtrip(std::string_view text) {
    auto j = njson::parse(text);
    return j ? j->dump() : "error: " + j.error().message;
}
bool fails_at(std::string_view text, std::size_t line, std::size_t column) {
    auto j = njson::parse(text);
    if (j) return false;
    if (j.error().line == line && j.error().column == column && !j.error().message.empty()) return true;
    std::println("   actual position {}:{} {}", j.error().line, j.error().column, j.error().message);
    return false;
}

// ── DOM ──
void test_dom() {
    const Json j = *njson::parse(R"({"a":{"b":"hello"},"list":[10,20],"t":true,"x":2.5})");
    CHECK(j["a"]["b"].as_string() == "hello");
    CHECK(j["list"][1].as_int() == 20);
    CHECK(j["t"].as_bool());
    CHECK(j["x"].as_double() == 2.5);
    CHECK(j["list"][0].as_double() == 10.0);

    // Following missing keys, missing indexes or wrong types gives null
    CHECK(j["none"].is_null());
    CHECK(j["none"]["b"]["c"].as_string() == "");
    CHECK(j["list"][2].is_null());
    CHECK(j["list"][-1].is_null());
    CHECK(j["list"]["key"].is_null());
    CHECK(j["a"][0].is_null());
    CHECK(j["t"]["x"][3].is_null());
    CHECK(j["a"].as_int() == 0 && !j["a"].as_bool() && j["a"].as_array().empty());

    // Building and modifying
    Json built = JsonObject{{"n", nullptr}, {"b", false}, {"i", -5}, {"s", "x"}, {"l", JsonArray{1, "two"}}};
    CHECK(built.dump() == R"({"n":null,"b":false,"i":-5,"s":"x","l":[1,"two"]})");
    built.get_if<JsonObject>()->set("i", 6);
    CHECK(built["i"] == 6);
    CHECK(built.get_if<JsonArray>() == nullptr);

    const char* missing = nullptr;
    CHECK(Json(missing).is_null());
    CHECK(njson::to_json(missing).is_null());
}

void test_writable_index() {
    Json j;
    j["user"]["name"] = "Ann";  // null becomes an object at each level
    j["count"] = 1;
    j["count"] = 2;
    j["list"] = JsonArray{1, 2};
    j["list"][1] = "two";
    CHECK(j.dump() == R"({"user":{"name":"Ann"},"count":2,"list":[1,"two"]})");

    // Reading adds a missing key, unless the Json is const
    CHECK(j["missing"].is_null());
    CHECK(j.as_object().find("missing") != nullptr);
    const Json& view = j;
    CHECK(view["other"]["deep"].is_null());
    CHECK(j.as_object().find("other") == nullptr);

    // Type mismatches and missing indexes change nothing
    const Json before = j;
    CHECK(j["count"]["x"].is_null());
    j["count"]["x"] = 1;
    j["count"]["x"]["y"] = 1;
    j["count"][0] = 1;
    j["list"]["key"] = 1;
    j["list"][2] = 1;
    j["list"][-1] = 1;
    CHECK(j == before);
    CHECK(j["count"]["x"].is_null());  // nothing is left over from the ignored writes

    // The last of duplicate keys is the one that is written
    Json twice = *njson::parse(R"({"k":1,"k":2})");
    twice["k"] = 3;
    CHECK(twice.dump() == R"({"k":1,"k":3})");

    // Adding a key moves the other values, so the right side must be copied first
    const std::string text(100, 'x');
    Json copy = JsonObject{{"old", text}};
    copy["new"] = copy["old"];
    CHECK(copy["new"].as_string() == text && copy["old"].as_string() == text);
    copy["moved"] = std::move(copy["old"]);
    CHECK(copy["moved"].as_string() == text);
    copy["text"] = copy["new"].as_string();
    CHECK(copy["text"].as_string() == text);
    copy["self"] = copy;
    CHECK(copy["self"]["new"].as_string() == text);
    copy = copy["self"]["new"];  // replace a value with a part of itself
    CHECK(copy.as_string() == text);
}

void test_object() {
    CHECK(roundtrip(R"({"z":1,"a":2,"m":3})") == R"({"z":1,"a":2,"m":3})");
    CHECK((*njson::parse(R"({"k":1,"other":0,"k":2})"))["k"].as_int() == 2);

    struct K {
        int k;
    };
    CHECK(njson::parse_as<K>(R"({"k":1,"k":2})")->k == 2);
    CHECK(njson::parse_as<std::map<std::string, int>>(R"({"k":1,"k":2})")->at("k") == 2);

    const Json pairs = JsonObject(std::vector<JsonObject::Member>{{"k", 1}, {"k", 2}});
    CHECK(pairs.dump() == R"({"k":1,"k":2})" && pairs["k"] == 2);

    JsonObject o;
    o.set("b", 1);
    o.set("a", 2);
    o.set("b", 3);
    CHECK(Json(o).dump() == R"({"b":3,"a":2})");
    CHECK(o.find("zz") == nullptr);
}

// ── RFC 8259 ──
void test_strings() {
    CHECK(njson::parse(R"("\u20ac\u00e9\u0041")")->as_string() == "€éA");
    CHECK(njson::parse(R"("\uD83D\uDE00")")->as_string() == "😀");
    CHECK(njson::parse(R"("\ud800\udc00")")->as_string() == "\U00010000");
    CHECK(njson::parse(R"("\uDBFF\uDFFF")")->as_string() == "\U0010FFFF");
    CHECK(njson::parse(R"("\"\\\/\b\f\n\r\t")")->as_string() == "\"\\/\b\f\n\r\t");
    CHECK(njson::parse(R"("a\u0000b")")->as_string() == std::string("a\0b", 3));
    CHECK(rejects(R"("\uD83D")"));
    CHECK(rejects(R"("\uD83Dx")"));
    CHECK(rejects(R"("\uD83D\n")"));
    CHECK(rejects(R"("\uD83D\u0041")"));
    CHECK(rejects(R"("\uDE00")"));
    CHECK(rejects(R"("\u12")"));
    CHECK(rejects(R"("\u12G4")"));
    CHECK(rejects(R"("\u-123")"));
    CHECK(rejects(R"("\u+123")"));
    CHECK(rejects("\"\\u12"));
    CHECK(rejects(R"("\x41")"));
    CHECK(rejects("\"\\"));
    CHECK(rejects("\"a\nb\""));
    CHECK(rejects(std::string_view("\"a\0b\"", 5)));
    CHECK(rejects("\"abc"));

    CHECK(Json("\"\\/\b\f\n\r\t\x01\x1f\x7fé€").dump() == "\"\\\"\\\\/\\b\\f\\n\\r\\t\\u0001\\u001f\x7fé€\"");
    for (int c = 0; c < 0x20; ++c) {
        const std::string s(1, static_cast<char>(c));
        CHECK(njson::parse(Json(s).dump())->as_string() == s);
    }
}

void test_utf8() {
    // Smallest and largest character of each length, and around the surrogates
    for (std::string ok :
         {"\x7f", "\u0080", "\u07ff", "\u0800", "\ud7ff", "\ue000", "\uffff", "\U00010000", "\U0010ffff"}) {
        CHECK(njson::parse('"' + ok + '"')->as_string() == ok);
        CHECK(Json(ok).dump() == '"' + ok + '"');
    }
    const std::string bad = "\uFFFD";  // written once per invalid byte
    const std::pair<std::string, std::string> cases[] = {
        {"\x80", bad},                                // continuation byte alone
        {"\xff", bad},                                // never used in UTF-8
        {"\xc3", bad},                                // cut off
        {"\xe3\x81", bad + bad},                      // cut off
        {"\xc3(", bad + "("},                         // no continuation byte
        {"\xc0\xaf", bad + bad},                      // overlong '/'
        {"\xe0\x9f\xbf", bad + bad + bad},            // overlong
        {"\xf0\x8f\xbf\xbf", bad + bad + bad + bad},  // overlong
        {"\xed\xa0\x80", bad + bad + bad},            // surrogate
        {"\xf4\x90\x80\x80", bad + bad + bad + bad},  // above U+10FFFF
        {"\x82\xa0", bad + bad},                      // Shift_JIS
    };
    for (const auto& [input, output] : cases) {
        CHECK(rejects('"' + input + '"'));
        CHECK(rejects("{\"" + input + "\":1}"));
        CHECK(Json("a" + input + "\u20ac").dump() == "\"a" + output + "\u20ac\"");
        CHECK(accepts(Json(JsonObject{{input, input}}).dump()));
    }
    CHECK(njson::parse("[\"\u20ac\",\n\"\u20ac\xff\"]").error().message == "invalid UTF-8 in string");
    CHECK(fails_at("[\"\u20ac\",\n\"\u20ac\xff\"]", 2, 3));
}

void test_numbers() {
    for (auto ok : {"0", "-0", "10", "-1", "0.5", "1.25e3", "1E+2", "1e-2", "0e0"}) CHECK(accepts(ok));
    for (auto ng : {"01", "-01", "+1", ".5", "1.", "-", "1e", "1e+", "0x10", "1_000", "NaN", "Infinity", "-Infinity",
                    "1.e2", "--1", "1 2"})
        CHECK(rejects(ng));
    CHECK(roundtrip("9223372036854775807") == "9223372036854775807");
    CHECK(roundtrip("-9223372036854775808") == "-9223372036854775808");
    CHECK(roundtrip("18446744073709551615") == "18446744073709551615");
    CHECK(njson::parse("18446744073709551616")->as_double() == 0x1p64);
    CHECK(roundtrip("0.1") == "0.1");
    CHECK(roundtrip("1.0") == "1.0");
    CHECK(roundtrip("-0.0") == "-0.0");
    CHECK(rejects("1e400"));
    for (double d : {5e-324, -1.7976931348623157e308, 1.0 / 3, 1e23, 123456789012345680.0})
        CHECK(njson::parse(Json(d).dump())->as_double() == d);
    CHECK(Json(std::numeric_limits<double>::infinity()).dump() == "null");
    CHECK(Json(std::nan("")).dump() == "null");
}

void test_grammar() {
    CHECK(accepts(" \t\r\n[ 1 , { \"a\" : [ ] } , { } ] \n"));
    for (auto ng : {"",    " ",       "[1,]",     "[,1]",       "[1 2]",   "[",       "[1",
                    "{",   "{\"a\"}", "{\"a\":}", "{\"a\":1,}", "{a:1}",   "{'a':1}", "{\"a\":1 \"b\":2}",
                    "tru", "nulll",   "True",     "[1]]",       "// c\n1", "\f1",     "\u00a01"})
        CHECK(rejects(ng));
    CHECK(rejects(std::string_view("1\0", 2)));

    auto arrays = [](int n) { return std::string(n, '[') + std::string(n, ']'); };
    CHECK(njson::max_depth == 64);
    CHECK(accepts(arrays(64)));
    CHECK(rejects(arrays(65)));
    CHECK(rejects(std::string(1'000'000, '[')));
    std::string objects;
    for (int i = 0; i < 65; ++i) objects += "{\"a\":";
    CHECK(njson::parse(objects).error().message == "nesting too deep");
    std::string siblings = "[" + arrays(63);  // siblings do not add to the depth
    for (int i = 0; i < 100; ++i) siblings += "," + arrays(63);
    CHECK(accepts(siblings + "]"));
}

void test_errors() {
    CHECK(fails_at("", 1, 1));
    CHECK(fails_at("[1,\n  2,\n  x]", 3, 3));
    CHECK(fails_at("{\"a\" 1}", 1, 6));
    CHECK(fails_at("[\"é€😀\", x]", 1, 9));  // columns count characters, not bytes
    CHECK(fails_at("[1] 2", 1, 5));
}

// ── Reflection ──
enum class Mode { read_only, workspace_write };

struct Inner {
    std::string name;
    std::vector<int> values;
    bool operator==(const Inner&) const = default;
};

struct Outer {
    bool flag;
    std::int8_t small;
    std::uint64_t big;
    double ratio;
    Mode mode;
    Inner inner;
    std::vector<Inner> inners;
    std::map<std::string, double> scores;
    std::optional<std::string> note;
    std::optional<Inner> extra;
    Json any;
    int retries = 3;
    bool operator==(const Outer&) const = default;
};

void test_structs() {
    const Outer o{true,
                  -128,
                  18446744073709551615u,
                  0.5,
                  Mode::workspace_write,
                  {"i", {1, 2}},
                  {{"j", {}}},
                  {{"s", 1.5}},
                  std::nullopt,
                  Inner{"e", {9}},
                  JsonArray{1, nullptr},
                  7};
    const std::string text = njson::to_json(o).dump();
    CHECK(text == R"({"flag":true,"small":-128,"big":18446744073709551615,"ratio":0.5,"mode":"workspace_write",)"
                  R"("inner":{"name":"i","values":[1,2]},"inners":[{"name":"j","values":[]}],"scores":{"s":1.5},)"
                  R"("extra":{"name":"e","values":[9]},"any":[1,null],"retries":7})");
    CHECK(njson::parse_as<Outer>(text) == o);
    CHECK(njson::from_json<Outer>(njson::to_json(o)) == o);

    struct Defaults {
        int retries = 3;
        std::optional<int> limit;
    };
    auto d = njson::parse_as<Defaults>("{\"unknown\":[]}");
    CHECK(d && d->retries == 3 && !d->limit);
    d = njson::parse_as<Defaults>(R"({"retries":4,"limit":5})");
    CHECK(d && d->retries == 4 && d->limit == 5);
    d = njson::parse_as<Defaults>(R"({"limit":null})");
    CHECK(d && !d->limit);
    CHECK(njson::to_json(Defaults{}).dump() == R"({"retries":3})");

    // A missing key means nullopt even for an optional with a default, so nullopt survives a round trip.
    struct OptionalDefault {
        std::optional<int> a = 5;
    };
    CHECK(!njson::parse_as<OptionalDefault>("{}")->a);
    CHECK(!njson::parse_as<OptionalDefault>(R"({"a":null})")->a);
    CHECK(njson::parse_as<OptionalDefault>(R"({"a":6})")->a == 6);
    CHECK(!njson::from_json<OptionalDefault>(njson::to_json(OptionalDefault{std::nullopt}))->a);

    struct Arrays {
        std::array<int, 2> pair;
        std::array<Inner, 1> inners;
    };
    const std::string arrays = R"({"pair":[1,2],"inners":[{"name":"x","values":[3]}]})";
    auto a = njson::parse_as<Arrays>(arrays);
    CHECK(a && a->pair == std::array{1, 2} && a->inners[0].values == std::vector{3});
    CHECK(a && njson::to_json(*a).dump() == arrays);
    CHECK(njson::parse_as<std::array<int, 0>>("[]").has_value());

    // The order of the keys is not fixed, so compare the values and not the text
    using Counts = std::unordered_map<std::string, int>;
    const Counts counts = {{"a", 1}, {"b", 2}, {"c", 3}};
    CHECK(njson::from_json<Counts>(njson::to_json(counts)) == counts);
    CHECK(njson::parse_as<Counts>(R"({"a":1,"b":2,"c":3})") == counts);
    CHECK(njson::schema_of<Counts>().dump() == R"({"type":"object","additionalProperties":{"type":"integer"}})");

    CHECK(njson::to_json(std::vector<bool>{true, false}).dump() == "[true,false]");
    CHECK(njson::parse_as<std::vector<bool>>("[true,false]") == std::vector<bool>{true, false});
    CHECK(njson::to_json(std::vector<std::optional<int>>{1, std::nullopt}).dump() == "[1,null]");
}

void test_struct_errors() {
    auto message = [](auto result) { return result ? std::string("success") : result.error().message; };
    CHECK(message(njson::parse_as<Inner>(R"({"values":[]})")) == "name: missing required field");
    CHECK(message(njson::parse_as<Inner>(R"({"name":"a","values":[1,"x"]})")) == "values[1]: expected integer");
    CHECK(message(njson::parse_as<std::vector<Inner>>(R"([{"name":1,"values":[]}])")) == "[0].name: expected string");
    CHECK(message(njson::parse_as<Inner>("[]")) == "expected object");
    using Pair = std::array<int, 2>;
    CHECK(message(njson::parse_as<Pair>("[1]")) == "expected 2 elements, got 1");
    CHECK(message(njson::parse_as<Pair>("[1,2,3]")) == "expected 2 elements, got 3");
    CHECK(message(njson::parse_as<Pair>("[1,true]")) == "[1]: expected integer");
    CHECK(message(njson::parse_as<Pair>("{}")) == "expected array");
    CHECK(njson::parse_as<std::int8_t>("127") == 127);
    CHECK(!njson::parse_as<std::int8_t>("128"));
    CHECK(!njson::parse_as<unsigned>("-1"));
    CHECK(njson::parse_as<int>("1e2") == 100);
    CHECK(njson::parse_as<std::uint64_t>("1e19") == 10000000000000000000u);
    CHECK(!njson::parse_as<std::uint64_t>("1e20") && !njson::parse_as<std::int64_t>("1e19"));
    CHECK(!njson::parse_as<int>("1.5"));
    CHECK(!njson::parse_as<std::int64_t>("9223372036854775808"));
    CHECK(!njson::parse_as<float>("1e300"));
    CHECK(!njson::parse_as<bool>("1"));
    CHECK(!njson::parse_as<int>("null"));
    auto syntax = njson::parse_as<Inner>("{\n\"name\": }");
    CHECK(!syntax && syntax.error().line == 2 && syntax.error().column == 9);
}

void test_enums() {
    CHECK(njson::enum_to_string(Mode::read_only) == "read_only");
    CHECK(njson::enum_from_string<Mode>("workspace_write") == Mode::workspace_write);
    CHECK(!njson::enum_from_string<Mode>("nope"));
    CHECK(!njson::enum_to_string(static_cast<Mode>(99)));
    CHECK(njson::to_json(static_cast<Mode>(99)).dump() == "99");
    CHECK(njson::parse_as<Mode>("\"nope\"").error().message == "unknown enum value 'nope'");
    CHECK(njson::parse_as<Mode>("99") == static_cast<Mode>(99));
    CHECK(njson::parse_as<Mode>("0") == Mode::read_only);
    CHECK(!njson::parse_as<Mode>("1.5"));
    CHECK(!njson::parse_as<Mode>("2147483648"));
    CHECK(!njson::parse_as<Mode>("true"));
    CHECK(!njson::parse_as<Mode>("null"));

    enum class Small : std::int8_t { a };
    CHECK(njson::parse_as<Small>("-128") == static_cast<Small>(-128));
    CHECK(njson::to_json(static_cast<Small>(-128)).dump() == "-128");
    CHECK(!njson::parse_as<Small>("128"));

    enum class Big : std::uint64_t { a };
    CHECK(njson::to_json(static_cast<Big>(18446744073709551615u)).dump() == "18446744073709551615");
    CHECK(njson::parse_as<Big>("18446744073709551615") == static_cast<Big>(18446744073709551615u));
    CHECK(!njson::parse_as<Big>("-1"));

    enum class Letter : char { a = 'a' };
    CHECK(njson::to_json(static_cast<Letter>('b')).dump() == "98");
    CHECK(njson::parse_as<Letter>("98") == static_cast<Letter>('b'));

    enum class Switch : bool { off, on };
    CHECK(njson::parse_as<Switch>("1") == Switch::on);
    CHECK(!njson::parse_as<Switch>("2"));

    enum Flags : unsigned { read = 1, write = 2 };
    struct File {
        Flags flags;
    };
    const File file{static_cast<Flags>(read | write)};
    CHECK(njson::to_json(file).dump() == R"({"flags":3})");
    CHECK(njson::from_json<File>(njson::to_json(file))->flags == file.flags);
}

// ── JSON Schema ──
struct[[= njson::Description("Read a file")]] ReadFileArgs {
    [[= njson::Description("Path of the file to read")]] std::string path;
    std::optional<unsigned> limit;
    [[= njson::Description("Access mode")]] Mode mode = Mode::read_only;
    std::vector<double> weights;
    std::map<std::string, bool> flags;
    Json extra;
};

void test_schema() {
    const Json expected = *njson::parse(R"({
        "type": "object",
        "description": "Read a file",
        "properties": {
            "path": {"type": "string", "description": "Path of the file to read"},
            "limit": {"type": "integer", "minimum": 0},
            "mode": {"type": "string", "enum": ["read_only", "workspace_write"], "description": "Access mode"},
            "weights": {"type": "array", "items": {"type": "number"}},
            "flags": {"type": "object", "additionalProperties": {"type": "boolean"}},
            "extra": {}
        },
        "required": ["path", "weights", "flags", "extra"],
        "additionalProperties": false
    })");
    CHECK(njson::schema_of<ReadFileArgs>() == expected);

    CHECK(njson::schema_of<std::array<bool, 3>>().dump() ==
          R"({"type":"array","items":{"type":"boolean"},"minItems":3,"maxItems":3})");

    struct Empty {};
    CHECK(njson::schema_of<Empty>().dump() ==
          R"({"type":"object","properties":{},"required":[],"additionalProperties":false})");
    CHECK(njson::schema_of<Outer>()["properties"]["inner"]["properties"]["name"]["type"].as_string() == "string");
}

void test_pretty_dump() {
    const njson::Json j = *njson::parse(R"({"a":[1,{"b":null}],"empty":[{},[]],"s":"x\ny"})");
    CHECK(j.dump(2) == R"({
  "a": [
    1,
    {
      "b": null
    }
  ],
  "empty": [
    {},
    []
  ],
  "s": "x\ny"
})");
    CHECK(j.dump(0) == j.dump() && j.dump(-1) == j.dump());
    CHECK(*njson::parse(j.dump(4)) == j);
    CHECK(njson::Json(1).dump(2) == "1" && njson::Json(njson::JsonArray()).dump(2) == "[]");
}

struct Item {
    int x = 1;
    std::vector<int> list = {7};
};

struct CArrays {
    int pair[2];
    bool grid[2][3];
    char name[4] = "abc";
    Item items[2] = {{5, {5}}, {6, {6}}};
};

void test_c_arrays() {
    const std::string text =
        R"({"pair":[1,2],"grid":[[true,false,true],[false,true,false]],"name":"xy","items":[{"x":3,"list":[4]},{"x":1,"list":[7]}]})";
    auto a = njson::parse_as<CArrays>(text);
    CHECK(a && a->pair[1] == 2 && a->grid[1][1] && !a->grid[1][2] && std::string_view(a->name) == "xy");
    CHECK(a && njson::to_json(*a).dump() == text);

    // A missing array keeps its default. A present one replaces it, including the defaults of its elements.
    a = njson::parse_as<CArrays>(R"({"pair":[1,2],"grid":[[true,true,true],[true,true,true]]})");
    CHECK(a && std::string_view(a->name) == "abc" && a->items[1].x == 6);
    a = njson::parse_as<CArrays>(
        R"({"pair":[1,2],"grid":[[true,true,true],[true,true,true]],"items":[{},{"list":[]}]})");
    CHECK(a && a->items[0].x == 1 && a->items[0].list == std::vector{7} && a->items[1].list.empty());

    auto error = [](std::string_view member) {
        auto result = njson::parse_as<CArrays>(std::format(R"({{"pair":[1,2],{}}})", member));
        return result ? "" : result.error().message;
    };
    CHECK(error(R"("grid":[[true,true,true],[true]])") == "grid[1]: expected 3 elements, got 1");
    CHECK(error(R"("grid":[[true,true,true],[true,true,3]])") == "grid[1][2]: expected boolean");
    CHECK(error(R"("name":"abcd")").starts_with("grid: missing"));

    struct Name {
        char name[4];
    };
    auto name_error = [](std::string_view value) {
        auto result = njson::parse_as<Name>(std::format(R"({{"name":{}}})", value));
        return result ? "" : result.error().message;
    };
    CHECK(name_error(R"("abc")") == "" && name_error(R"("")") == "");
    CHECK(name_error(R"("abcd")") == "name: expected at most 3 bytes, got 4");
    CHECK(name_error(R"("a\u0000b")") == "name: null character in a char array");
    CHECK(name_error("1") == "name: expected string");
    const Name full = {{'a', 'b', 'c', 'd'}};  // no null character at the end
    CHECK(njson::to_json(full).dump() == R"({"name":"abcd"})");
    CHECK(njson::to_json("literal").dump() == R"("literal")");

    CHECK(
        njson::schema_of<CArrays>()["properties"]["grid"].dump() ==
        R"({"type":"array","items":{"type":"array","items":{"type":"boolean"},"minItems":3,"maxItems":3},"minItems":2,"maxItems":2})");
    CHECK(njson::schema_of<CArrays>()["properties"]["name"]["type"].as_string() == "string");
}

struct Base {
    [[= njson::Description("Identifier")]] int id;
    std::optional<std::string> note;
};
struct Mixin {
    bool on = true;
};
struct Middle : Base {
    int level;
};
struct[[= njson::Description("Derived")]] Derived : Middle, Mixin {
    std::string name;
};

void test_base_classes() {
    auto d = njson::parse_as<Derived>(R"({"name":"n","level":2,"id":1})");
    CHECK(d && d->id == 1 && d->level == 2 && d->on && d->name == "n" && !d->note);
    CHECK(d && njson::to_json(*d).dump() == R"({"id":1,"level":2,"on":true,"name":"n"})");

    d = njson::parse_as<Derived>(R"({"name":"n","level":2})");
    CHECK(!d && d.error().message == "id: missing required field");

    const auto expected = njson::parse(R"({
        "type": "object",
        "description": "Derived",
        "properties": {
            "id": {"type": "integer", "description": "Identifier"},
            "note": {"type": "string"},
            "level": {"type": "integer"},
            "on": {"type": "boolean"},
            "name": {"type": "string"}
        },
        "required": ["id", "level", "name"],
        "additionalProperties": false
    })");
    CHECK(njson::schema_of<Derived>() == expected);
}

struct BitFields {
    unsigned a : 3;
    int b : 3;
    bool c : 1;
    Mode mode : 2;
};

void test_bit_fields() {
    const std::string text = R"({"a":7,"b":-4,"c":true,"mode":"workspace_write"})";
    auto f = njson::parse_as<BitFields>(text);
    CHECK(f && f->a == 7 && f->b == -4 && f->c && f->mode == Mode::workspace_write);
    CHECK(f && njson::to_json(*f).dump() == text);
    f = njson::parse_as<BitFields>(R"({"a":8,"b":0,"c":true,"mode":"read_only"})");
    CHECK(!f && f.error().message == "a: value does not fit in the bit-field");
}

enum class Effort { low, extra_high[[= njson::Name("extra-high")]] };

struct Renamed {
    [[= njson::Name("class")]][[= njson::Description("Kind of item")]] std::string class_name;
    [[= njson::Name("x-id")]] std::optional<int> id;
    Effort effort = Effort::low;
};

void test_names() {
    const std::string text = R"({"class":"c","x-id":7,"effort":"extra-high"})";
    auto r = njson::parse_as<Renamed>(text);
    CHECK(r && r->class_name == "c" && r->id == 7 && r->effort == Effort::extra_high);
    CHECK(r && njson::to_json(*r).dump() == text);

    // The C++ name is not accepted, and errors show the JSON name
    r = njson::parse_as<Renamed>(R"({"class_name":"c"})");
    CHECK(!r && r.error().message == "class: missing required field");
    r = njson::parse_as<Renamed>(R"({"class":"c","x-id":"7"})");
    CHECK(!r && r.error().message == "x-id: expected integer");

    CHECK(njson::enum_to_string(Effort::extra_high) == "extra-high");
    CHECK(njson::enum_from_string<Effort>("extra-high") == Effort::extra_high);
    CHECK(!njson::enum_from_string<Effort>("extra_high"));

    const auto expected = njson::parse(R"({
        "type": "object",
        "properties": {
            "class": {"type": "string", "description": "Kind of item"},
            "x-id": {"type": "integer"},
            "effort": {"type": "string", "enum": ["low", "extra-high"]}
        },
        "required": ["class"],
        "additionalProperties": false
    })");
    CHECK(njson::schema_of<Renamed>() == expected);
}

// Functions in the namespace of a type that must not be called instead of the ones in njson
namespace lookup {
struct Point {
    int x;
};
enum class Color { red };
struct Shape {
    Point point;
    std::vector<Point> points;
    Color color;
};
std::string to_json(const Point&) { return "wrong"; }
std::string enum_to_string(Color) { return "wrong"; }
template <class... T>
bool read(const Json&, Point&, T&&...) {
    return false;
}
template <class... T>
bool replace(const Json&, Point&, T&&...) {
    return false;
}
}  // namespace lookup

void test_name_lookup() {
    const std::string text = R"({"point":{"x":1},"points":[{"x":2}],"color":"red"})";
    auto shape = njson::parse_as<lookup::Shape>(text);
    CHECK(shape && shape->point.x == 1 && shape->points[0].x == 2);
    CHECK(shape && njson::to_json(*shape).dump() == text);
    CHECK(to_json(lookup::Point{1}) == "wrong" && enum_to_string(lookup::Color::red) == "wrong");
    lookup::Point point{};
    CHECK(!read(Json(), point) && !replace(Json(), point));
}

}  // namespace

int main() {
    test_dom();
    test_writable_index();
    test_object();
    test_strings();
    test_utf8();
    test_numbers();
    test_grammar();
    test_errors();
    test_structs();
    test_struct_errors();
    test_enums();
    test_schema();
    test_pretty_dump();
    test_c_arrays();
    test_base_classes();
    test_bit_fields();
    test_names();
    test_name_lookup();
    std::println("{} checks, {} failed", checks, failures);
    return failures == 0 ? 0 : 1;
}
