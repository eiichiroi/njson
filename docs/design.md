# Design decisions

This page records why njson works the way it does. How it works is in the header, which is meant to be read from top to
bottom. Update this page when a decision changes, not when the code does.

## Goals

njson is made for programs that talk to LLM APIs: build a request, read the response, describe tools with JSON Schema,
and check the arguments that the model sends. When two goals conflict, the earlier one wins.

1. Do not lose or change data silently, apart from the exceptions listed on this page
2. Small enough to read in one sitting
3. Short code for the user
4. Speed

## Errors

**Errors are values (`std::expected`), not exceptions.** Wrong JSON from a model is a normal event, not an exceptional
one. The caller usually turns the message into text and sends it back, so that the model can try again. This is also why
mapping errors carry a path, as in `items[1].name: expected string`.

**Only the first error is reported.** Collecting all of them would complicate every function that reads a value.

## Dynamic values

**Objects are a vector of pairs in insertion order.** API objects have few keys, so a linear search is fast enough, and
keeping the order makes the output predictable. To look up many keys in a large object, read it into a
`std::unordered_map`.

**Duplicate keys are kept, and lookup returns the last one.** RFC 8259 leaves this open. Most parsers use the last one.

**Reading through a const `Json` never fails.** A missing key or a wrong type gives null, so `j["a"][0]["b"]` needs no
checks in between. Use `is_*` or `get_if` where the difference matters.

**`operator[]` on a non-const `Json` adds a missing key, as `std::map` does.** This keeps building JSON short. Arrays do
not grow this way, because one wrong index could allocate any amount of memory. Use a const `Json` to read without
changes.

**Integers are stored as `std::int64_t`, or `std::uint64_t` when they do not fit.** Storing every number as `double`
would change large ids. Integers beyond 64 bits become `double`, which is an approximation.

## Text

**Invalid UTF-8 is an error when parsing, and becomes U+FFFD when writing.** Bad input should be found early. Output
must always be valid JSON, even when a string holds bytes from a file or a command, and `dump()` has no way to report an
error.

**NaN and infinity are written as `null`**, because JSON has no form for them.

**Nesting is limited to 64 levels when parsing.** The parser is recursive, and deeply nested input could otherwise
overflow the stack.

## Structs

**Reflection only, with no macros or registration.** This is the reason for requiring C++26 and GCC 16. A fallback for
older compilers would need a second way to describe structs, and would double what there is to learn.

**A `std::optional` without a key is always `nullopt`, even if the member has a default value.** `nullopt` is written by
leaving out the key, so anything else would change the value when it is read back.

**Unknown keys are ignored.** APIs add fields over time. To send a message back unchanged, keep it as `Json`, as the
[chat completions example](../examples/chat_completion.cpp) does.

**Enum values without a name are written as numbers.** This keeps combined flags. Reading accepts any number that fits
the enum for the same reason.

**A value that does not fit is an error, not cut short.** This covers small integers, bit-fields, `char` arrays and the
number of elements in an array.

**Calls inside njson do not find functions in the user's namespace.** A `to_json` next to a user's type would otherwise
be called for members but not at the top level. Custom conversions would need a proper design first.

## JSON Schema

**The schema comes from the same struct that reads the arguments**, so the two cannot drift apart. Optional members and
members with a default value are left out of `required`, which matches what `from_json` accepts.

**Recursive structs do not compile.** They would need `$ref` and `$defs`. Tool arguments rarely need them.

## Code style

The code follows the [Google C++ Style Guide](https://google.github.io/styleguide/cppguide.html), with these exceptions:

- C++26 instead of C++20, because the library is built on reflection.
- Functions and constants are named as in the standard library (`to_json`, `max_depth`), because njson is used side by side
  with it and has members such as `size` and `find`. Files end in `.hpp` and `.cpp`, and internals are in `detail`.
- Enumerators in the tests and examples are lowercase, because njson writes their names to JSON as they are.
- Constructors of `Json` are implicit, so that `j["a"] = 1` works.
- Lines may have 120 columns, because names from `std::meta` and constraints on templates are long.

## Left out on purpose

| Feature | Reason | Instead |
| --- | --- | --- |
| Other formats, JSON Pointer, JSON Patch, JMESPath | Outside the goals | A larger library |
| Comments and trailing commas | Not JSON | |
| SIMD | Hard to read, and network time dominates in the intended use | |
| `std::variant` | Choosing the type while reading needs tags or trial and error | A `Json` member, or a struct with optional members |
| Schemas for strict modes of LLM APIs | The rules differ by provider and change | Edit the result of `schema_of`, which is a `Json` |
| Pull or streaming parser | Whole responses fit in memory, and each streamed chunk is a document of its own | Parse each chunk |

These can change when there is a real need. Please open an issue with the code you would like to write.
