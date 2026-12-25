# njson

[English](README.md) | 日本語

次の C++ のための、ごく小さな(nano)JSON ライブラリです。C++26 の静的リフレクションを使い、ヘッダ 1 つで動きます。

普通の構造体を、マクロも登録もなしで JSON と相互に変換できます。同じ構造体から、LLM の Tool Calling 用の JSON Schema も作れます。それ以外は最小限に抑え、ヘッダを上から下まで読めるようにしています。

> **C++26 と GCC 16 以降が前提です。** `-std=c++26 -freflection` を付けてコンパイルします。Clang は C++26 のリフレクションに未対応のため、まだ使えません。

## 最初の例

```cpp
#include <print>

#include "njson.hpp"

struct User {
  std::string name;
  std::vector<std::string> tags;
};

int main() {
  const std::string_view text = R"({"name": "Ann", "tags": ["x", "y"]})";

  // Read values directly from the JSON
  const njson::Json json = njson::parse(text).value_or(nullptr);
  std::println("{}", json["name"].as_string());  // Ann

  // Or convert it to a struct
  if (const auto user = njson::parse_as<User>(text)) {
    std::println("{}", user->tags[1]);  // y
  }
}
```

## 設計方針

| 領域 | 方針 |
| --- | --- |
| フォーマット | 純粋な JSON(RFC 8259)のみ |
| パフォーマンス | 標準ライブラリ(`std::from_chars` / `std::to_chars`)任せ。SIMD なし |
| エラー処理 | `std::expected` のみ。例外なし |
| 動的型(DOM) | `JsonObject`(vector ベースで順序を維持)と、安全なチェーンアクセス |
| 静的型(構造体) | C++26 リフレクションで `to_json` / `from_json` / `schema_of` を自動生成 |

ほかの形式(CBOR、YAML など)、JSON Pointer、JSON Patch、JMESPath には、あえて対応していません。それぞれの理由は[設計の判断(英語)](docs/design.md)にまとめています。

## 使い方

| 関数 | 変換元 | 変換先 |
| --- | --- | --- |
| `njson::parse(text)` | JSON 文字列 | `Json` |
| `json.dump()` | `Json` | JSON 文字列(`dump(2)` で空白 2 個ずつ字下げ) |
| `njson::parse_as<T>(text)` | JSON 文字列 | 構造体 `T` |
| `njson::from_json<T>(json)` | `Json` | 構造体 `T` |
| `njson::to_json(value)` | 構造体 | `Json` |
| `njson::schema_of<T>()` | 型 `T` | JSON Schema(`Json`) |

`parse`、`parse_as`、`from_json` は失敗することがあり、`std::expected` を返します。

### JSON を読む・作る

`parse` は、どんな JSON の値も入る `Json` を返します。ここでは `value_or(nullptr)` で、解析の失敗を null として扱っています。

```cpp
const njson::Json j = njson::parse(R"({"user": {"name": "Ann", "tags": ["x", "y"]}})").value_or(nullptr);

j["user"]["name"].as_string();     // "Ann"
j["user"]["tags"][1].as_string();  // "y"
j["nobody"]["name"].as_string();   // "" (missing keys and indexes give null)
j["nobody"].is_null();             // true

for (const njson::Json& tag : j["user"]["tags"].as_array()) {
  std::println("{}", tag.as_string());  // x, then y
}
for (const auto& [key, value] : j["user"].as_object()) {
  std::println("{}: {}", key, value.dump());  // name: "Ann", then tags: ["x","y"]
}
```

JSON を作るときは、`JsonObject` か空の `Json` から始めます。

```cpp
njson::Json message = njson::JsonObject{{"role", "user"}, {"content", "Hello"}};
message["content"] = "Hi";
message["meta"]["id"] = 7;
message.dump();  // {"role":"user","content":"Hi","meta":{"id":7}}
```

キーがないときの `operator[]` の動作は、`const` かどうかで変わります。

