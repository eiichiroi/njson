// Tests for njson.hpp, using GoogleTest. See "Build and test" in the README.
#include "njson.hpp"

#include <gtest/gtest.h>

// Shows values as JSON when a check fails
namespace njson {
void PrintTo(const Json& j, std::ostream* out) { *out << j.dump(); }
}  // namespace njson

namespace {

using njson::Json;
using njson::JsonArray;
using njson::JsonObject;

bool accepts(std::string_view text) { return njson::parse(text).has_value(); }
bool rejects(std::string_view text) { return !accepts(text); }
std::string roundtrip(std::string_view text) {
    auto j = njson::parse(text);
    return j ? j->dump() : "error: " + j.error().message;
}
// Position of the error as "line:column"
std::string error_position(std::string_view text) {
    auto j = njson::parse(text);
    return j ? "no error" : std::format("{}:{}", j.error().line, j.error().column);
}

// ── DOM ──
TEST(Dom, Read) {
    const Json j = *njson::parse(R"({"a":{"b":"hello"},"list":[10,20],"t":true,"x":2.5})");
    EXPECT_EQ(j["a"]["b"].as_string(), "hello");
    EXPECT_EQ(j["list"][1].as_int(), 20);
    EXPECT_TRUE(j["t"].as_bool());
    EXPECT_EQ(j["x"].as_double(), 2.5);
    EXPECT_EQ(j["list"][0].as_double(), 10.0);

    // Following missing keys, missing indexes or wrong types gives null
    EXPECT_TRUE(j["none"].is_null());
    EXPECT_EQ(j["none"]["b"]["c"].as_string(), "");
    EXPECT_TRUE(j["list"][2].is_null());
    EXPECT_TRUE(j["list"][-1].is_null());
    EXPECT_TRUE(j["list"]["key"].is_null());
    EXPECT_TRUE(j["a"][0].is_null());
    EXPECT_TRUE(j["t"]["x"][3].is_null());
    EXPECT_EQ(j["a"].as_int(), 0);
    EXPECT_FALSE(j["a"].as_bool());
    EXPECT_TRUE(j["a"].as_array().empty());
}

TEST(Dom, Build) {
    Json built = JsonObject{{"n", nullptr}, {"b", false}, {"i", -5}, {"s", "x"}, {"l", JsonArray{1, "two"}}};
    EXPECT_EQ(built.dump(), R"({"n":null,"b":false,"i":-5,"s":"x","l":[1,"two"]})");
    built.get_if<JsonObject>()->set("i", 6);
    EXPECT_EQ(built["i"], 6);
    EXPECT_EQ(built.get_if<JsonArray>(), nullptr);

    const char* missing = nullptr;
    EXPECT_TRUE(Json(missing).is_null());
    EXPECT_TRUE(njson::to_json(missing).is_null());
}

TEST(Dom, WritableIndex) {
    Json j;
    j["user"]["name"] = "Ann";  // null becomes an object at each level
    j["count"] = 1;
    j["count"] = 2;
    j["list"] = JsonArray{1, 2};
    j["list"][1] = "two";
    EXPECT_EQ(j.dump(), R"({"user":{"name":"Ann"},"count":2,"list":[1,"two"]})");

    // Reading adds a missing key, unless the Json is const
    EXPECT_TRUE(j["missing"].is_null());
    EXPECT_NE(j.as_object().find("missing"), nullptr);
    const Json& view = j;
    EXPECT_TRUE(view["other"]["deep"].is_null());
    EXPECT_EQ(j.as_object().find("other"), nullptr);

    // Type mismatches and missing indexes change nothing
    const Json before = j;
    EXPECT_TRUE(j["count"]["x"].is_null());
    j["count"]["x"] = 1;
    j["count"]["x"]["y"] = 1;
    j["count"][0] = 1;
    j["list"]["key"] = 1;
    j["list"][2] = 1;
    j["list"][-1] = 1;
    EXPECT_EQ(j, before);
    EXPECT_TRUE(j["count"]["x"].is_null());  // nothing is left over from the ignored writes

    // The last of duplicate keys is the one that is written
    Json twice = *njson::parse(R"({"k":1,"k":2})");
    twice["k"] = 3;
    EXPECT_EQ(twice.dump(), R"({"k":1,"k":3})");

    // Adding a key moves the other values, so the right side must be copied first
    const std::string text(100, 'x');
    Json copy = JsonObject{{"old", text}};
    copy["new"] = copy["old"];
    EXPECT_EQ(copy["new"].as_string(), text);
    EXPECT_EQ(copy["old"].as_string(), text);
    copy["moved"] = std::move(copy["old"]);
    EXPECT_EQ(copy["moved"].as_string(), text);
    copy["text"] = copy["new"].as_string();
    EXPECT_EQ(copy["text"].as_string(), text);
    copy["self"] = copy;
    EXPECT_EQ(copy["self"]["new"].as_string(), text);
    copy = copy["self"]["new"];  // replace a value with a part of itself
    EXPECT_EQ(copy.as_string(), text);
}

TEST(Dom, ObjectKeys) {
    EXPECT_EQ(roundtrip(R"({"z":1,"a":2,"m":3})"), R"({"z":1,"a":2,"m":3})");
    EXPECT_EQ((*njson::parse(R"({"k":1,"other":0,"k":2})"))["k"].as_int(), 2);

    struct K {
        int k;
    };
    EXPECT_EQ(njson::parse_as<K>(R"({"k":1,"k":2})")->k, 2);
    EXPECT_EQ((njson::parse_as<std::map<std::string, int>>(R"({"k":1,"k":2})")->at("k")), 2);

    const Json pairs = JsonObject(std::vector<JsonObject::Member>{{"k", 1}, {"k", 2}});
    EXPECT_EQ(pairs.dump(), R"({"k":1,"k":2})");
    EXPECT_EQ(pairs["k"], 2);

    JsonObject o;
    o.set("b", 1);
    o.set("a", 2);
    o.set("b", 3);
    EXPECT_EQ(Json(o).dump(), R"({"b":3,"a":2})");
    EXPECT_EQ(o.find("zz"), nullptr);
}

// ── RFC 8259 ──
TEST(Parse, Strings) {
    EXPECT_EQ(njson::parse(R"("\u20ac\u00e9\u0041")")->as_string(), "€éA");
    EXPECT_EQ(njson::parse(R"("\uD83D\uDE00")")->as_string(), "😀");
    EXPECT_EQ(njson::parse(R"("\ud800\udc00")")->as_string(), "\U00010000");
    EXPECT_EQ(njson::parse(R"("\uDBFF\uDFFF")")->as_string(), "\U0010FFFF");
    EXPECT_EQ(njson::parse(R"("\"\\\/\b\f\n\r\t")")->as_string(), "\"\\/\b\f\n\r\t");
    EXPECT_EQ(njson::parse(R"("a\u0000b")")->as_string(), std::string("a\0b", 3));
    EXPECT_TRUE(rejects(R"("\uD83D")"));
    EXPECT_TRUE(rejects(R"("\uD83Dx")"));
    EXPECT_TRUE(rejects(R"("\uD83D\n")"));
    EXPECT_TRUE(rejects(R"("\uD83D\u0041")"));
    EXPECT_TRUE(rejects(R"("\uDE00")"));
    EXPECT_TRUE(rejects(R"("\u12")"));
    EXPECT_TRUE(rejects(R"("\u12G4")"));
    EXPECT_TRUE(rejects(R"("\u-123")"));
    EXPECT_TRUE(rejects(R"("\u+123")"));
    EXPECT_TRUE(rejects("\"\\u12"));
    EXPECT_TRUE(rejects(R"("\x41")"));
    EXPECT_TRUE(rejects("\"\\"));
    EXPECT_TRUE(rejects("\"a\nb\""));
    EXPECT_TRUE(rejects(std::string_view("\"a\0b\"", 5)));
    EXPECT_TRUE(rejects("\"abc"));

    EXPECT_EQ(Json("\"\\/\b\f\n\r\t\x01\x1f\x7fé€").dump(), "\"\\\"\\\\/\\b\\f\\n\\r\\t\\u0001\\u001f\x7fé€\"");
    for (int c = 0; c < 0x20; ++c) {
        const std::string s(1, static_cast<char>(c));
        EXPECT_EQ(njson::parse(Json(s).dump())->as_string(), s);
    }
}

TEST(Parse, Utf8) {
    // Smallest and largest character of each length, and around the surrogates
    for (std::string ok :
         {"\x7f", "\u0080", "\u07ff", "\u0800", "\ud7ff", "\ue000", "\uffff", "\U00010000", "\U0010ffff"}) {
        EXPECT_EQ(njson::parse('"' + ok + '"')->as_string(), ok);
        EXPECT_EQ(Json(ok).dump(), '"' + ok + '"');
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
        EXPECT_TRUE(rejects('"' + input + '"'));
        EXPECT_TRUE(rejects("{\"" + input + "\":1}"));
        EXPECT_EQ(Json("a" + input + "\u20ac").dump(), "\"a" + output + "\u20ac\"");
        EXPECT_TRUE(accepts(Json(JsonObject{{input, input}}).dump()));
    }
    EXPECT_EQ(njson::parse("[\"\u20ac\",\n\"\u20ac\xff\"]").error().message, "invalid UTF-8 in string");
    EXPECT_EQ(error_position("[\"\u20ac\",\n\"\u20ac\xff\"]"), "2:3");
}

TEST(Parse, Numbers) {
    for (auto ok : {"0", "-0", "10", "-1", "0.5", "1.25e3", "1E+2", "1e-2", "0e0"}) EXPECT_TRUE(accepts(ok)) << ok;
    for (auto ng : {"01", "-01", "+1", ".5", "1.", "-", "1e", "1e+", "0x10", "1_000", "NaN", "Infinity", "-Infinity",
                    "1.e2", "--1", "1 2"})
        EXPECT_TRUE(rejects(ng)) << ng;
    EXPECT_EQ(roundtrip("9223372036854775807"), "9223372036854775807");
    EXPECT_EQ(roundtrip("-9223372036854775808"), "-9223372036854775808");
    EXPECT_EQ(roundtrip("18446744073709551615"), "18446744073709551615");
    EXPECT_EQ(njson::parse("18446744073709551616")->as_double(), 0x1p64);
    EXPECT_EQ(roundtrip("0.1"), "0.1");
    EXPECT_EQ(roundtrip("1.0"), "1.0");
    EXPECT_EQ(roundtrip("-0.0"), "-0.0");
    EXPECT_TRUE(rejects("1e400"));
    for (double d : {5e-324, -1.7976931348623157e308, 1.0 / 3, 1e23, 123456789012345680.0})
        EXPECT_EQ(njson::parse(Json(d).dump())->as_double(), d);
    EXPECT_EQ(Json(std::numeric_limits<double>::infinity()).dump(), "null");
    EXPECT_EQ(Json(std::nan("")).dump(), "null");
}

TEST(Parse, Grammar) {
    EXPECT_TRUE(accepts(" \t\r\n[ 1 , { \"a\" : [ ] } , { } ] \n"));
    for (auto ng : {"",    " ",       "[1,]",     "[,1]",       "[1 2]",   "[",       "[1",
                    "{",   "{\"a\"}", "{\"a\":}", "{\"a\":1,}", "{a:1}",   "{'a':1}", "{\"a\":1 \"b\":2}",
                    "tru", "nulll",   "True",     "[1]]",       "// c\n1", "\f1",     "\u00a01"})
        EXPECT_TRUE(rejects(ng)) << ng;
    EXPECT_TRUE(rejects(std::string_view("1\0", 2)));

    auto arrays = [](int n) { return std::string(n, '[') + std::string(n, ']'); };
    EXPECT_EQ(njson::max_depth, 64);
    EXPECT_TRUE(accepts(arrays(64)));
    EXPECT_TRUE(rejects(arrays(65)));
    EXPECT_TRUE(rejects(std::string(1'000'000, '[')));
    std::string objects;
    for (int i = 0; i < 65; ++i) objects += "{\"a\":";
    EXPECT_EQ(njson::parse(objects).error().message, "nesting too deep");
    std::string siblings = "[" + arrays(63);  // siblings do not add to the depth
    for (int i = 0; i < 100; ++i) siblings += "," + arrays(63);
    EXPECT_TRUE(accepts(siblings + "]"));
}

TEST(Parse, ErrorPosition) {
    EXPECT_EQ(error_position(""), "1:1");
    EXPECT_EQ(error_position("[1,\n  2,\n  x]"), "3:3");
    EXPECT_EQ(error_position("{\"a\" 1}"), "1:6");
    EXPECT_EQ(error_position("[\"é€😀\", x]"), "1:9");  // columns count characters, not bytes
    EXPECT_EQ(error_position("[1] 2"), "1:5");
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

TEST(Struct, RoundTrip) {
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
    EXPECT_EQ(text, R"({"flag":true,"small":-128,"big":18446744073709551615,"ratio":0.5,"mode":"workspace_write",)"
                    R"("inner":{"name":"i","values":[1,2]},"inners":[{"name":"j","values":[]}],"scores":{"s":1.5},)"
                    R"("extra":{"name":"e","values":[9]},"any":[1,null],"retries":7})");
    EXPECT_EQ(njson::parse_as<Outer>(text), o);
    EXPECT_EQ(njson::from_json<Outer>(njson::to_json(o)), o);
}

TEST(Struct, Defaults) {
    struct Defaults {
        int retries = 3;
        std::optional<int> limit;
    };
    auto d = njson::parse_as<Defaults>("{\"unknown\":[]}");
    ASSERT_TRUE(d) << d.error().message;
    EXPECT_EQ(d->retries, 3);
    EXPECT_FALSE(d->limit);
    d = njson::parse_as<Defaults>(R"({"retries":4,"limit":5})");
    ASSERT_TRUE(d) << d.error().message;
    EXPECT_EQ(d->retries, 4);
    EXPECT_EQ(d->limit, 5);
    d = njson::parse_as<Defaults>(R"({"limit":null})");
    ASSERT_TRUE(d) << d.error().message;
    EXPECT_FALSE(d->limit);
    EXPECT_EQ(njson::to_json(Defaults{}).dump(), R"({"retries":3})");
}

TEST(Struct, OptionalWithDefault) {
    // A missing key means nullopt even for an optional with a default, so nullopt survives a round trip.
    struct OptionalDefault {
        std::optional<int> a = 5;
    };
    EXPECT_FALSE(njson::parse_as<OptionalDefault>("{}")->a);
    EXPECT_FALSE(njson::parse_as<OptionalDefault>(R"({"a":null})")->a);
    EXPECT_EQ(njson::parse_as<OptionalDefault>(R"({"a":6})")->a, 6);
    EXPECT_FALSE(njson::from_json<OptionalDefault>(njson::to_json(OptionalDefault{std::nullopt}))->a);
}

TEST(Struct, Arrays) {
    struct Arrays {
        std::array<int, 2> pair;
        std::array<Inner, 1> inners;
    };
    const std::string arrays = R"({"pair":[1,2],"inners":[{"name":"x","values":[3]}]})";
    auto a = njson::parse_as<Arrays>(arrays);
    ASSERT_TRUE(a) << a.error().message;
    EXPECT_EQ(a->pair, (std::array{1, 2}));
    EXPECT_EQ(a->inners[0].values, std::vector{3});
    EXPECT_EQ(njson::to_json(*a).dump(), arrays);
    EXPECT_TRUE((njson::parse_as<std::array<int, 0>>("[]").has_value()));
}

TEST(Struct, UnorderedMap) {
    // The order of the keys is not fixed, so compare the values and not the text
    using Counts = std::unordered_map<std::string, int>;
    const Counts counts = {{"a", 1}, {"b", 2}, {"c", 3}};
    EXPECT_EQ(njson::from_json<Counts>(njson::to_json(counts)), counts);
    EXPECT_EQ(njson::parse_as<Counts>(R"({"a":1,"b":2,"c":3})"), counts);
    EXPECT_EQ(njson::schema_of<Counts>().dump(), R"({"type":"object","additionalProperties":{"type":"integer"}})");
}

TEST(Struct, Vectors) {
    EXPECT_EQ(njson::to_json(std::vector<bool>{true, false}).dump(), "[true,false]");
    EXPECT_EQ(njson::parse_as<std::vector<bool>>("[true,false]"), (std::vector<bool>{true, false}));
    EXPECT_EQ(njson::to_json(std::vector<std::optional<int>>{1, std::nullopt}).dump(), "[1,null]");
}

TEST(Struct, Errors) {
    auto message = [](auto result) { return result ? std::string("success") : result.error().message; };
    EXPECT_EQ(message(njson::parse_as<Inner>(R"({"values":[]})")), "name: missing required field");
    EXPECT_EQ(message(njson::parse_as<Inner>(R"({"name":"a","values":[1,"x"]})")), "values[1]: expected integer");
    EXPECT_EQ(message(njson::parse_as<std::vector<Inner>>(R"([{"name":1,"values":[]}])")), "[0].name: expected string");
    EXPECT_EQ(message(njson::parse_as<Inner>("[]")), "expected object");
    using Pair = std::array<int, 2>;
    EXPECT_EQ(message(njson::parse_as<Pair>("[1]")), "expected 2 elements, got 1");
    EXPECT_EQ(message(njson::parse_as<Pair>("[1,2,3]")), "expected 2 elements, got 3");
    EXPECT_EQ(message(njson::parse_as<Pair>("[1,true]")), "[1]: expected integer");
    EXPECT_EQ(message(njson::parse_as<Pair>("{}")), "expected array");
    EXPECT_EQ(njson::parse_as<std::int8_t>("127"), 127);
    EXPECT_FALSE(njson::parse_as<std::int8_t>("128"));
    EXPECT_FALSE(njson::parse_as<unsigned>("-1"));
    EXPECT_EQ(njson::parse_as<int>("1e2"), 100);
    EXPECT_EQ(njson::parse_as<std::uint64_t>("1e19"), 10000000000000000000u);
    EXPECT_FALSE(njson::parse_as<std::uint64_t>("1e20"));
    EXPECT_FALSE(njson::parse_as<std::int64_t>("1e19"));
    EXPECT_FALSE(njson::parse_as<int>("1.5"));
    EXPECT_FALSE(njson::parse_as<std::int64_t>("9223372036854775808"));
    EXPECT_FALSE(njson::parse_as<float>("1e300"));
    EXPECT_FALSE(njson::parse_as<bool>("1"));
    EXPECT_FALSE(njson::parse_as<int>("null"));
    auto syntax = njson::parse_as<Inner>("{\n\"name\": }");
    ASSERT_FALSE(syntax);
    EXPECT_EQ(syntax.error().line, 2);
    EXPECT_EQ(syntax.error().column, 9);
}

TEST(Enum, NamesAndNumbers) {
    EXPECT_EQ(njson::enum_to_string(Mode::read_only), "read_only");
    EXPECT_EQ(njson::enum_from_string<Mode>("workspace_write"), Mode::workspace_write);
    EXPECT_FALSE(njson::enum_from_string<Mode>("nope"));
    EXPECT_FALSE(njson::enum_to_string(static_cast<Mode>(99)));
    EXPECT_EQ(njson::to_json(static_cast<Mode>(99)).dump(), "99");
    EXPECT_EQ(njson::parse_as<Mode>("\"nope\"").error().message, "unknown enum value 'nope'");
    EXPECT_EQ(njson::parse_as<Mode>("99"), static_cast<Mode>(99));
    EXPECT_EQ(njson::parse_as<Mode>("0"), Mode::read_only);
    EXPECT_FALSE(njson::parse_as<Mode>("1.5"));
    EXPECT_FALSE(njson::parse_as<Mode>("2147483648"));
    EXPECT_FALSE(njson::parse_as<Mode>("true"));
    EXPECT_FALSE(njson::parse_as<Mode>("null"));
}

TEST(Enum, UnderlyingTypes) {
    enum class Small : std::int8_t { a };
    EXPECT_EQ(njson::parse_as<Small>("-128"), static_cast<Small>(-128));
    EXPECT_EQ(njson::to_json(static_cast<Small>(-128)).dump(), "-128");
    EXPECT_FALSE(njson::parse_as<Small>("128"));

    enum class Big : std::uint64_t { a };
    EXPECT_EQ(njson::to_json(static_cast<Big>(18446744073709551615u)).dump(), "18446744073709551615");
    EXPECT_EQ(njson::parse_as<Big>("18446744073709551615"), static_cast<Big>(18446744073709551615u));
    EXPECT_FALSE(njson::parse_as<Big>("-1"));

    enum class Letter : char { a = 'a' };
    EXPECT_EQ(njson::to_json(static_cast<Letter>('b')).dump(), "98");
    EXPECT_EQ(njson::parse_as<Letter>("98"), static_cast<Letter>('b'));

    enum class Switch : bool { off, on };
    EXPECT_EQ(njson::parse_as<Switch>("1"), Switch::on);
    EXPECT_FALSE(njson::parse_as<Switch>("2"));
}

TEST(Enum, Flags) {
    enum Flags : unsigned { read = 1, write = 2 };
    struct File {
        Flags flags;
    };
    const File file{static_cast<Flags>(read | write)};
    EXPECT_EQ(njson::to_json(file).dump(), R"({"flags":3})");
    EXPECT_EQ(njson::from_json<File>(njson::to_json(file))->flags, file.flags);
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

TEST(Schema, AllTypes) {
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
    EXPECT_EQ(njson::schema_of<ReadFileArgs>(), expected);

    EXPECT_EQ((njson::schema_of<std::array<bool, 3>>().dump()),
              R"({"type":"array","items":{"type":"boolean"},"minItems":3,"maxItems":3})");

    struct Empty {};
    EXPECT_EQ(njson::schema_of<Empty>().dump(),
              R"({"type":"object","properties":{},"required":[],"additionalProperties":false})");
    EXPECT_EQ(njson::schema_of<Outer>()["properties"]["inner"]["properties"]["name"]["type"].as_string(), "string");
}

TEST(Dump, Indent) {
    const njson::Json j = *njson::parse(R"({"a":[1,{"b":null}],"empty":[{},[]],"s":"x\ny"})");
    EXPECT_EQ(j.dump(2), R"({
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
    EXPECT_EQ(j.dump(0), j.dump());
    EXPECT_EQ(j.dump(-1), j.dump());
    EXPECT_EQ(*njson::parse(j.dump(4)), j);
    EXPECT_EQ(njson::Json(1).dump(2), "1");
    EXPECT_EQ(njson::Json(njson::JsonArray()).dump(2), "[]");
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

TEST(Struct, CArrays) {
    const std::string text =
        R"({"pair":[1,2],"grid":[[true,false,true],[false,true,false]],"name":"xy","items":[{"x":3,"list":[4]},{"x":1,"list":[7]}]})";
    auto a = njson::parse_as<CArrays>(text);
    ASSERT_TRUE(a) << a.error().message;
    EXPECT_EQ(a->pair[1], 2);
    EXPECT_TRUE(a->grid[1][1]);
    EXPECT_FALSE(a->grid[1][2]);
    EXPECT_EQ(std::string_view(a->name), "xy");
    EXPECT_EQ(njson::to_json(*a).dump(), text);

    // A missing array keeps its default. A present one replaces it, including the defaults of its elements.
    a = njson::parse_as<CArrays>(R"({"pair":[1,2],"grid":[[true,true,true],[true,true,true]]})");
    ASSERT_TRUE(a) << a.error().message;
    EXPECT_EQ(std::string_view(a->name), "abc");
    EXPECT_EQ(a->items[1].x, 6);
    a = njson::parse_as<CArrays>(
        R"({"pair":[1,2],"grid":[[true,true,true],[true,true,true]],"items":[{},{"list":[]}]})");
    ASSERT_TRUE(a) << a.error().message;
    EXPECT_EQ(a->items[0].x, 1);
    EXPECT_EQ(a->items[0].list, std::vector{7});
    EXPECT_TRUE(a->items[1].list.empty());

    auto error = [](std::string_view member) {
        auto result = njson::parse_as<CArrays>(std::format(R"({{"pair":[1,2],{}}})", member));
        return result ? "" : result.error().message;
    };
    EXPECT_EQ(error(R"("grid":[[true,true,true],[true]])"), "grid[1]: expected 3 elements, got 1");
    EXPECT_EQ(error(R"("grid":[[true,true,true],[true,true,3]])"), "grid[1][2]: expected boolean");
    EXPECT_TRUE(error(R"("name":"abcd")").starts_with("grid: missing"));
}

TEST(Struct, CharArrays) {
    struct Name {
        char name[4];
    };
    auto name_error = [](std::string_view value) {
        auto result = njson::parse_as<Name>(std::format(R"({{"name":{}}})", value));
        return result ? "" : result.error().message;
    };
    EXPECT_EQ(name_error(R"("abc")"), "");
    EXPECT_EQ(name_error(R"("")"), "");
    EXPECT_EQ(name_error(R"("abcd")"), "name: expected at most 3 bytes, got 4");
    EXPECT_EQ(name_error(R"("a\u0000b")"), "name: null character in a char array");
    EXPECT_EQ(name_error("1"), "name: expected string");
    const Name full = {{'a', 'b', 'c', 'd'}};  // no null character at the end
    EXPECT_EQ(njson::to_json(full).dump(), R"({"name":"abcd"})");
    EXPECT_EQ(njson::to_json("literal").dump(), R"("literal")");

    EXPECT_EQ(
        njson::schema_of<CArrays>()["properties"]["grid"].dump(),
        R"({"type":"array","items":{"type":"array","items":{"type":"boolean"},"minItems":3,"maxItems":3},"minItems":2,"maxItems":2})");
    EXPECT_EQ(njson::schema_of<CArrays>()["properties"]["name"]["type"].as_string(), "string");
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

TEST(Struct, BaseClasses) {
    auto d = njson::parse_as<Derived>(R"({"name":"n","level":2,"id":1})");
    ASSERT_TRUE(d) << d.error().message;
    EXPECT_EQ(d->id, 1);
    EXPECT_EQ(d->level, 2);
    EXPECT_TRUE(d->on);
    EXPECT_EQ(d->name, "n");
    EXPECT_FALSE(d->note);
    EXPECT_EQ(njson::to_json(*d).dump(), R"({"id":1,"level":2,"on":true,"name":"n"})");

    d = njson::parse_as<Derived>(R"({"name":"n","level":2})");
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().message, "id: missing required field");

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
    EXPECT_EQ(njson::schema_of<Derived>(), expected);
}

struct BitFields {
    unsigned a : 3;
    int b : 3;
    bool c : 1;
    Mode mode : 2;
};

TEST(Struct, BitFields) {
    const std::string text = R"({"a":7,"b":-4,"c":true,"mode":"workspace_write"})";
    auto f = njson::parse_as<BitFields>(text);
    ASSERT_TRUE(f) << f.error().message;
    EXPECT_EQ(f->a, 7);
    EXPECT_EQ(f->b, -4);
    EXPECT_TRUE(f->c);
    EXPECT_EQ(f->mode, Mode::workspace_write);
    EXPECT_EQ(njson::to_json(*f).dump(), text);
    f = njson::parse_as<BitFields>(R"({"a":8,"b":0,"c":true,"mode":"read_only"})");
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().message, "a: value does not fit in the bit-field");
}

enum class Effort { low, extra_high[[= njson::Name("extra-high")]] };

struct Renamed {
    [[= njson::Name("class")]][[= njson::Description("Kind of item")]] std::string class_name;
    [[= njson::Name("x-id")]] std::optional<int> id;
    Effort effort = Effort::low;
};

TEST(Annotation, Name) {
    const std::string text = R"({"class":"c","x-id":7,"effort":"extra-high"})";
    auto r = njson::parse_as<Renamed>(text);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r->class_name, "c");
    EXPECT_EQ(r->id, 7);
    EXPECT_EQ(r->effort, Effort::extra_high);
    EXPECT_EQ(njson::to_json(*r).dump(), text);

    // The C++ name is not accepted, and errors show the JSON name
    r = njson::parse_as<Renamed>(R"({"class_name":"c"})");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().message, "class: missing required field");
    r = njson::parse_as<Renamed>(R"({"class":"c","x-id":"7"})");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().message, "x-id: expected integer");

    EXPECT_EQ(njson::enum_to_string(Effort::extra_high), "extra-high");
    EXPECT_EQ(njson::enum_from_string<Effort>("extra-high"), Effort::extra_high);
    EXPECT_FALSE(njson::enum_from_string<Effort>("extra_high"));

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
    EXPECT_EQ(njson::schema_of<Renamed>(), expected);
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

TEST(Struct, IgnoresUserFunctionsWithTheSameName) {
    const std::string text = R"({"point":{"x":1},"points":[{"x":2}],"color":"red"})";
    auto shape = njson::parse_as<lookup::Shape>(text);
    ASSERT_TRUE(shape) << shape.error().message;
    EXPECT_EQ(shape->point.x, 1);
    EXPECT_EQ(shape->points[0].x, 2);
    EXPECT_EQ(njson::to_json(*shape).dump(), text);
    EXPECT_EQ(to_json(lookup::Point{1}), "wrong");
    EXPECT_EQ(enum_to_string(lookup::Color::red), "wrong");
    lookup::Point point{};
    EXPECT_FALSE(read(Json(), point));
    EXPECT_FALSE(replace(Json(), point));
}

}  // namespace
