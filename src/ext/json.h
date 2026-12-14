#pragma once
#include <string>
#include <vector>

struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };
     
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<Json> items;
    std::vector<std::string> keys;

    bool is_object() const { return type == Type::Object; }
    bool is_array() const { return type == Type::Array; }
    bool is_string() const { return type == Type::String; }
    const Json* get(const std::string& key) const;
    std::string string_or(const std::string& key, const std::string& fallback = "") const;
    std::vector<std::string> string_list(const std::string& key) const;
};

bool parse_json(const std::string& source, Json& out, std::string& err);
std::string to_json(const Json& value);
std::string json_quote(const std::string& text);