- `const Json` では null を返し、何も変更しません。読み取りにはこちらを使ってください。
- `const` でない `Json` では、読むだけでも、値が null のキーを追加します。

`operator[]` で配列が伸びることはありません。`const` でない `Json` で、範囲外の添字や型の違う値に書き込んでも、何も起きません。キーを追加すると、`std::vector` と同じように、そのオブジェクトのほかの値への参照は無効になります。

`as_*` は型が違うと空の値を返すので、区別が必要なときは `is_*` で確認してください。同じキーが複数あるときは、最後のものが優先されます。

### エラー

`parse` は `std::expected` を返します。中身は値か `ParseError` のどちらかなので、値を使う前に確認してください。構造体に読み込む `parse_as` と `from_json` も同じです。

```cpp
std::expected<njson::Json, njson::ParseError> json = njson::parse("[1, 2,, 3]");
if (!json) {
  const njson::ParseError& error = json.error();
  std::println("{}:{} {}", error.line, error.column, error.message);  // 1:7 unexpected character
}
```

### 構造体

`parse_as` で JSON 文字列を構造体に読み込み、`to_json` で JSON に戻します。

```cpp
enum class Mode { read_only, workspace_write };

struct ReadFile {
  std::string path;
  std::optional<int> limit;
  Mode mode = Mode::read_only;
};
```

```cpp
auto args = njson::parse_as<ReadFile>(R"({"path": "a.txt", "mode": "workspace_write"})");
if (args) {
  std::println("{}", args->path);                    // a.txt
  std::println("{}", njson::to_json(*args).dump());  // {"path":"a.txt","mode":"workspace_write"}
}
```

- `nullopt` の `std::optional` は JSON に出力しません。キーがなければ `nullopt` として読み込みます。
- 既定値のあるメンバは、キーがなければ既定値のままです。それ以外のメンバは、キーがないとエラーになります。
- enum は列挙子の名前で書き出します。組み合わせたフラグのように名前のない値は、数値で書き出します。読み込みでは、その enum に収まる数値をすべて受け付けるので、名前のある値に限りたい場合は値を確認してください。
- 構造体にないキーは無視します。

メンバに使える型は、`bool`、数値、`std::string`、enum、`std::optional`、`std::vector`、`std::array`、キーが文字列の `std::map` と `std::unordered_map`、ほかの構造体です。それ以外の値には `njson::Json` を使います。

JSON として正しくても構造体に合わない場合は、エラーの `line` と `column` が 0 になり、メッセージにメンバの名前が入ります。

```cpp
std::expected<ReadFile, njson::ParseError> args = njson::parse_as<ReadFile>(R"({"path": 1})");
if (!args) {
  std::println("{}", args.error().message);  // path: expected string
}
```

キーや enum の値が C++ の名前にできない場合は、`njson::Name` で JSON での名前を指定します。読み込み、書き出し、スキーマのすべてで使われます。

```cpp
enum class Effort { low, extra_high [[=njson::Name("extra-high")]] };

struct Options {
  [[=njson::Name("class")]] std::string class_name;
  Effort effort = Effort::low;
};

njson::to_json(Options{"a", Effort::extra_high}).dump();  // {"class":"a","effort":"extra-high"}
```

`from_json` は、ツール呼び出しの引数のように、JSON のほかの部分を見てから型を決めるときに使います。

```cpp
const njson::Json call = njson::parse(R"({"name": "read_file", "input": {"path": "a.txt"}})").value_or(nullptr);
if (call["name"] == "read_file") {
  auto args = njson::from_json<ReadFile>(call["input"]);
  if (args) std::println("{}", args->path);  // a.txt
}
```

enum と名前の変換だけを使うこともできます。

```cpp
njson::enum_to_string(Mode::read_only);      // "read_only" (std::optional<std::string_view>)
njson::enum_from_string<Mode>("read_only");  // Mode::read_only (std::optional<Mode>)
```

### Tool Calling 用の JSON Schema

