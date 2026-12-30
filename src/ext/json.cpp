#include "ext/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr int kMaxDepth = 200;

void put_utf8(std::string& out, unsigned long cp) {
    if (cp < 0x80) {
        out += (char)cp;
    } else if (cp < 0x800) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

enum class TokenKind { End, Error, ObjectOpen, ObjectClose, ArrayOpen, ArrayClose,
                       Colon, Comma, String, Number, True, False, Null };
struct Token {
    TokenKind kind = TokenKind::Error;
    std::string text;
    double number = 0;
};

// The lexer owns the character cursor. The parser consumes only tokens.
struct JsonLexer {
    const std::string& s;
    size_t i = 0;
    std::string err;
    explicit JsonLexer(const std::string& source) : s(source) {}
    bool fail(const std::string& message) {
        if (err.empty()) err = message + " at offset " + std::to_string(i);
        return false;
    }

    void skip() {
        while (i < s.size()) {
            char c = s[i];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                i++;
            } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
                while (i < s.size() && s[i] != '\n') i++;
            } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
                size_t end = s.find("*/", i + 2);
                i = end == std::string::npos ? s.size() : end + 2;
            } else {
                return;
            }
        }
    }

    bool hex4(unsigned long& out) {
        if (i + 4 > s.size()) return fail("bad \\u escape");
        out = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[i++];
            out <<= 4;
            if (c >= '0' && c <= '9') {
                out |= (unsigned long)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                out |= (unsigned long)(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                out |= (unsigned long)(c - 'A' + 10);
            } else {
                return fail("bad \\u escape");
            }
        }
        return true;
    }

    bool string(std::string& out) {
        i++;
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i >= s.size()) break;
            char e = s[i++];
            switch (e) {
                case '"': case '\\': case '/': out += e; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned long cp = 0;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        size_t save = i;
                        i += 2;
                        unsigned long low = 0;
                        if (!hex4(low)) return false;
                        if (low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        } else {
                            i = save;
                        }
                    }
                    put_utf8(out, cp);
                    break;
                }
                default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }


    Token next() {
        skip();
        if (i == s.size()) return {TokenKind::End, {}, 0};
        char c = s[i];
        TokenKind punctuation;
        switch (c) {
            case '{': punctuation = TokenKind::ObjectOpen; break;
            case '}': punctuation = TokenKind::ObjectClose; break;
            case '[': punctuation = TokenKind::ArrayOpen; break;
            case ']': punctuation = TokenKind::ArrayClose; break;
            case ':': punctuation = TokenKind::Colon; break;
            case ',': punctuation = TokenKind::Comma; break;
            default: punctuation = TokenKind::Error;
        }
        if (punctuation != TokenKind::Error) {
            ++i;
            return {punctuation, {}, 0};
        }
        if (c == '"') {
            Token token{TokenKind::String, {}, 0};
            if (!string(token.text)) token.kind = TokenKind::Error;
            return token;
        }
        const char* words[] = {"true", "false", "null"};
        const TokenKind kinds[] = {TokenKind::True, TokenKind::False, TokenKind::Null};
        for (int k = 0; k < 3; ++k) {
            size_t n = std::char_traits<char>::length(words[k]);
            if (s.compare(i, n, words[k]) == 0) {
                i += n;
                return {kinds[k], {}, 0};
            }
        }
        const char* start = s.c_str() + i;
        char* end = nullptr;
        double number = std::strtod(start, &end);
        if (end != start) {
            i += static_cast<size_t>(end - start);
            return {TokenKind::Number, {}, number};
        }
        fail("unexpected character");
        return {};
    }
};

