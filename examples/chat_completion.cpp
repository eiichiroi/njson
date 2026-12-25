// A small agent loop over an LLM chat completions API (the OpenAI format), showing where njson fits in.
//
//   1. Describe the tools with schemas generated from structs, and build the request
//   2. Parse the response
//   3. Run the tools the model asked for, and send the results back until it answers with text
//
// It runs without a network: send() returns canned responses. Replace it with a real HTTP POST.
#include <print>

#include "njson.hpp"

// ───────────────────────────── API types ─────────────────────────────
// Only the fields that are used. from_json ignores the rest of the response.

enum class Role { system, user, assistant, tool };

struct FunctionCall {
    std::string name;
    std::string arguments;  // JSON text inside a JSON string
};

struct ToolCall {
    std::string id;
    std::string type = "function";
    FunctionCall function;
};

// Used for both sending and receiving, so the model's message can go back into the history as it is
struct Message {
    Role role;
    std::optional<std::string> content = {};
    std::optional<std::vector<ToolCall>> tool_calls = {};
    std::optional<std::string> tool_call_id = {};
};

struct Request {
    std::string model;
    std::vector<Message> messages;
    std::vector<njson::Json> tools;
};

struct Choice {
    Message message;
    std::string finish_reason;
};

struct Response {
    std::vector<Choice> choices;
};

// ───────────────────────────── Tools ─────────────────────────────

struct[[= njson::Description("Read a text file")]] ReadFileArgs {
    [[= njson::Description("Path relative to the workspace")]] std::string path;
    [[= njson::Description("Maximum number of lines to read")]] std::optional<unsigned> limit;
};

std::string read_file(const ReadFileArgs& args) {
    return std::format("(the first {} lines of {})", args.limit.value_or(100), args.path);
}

template <class Args>
njson::Json describe_tool(std::string_view name) {
    const njson::Json schema = njson::schema_of<Args>();
    njson::Json tool;
    tool["type"] = "function";
    tool["function"]["name"] = name;
    tool["function"]["description"] = schema["description"];
    tool["function"]["parameters"] = schema;
    return tool;
}

// Errors are returned as text too, so that the model can read them and try again
std::string run_tool(const FunctionCall& call) {
    if (call.name == "read_file") {
        auto args = njson::parse_as<ReadFileArgs>(call.arguments);
        if (!args) return "error: invalid arguments: " + args.error().message;
        return read_file(*args);
    }
    return "error: unknown tool: " + call.name;
}

// ───────────────────────────── Calling the API ─────────────────────────────

constexpr std::string_view tool_call_response = R"({
    "id": "chatcmpl-1",
    "choices": [{
        "index": 0,
        "message": {"role": "assistant", "content": null, "tool_calls": [
            {"id": "call_1", "type": "function",
             "function": {"name": "read_file", "arguments": "{\"path\": \"README.md\", \"limit\": 20}"}},
            {"id": "call_2", "type": "function",
             "function": {"name": "read_file", "arguments": "{\"file\": \"LICENSE\"}"}}
        ]},
        "finish_reason": "tool_calls"
    }]
})";

constexpr std::string_view text_response = R"({
    "id": "chatcmpl-2",
    "choices": [{
        "index": 0,
        "message": {"role": "assistant", "content": "README.md describes the project."},
        "finish_reason": "stop"
    }]
})";

// Stands in for an HTTP POST: asks for tools first, and answers once it has seen their results
std::string_view send(std::string_view request) {
    std::println("--> {}\n", request);
    return request.contains(R"("role":"tool")") ? text_response : tool_call_response;
}

std::expected<Message, std::string> complete(const Request& request) {
    const auto body = njson::parse(send(njson::to_json(request).dump()));
    if (!body) return std::unexpected("the response is not JSON: " + body.error().message);

    // Failed requests have an "error" object instead. Without one, this is a chain of nulls.
    const njson::Json& error = (*body)["error"]["message"];
    if (error.is_string()) return std::unexpected("API error: " + error.as_string());

    auto response = njson::from_json<Response>(*body);
    if (!response) return std::unexpected("unexpected response: " + response.error().message);
    if (response->choices.empty()) return std::unexpected("the response has no choices");
    return response->choices[0].message;
}

int main() {
    Request request{
        .model = "your-model",
        .messages = {{.role = Role::system, .content = "You are a coding agent."},
                     {.role = Role::user, .content = "What is in README.md?"}},
        .tools = {describe_tool<ReadFileArgs>("read_file")},
    };

    for (int turn = 0; turn < 10; ++turn) {
        auto message = complete(request);
        if (!message) {
            std::println("{}", message.error());
            return 1;
        }
        request.messages.push_back(*message);

        if (!message->tool_calls || message->tool_calls->empty()) {
            std::println("assistant: {}", message->content.value_or(""));
            return 0;
        }
        for (const ToolCall& call : *message->tool_calls) {
            const std::string result = run_tool(call.function);
            std::println("{}({})\n  = {}\n", call.function.name, call.function.arguments, result);
            request.messages.push_back({.role = Role::tool, .content = result, .tool_call_id = call.id});
        }
    }
    std::println("stopped after too many turns");
    return 1;
}