```cpp
struct [[=njson::Description("Read a file")]] ReadFileArgs {
  [[=njson::Description("Path of the file to read")]] std::string path;
  std::optional<int> limit;
};
```

```cpp
njson::schema_of<ReadFileArgs>().dump();
```

結果は次のとおりです(読みやすいように整形しています)。

```json
{
  "type": "object",
  "description": "Read a file",
  "properties": {
    "path": {"type": "string", "description": "Path of the file to read"},
    "limit": {"type": "integer"}
  },
  "required": ["path"],
  "additionalProperties": false
}
```

### 実用例: LLM のエージェントループ

[`examples/chat_completion.cpp`](examples/chat_completion.cpp) は、ここまでの機能を Chat Completions API(OpenAI 形式)と組み合わせた例です。用意した応答を使うので、ネットワークなしで動きます。

- `schema_of` でツールを説明し、`to_json` でリクエストを組み立てる
- チェーンアクセスで API のエラーを確認してから、`from_json` で応答を読む
- 文字列の中に JSON として入っているツールの引数を、`parse_as` で読む
- モデルのメッセージは `Json` のまま履歴に入れ、読まない項目もそのまま送り返す
- 引数の誤りは文字列でモデルに返し、やり直せるようにする

ストリーミングの応答なら、たいていはチェーンアクセスだけで足ります。

```cpp
// One "data:" line of a streamed response. Chunks without text give an empty string.
const njson::Json chunk = njson::parse(R"({"choices": [{"delta": {"content": "Hel"}}]})").value_or(nullptr);
std::print("{}", chunk["choices"][0]["delta"]["content"].as_string());  // Hel
```

### 制限

- 解析できる入れ子は 64 段までです。`dump()` に制限はありません。
- 文字列は UTF-8 です。不正なバイトは解析時にエラーになり、`dump()` では 1 バイトごとに U+FFFD(�)へ置き換えます。
- NaN と無限大は `null` として書き出します。
- 基底クラスも普通の構造体である必要があります。基底クラスのメンバは、同じ JSON オブジェクトの先頭に並びます。
- `char` の配列は文字列として扱います。それ以外の C 配列は、`std::array` と同じく要素数の一致が必要です。
- 再帰する構造体のスキーマ生成は、コンパイルエラーになります。
- Clang 23 は C++26 のリフレクションに対応していないため、コンパイルできません。

## ほかの CMake プロジェクトから使う

```cmake
add_subdirectory(njson)  # or find_package(njson 0.1 REQUIRED) after installing it
target_link_libraries(my_app PRIVATE njson::njson)
```

インストールするには、このリポジトリで次を実行します。

```sh
cmake -B build -DCMAKE_CXX_COMPILER=g++-16 -DNJSON_BUILD_TESTS=OFF
cmake --install build --prefix ~/.local  # then pass -DCMAKE_PREFIX_PATH=$HOME/.local to your project
```

単一ヘッダなので、`include/njson.hpp` をコピーし、`-std=c++26 -freflection` を付けてコンパイルする方法でも使えます。

## ビルドとテスト

GCC 16 以降と CMake 3.25 以降が必要です。

```sh
cmake -B build -DCMAKE_CXX_COMPILER=g++-16
cmake --build build
ctest --test-dir build --output-on-failure
```

テストには [GoogleTest](https://github.com/google/googletest) を使います。インストール済みのものがあればそれを使い、なければダウンロードします。一部だけ実行するには `build/njson_test --gtest_filter='Struct.*'` とします。

## 整形

コミットの前に clang-format(18 以降)で整形してください。スタイルは `.clang-format` にあります。

```sh
cmake --build build -t format        # ソースを整形する
cmake --build build -t format-check  # 確認だけ行い、未整形があれば失敗する
```

これらのターゲットは、CMake の設定時に clang-format が見つかった場合だけ作られます。

## ライセンス

MIT です。[LICENSE](LICENSE) を参照してください。

---

*n は next の n、そして nano の n です。*