struct Parser {
    JsonLexer lexer;
    Token token;
    std::string err;
    explicit Parser(const std::string& source) : lexer(source) {}
    void advance() { token = lexer.next(); }
    bool fail(const std::string& message) {
        err = lexer.err.empty() ? message + " at offset " + std::to_string(lexer.i) : lexer.err;
        return false;
    }
    bool value(Json& out, int depth) {
        if (depth > kMaxDepth) return fail("nesting is too deep");
        switch (token.kind) {
            case TokenKind::ObjectOpen:
            case TokenKind::ArrayOpen: {
                bool object = token.kind == TokenKind::ObjectOpen;
                TokenKind close = object ? TokenKind::ObjectClose : TokenKind::ArrayClose;
                out.type = object ? Json::Type::Object : Json::Type::Array;
                advance();
                while (token.kind != close) {
                    std::string key;
                    if (object) {
                        if (token.kind != TokenKind::String) return fail("expected a key");
                        key = std::move(token.text);
                        advance();
                        if (token.kind != TokenKind::Colon) return fail("expected ':'");
                        advance();
                    }
                    Json item;
                    if (!value(item, depth + 1)) return false;
                    if (object) out.keys.push_back(std::move(key));
                    out.items.push_back(std::move(item));
                    if (token.kind == close) break;
                    if (token.kind != TokenKind::Comma) return fail("expected comma or closing delimiter");
                    advance();
                }
                advance();
                return true;
            }
            case TokenKind::String: out.type = Json::Type::String; out.text = std::move(token.text); break;
            case TokenKind::Number: out.type = Json::Type::Number; out.number = token.number; break;
            case TokenKind::True: out.type = Json::Type::Bool; out.boolean = true; break;
            case TokenKind::False: out.type = Json::Type::Bool; out.boolean = false; break;
            case TokenKind::Null: out.type = Json::Type::Null; break;
            default: return fail("expected a value");
        }
        advance();
        return true;
    }
};

void write(const Json& v, std::string& out) {
    switch (v.type) {
        case Json::Type::Null: out += "null"; break;
        case Json::Type::Bool: out += v.boolean ? "true" : "false"; break;
        case Json::Type::Number: {
            if (!std::isfinite(v.number)) {
                out += "null";
                break;
            }
            char buf[40];
            if (v.number == std::floor(v.number) && std::fabs(v.number) < 1e15) {
                std::snprintf(buf, sizeof(buf), "%.0f", v.number);
            } else {
                std::snprintf(buf, sizeof(buf), "%.17g", v.number);
            }
            out += buf;
            break;
        }
        case Json::Type::String: out += json_quote(v.text); break;
        case Json::Type::Array:
            out += '[';
            for (size_t k = 0; k < v.items.size(); k++) {
                if (k) out += ',';
                write(v.items[k], out);
            }
            out += ']';
            break;
        case Json::Type::Object:
            out += '{';
            for (size_t k = 0; k < v.items.size() && k < v.keys.size(); k++) {
                if (k) out += ',';
                out += json_quote(v.keys[k]);
                out += ':';
                write(v.items[k], out);
            }
            out += '}';
            break;
    }
}

}  // namespace

const Json* Json::get(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    for (size_t k = 0; k < keys.size() && k < items.size(); k++) {
        if (keys[k] == key) return &items[k];
    }
    return nullptr;
}

std::string Json::string_or(const std::string& key, const std::string& fallback) const {
    const Json* v = get(key);
    return v && v->type == Type::String ? v->text : fallback;
}

std::vector<std::string> Json::string_list(const std::string& key) const {
    std::vector<std::string> out;
    const Json* v = get(key);
    if (!v) return out;
    if (v->type == Type::String) out.push_back(v->text);
    if (v->type == Type::Array) {
        for (const Json& item : v->items) {
            if (item.type == Type::String) out.push_back(item.text);
        }
    }
    return out;
}

bool parse_json(const std::string& source, Json& out, std::string& err) {
    Parser parser(source);
    if (source.compare(0, 3, "\xEF\xBB\xBF") == 0) parser.lexer.i = 3;
    parser.advance();
    out = Json{};
    if (!parser.value(out, 0)) {
        err = parser.err;
        return false;
    }
    if (parser.token.kind != TokenKind::End) {
        err = parser.lexer.err.empty() ? "unexpected text after the JSON value at offset " + std::to_string(parser.lexer.i) : parser.lexer.err;
        return false;
    }
    return true;
}

std::string to_json(const Json& value) {
    std::string out;
    write(value, out);
    return out;
}

std::string json_quote(const std::string& text) {
    std::string out = "\"";
    for (char ch : text) {
        unsigned char c = (unsigned char)ch;
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += ch;
                }
        }
    }
    return out + "\"";
}