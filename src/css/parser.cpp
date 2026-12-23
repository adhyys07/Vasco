#include "css/css.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int kMaxNesting = 10;

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && is_space(s[start])) start++;
    size_t end = s.size();
    while (end > start && is_space(s[end - 1])) end--;
    return s.substr(start, end - start);
}

bool starts_with_ci(const std::string& s, const char* prefix) {
    size_t n = std::strlen(prefix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++) {
        if (std::tolower((unsigned char)s[i]) != prefix[i]) return false;
    }
    return true;
}

void append_utf8(std::string& out, unsigned long cp) {
    if (cp == 0 || cp > 0x10FFFF) cp = 0xFFFD;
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

size_t skip_string(const std::string& s, size_t i) {
    char quote = s[i];
    i++;
    while (i < s.size() && s[i] != quote) {
        if (s[i] == '\\') i++;
        i++;
    }
    return std::min(i + 1, s.size());
}

std::string strip_comments(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    size_t i = 0;
    while (i < in.size()) {
        char c = in[i];
        if (c == '"' || c == '\'') {
            size_t end = skip_string(in, i);
            out.append(in, i, end - i);
            i = end;
        } else if (c == '/' && i + 1 < in.size() && in[i + 1] == '*') {
            size_t end = in.find("*/", i + 2);
            i = (end == std::string::npos) ? in.size() : end + 2;
            out += ' ';
        } else if (in.compare(i, 4, "<!--") == 0) {
            out += ' ';
            i += 4;
        } else if (in.compare(i, 3, "-->") == 0) {
            out += ' ';
            i += 3;
        } else {
            out += c;
            i++;
        }
    }
    return out;
}

size_t block_end(const std::string& s, size_t open, size_t end) {
    int depth = 0;
    size_t i = open;
    while (i < end) {
        char c = s[i];
        if (c == '"' || c == '\'') {
            i = skip_string(s, i);
            continue;
        }
        if (c == '{') {
            depth++;
        } else if (c == '}') {
            depth--;
            if (depth == 0) return i;
        }
        i++;
    }
    return end;
}

size_t prelude_end(const std::string& s, size_t i, size_t end) {
    int depth = 0;
    while (i < end) {
        char c = s[i];
        if (c == '"' || c == '\'') {
            i = skip_string(s, i);
            continue;
        }
        if (c == '(' || c == '[') {
            depth++;
        } else if ((c == ')' || c == ']') && depth > 0) {
            depth--;
        } else if (depth == 0 && (c == '{' || c == ';' || c == '}')) {
            return i;
        }
        i++;
    }
    return end;
}

size_t matching_paren(const std::string& s, size_t open) {
    int depth = 0;
    size_t i = open;
    while (i < s.size()) {
        char c = s[i];
        if (c == '"' || c == '\'') {
            i = skip_string(s, i);
            continue;
        }
        if (c == '(') {
            depth++;
        } else if (c == ')') {
            depth--;
            if (depth == 0) return i;
        }
        i++;
    }
    return std::string::npos;
}

std::vector<std::string> split_commas(const std::string& s) {
    std::vector<std::string> out;
    int depth = 0;
    size_t start = 0;
    size_t i = 0;
    while (i < s.size()) {
        char c = s[i];
        if (c == '"' || c == '\'') {
            i = skip_string(s, i);
            continue;
        }
        if (c == '(' || c == '[') {
            depth++;
        } else if ((c == ')' || c == ']') && depth > 0) {
            depth--;
        } else if (c == ',' && depth == 0) {
            out.push_back(trim(s.substr(start, i - start)));
            start = i + 1;
        }
        i++;
    }
    out.push_back(trim(s.substr(start)));
    return out;
}

std::string unquote(const std::string& s) {
    if (s.size() >= 2 && (s[0] == '"' || s[0] == '\'') && s.back() == s[0]) {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

void parse_import(const std::string& prelude, Stylesheet& out) {
    std::string rest = trim(prelude.substr(7));
    std::string url;
    if (starts_with_ci(rest, "url(")) {
        size_t close = rest.find(')');
        if (close == std::string::npos) return;
        url = trim(rest.substr(4, close - 4));
        rest = rest.substr(close + 1);
    } else if (!rest.empty() && (rest[0] == '"' || rest[0] == '\'')) {
        size_t end = skip_string(rest, 0);
        url = rest.substr(0, end);
        rest = rest.substr(end);
    } else {
        return;
    }

    rest = trim(rest);
    while (starts_with_ci(rest, "layer") || starts_with_ci(rest, "supports(")) {
        size_t open = rest.find('(');
        size_t space = rest.find_first_of(" \t\n");
        if (open != std::string::npos && (space == std::string::npos || open < space)) {
            size_t close = matching_paren(rest, open);
            rest = close == std::string::npos ? "" : trim(rest.substr(close + 1));
        } else {
            rest = space == std::string::npos ? "" : trim(rest.substr(space));
        }
    }
    out.imports.push_back(CssImport{unquote(url), rest});
}

void add_declaration(const std::string& text, std::vector<Declaration>& out) {
    size_t colon = text.find(':');
    if (colon == std::string::npos) return;
    std::string name = trim(text.substr(0, colon));
    if (name.empty()) return;
    bool custom = name.size() > 2 && name[0] == '-' && name[1] == '-';
    if (!custom) name = to_lower(name);

    std::string value = trim(text.substr(colon + 1));
    bool important = false;
    size_t bang = value.rfind('!');
    if (bang != std::string::npos && to_lower(trim(value.substr(bang + 1))) == "important") {
        important = true;
        value = trim(value.substr(0, bang));
    }
    if (value.empty() && !custom) return;
    out.push_back(Declaration{name, value, important});
}

bool parse_nth(std::string arg, int& a, int& b) {
    arg = to_lower(trim(arg));
    size_t of = arg.find(" of ");
    if (of != std::string::npos) arg = trim(arg.substr(0, of));
    if (arg == "odd") {
        a = 2;
        b = 1;
        return true;
    }
    if (arg == "even") {
        a = 2;
        b = 0;
        return true;
    }

    std::string t;
    for (char c : arg) {
        if (!is_space(c)) t += c;
    }
    if (t.empty()) return false;

    char* end = nullptr;
    size_t n = t.find('n');
    if (n == std::string::npos) {
        long v = std::strtol(t.c_str(), &end, 10);
        if (*end) return false;
        a = 0;
        b = (int)v;
        return true;
    }

    std::string as = t.substr(0, n);
    std::string bs = t.substr(n + 1);
    if (as.empty() || as == "+") {
        a = 1;
    } else if (as == "-") {
        a = -1;
    } else {
        a = (int)std::strtol(as.c_str(), &end, 10);
        if (*end) return false;
    }
    if (bs.empty()) {
        b = 0;
    } else {
        b = (int)std::strtol(bs.c_str(), &end, 10);
        if (*end) return false;
    }
    return true;
}

bool parse_compound_list(const std::string& arg, std::vector<CompoundSelector>& out,
                         int& max_specificity);

class SelectorParser {
public:
    explicit SelectorParser(const std::string& text) : s_(text) {}

    bool done() const { return i_ >= s_.size(); }
    char peek() const { return i_ < s_.size() ? s_[i_] : '\0'; }
    void advance() { i_++; }

    bool skip_ws() {
        size_t start = i_;
        while (i_ < s_.size() && is_space(s_[i_])) i_++;
        return i_ > start;
    }

    bool compound(CompoundSelector& out, int& specificity) {
        bool any = false;
        while (i_ < s_.size()) {
            unsigned char c = (unsigned char)s_[i_];
            if (c == '*') {
                i_++;
                any = true;
            } else if (std::isalpha(c) || c >= 0x80 || c == '_' || c == '\\') {
                out.tag = to_lower(ident());
                specificity += 1;
                any = true;
            } else if (c == '#') {
                i_++;
                out.id = ident();
                if (out.id.empty()) return false;
                specificity += 10000;
                any = true;
            } else if (c == '.') {
                i_++;
                std::string name = ident();
                if (name.empty()) return false;
                out.classes.push_back(name);
                specificity += 100;
                any = true;
            } else if (c == '[') {
                AttributeSelector attr;
                if (!attribute(attr)) return false;
                out.attributes.push_back(attr);
                specificity += 100;
                any = true;
            } else if (c == ':') {
                PseudoClass p;
                int spec = 0;
                if (!pseudo(p, spec)) return false;
                if (p.kind == PseudoKind::Before || p.kind == PseudoKind::After) {
                    out.pseudo_element = p.kind == PseudoKind::Before ? "before" : "after";
                } else {
                    out.pseudos.push_back(p);
                }
                specificity += spec;
                any = true;
            } else {
                break;
            }
        }
        return any;
    }

private:
    const std::string& s_;
    size_t i_ = 0;

    std::string ident() {
        std::string out;
        while (i_ < s_.size()) {
            unsigned char c = (unsigned char)s_[i_];
            if (c == '\\' && i_ + 1 < s_.size()) {
                i_++;
                if (std::isxdigit((unsigned char)s_[i_])) {
                    size_t start = i_;
                    while (i_ < s_.size() && i_ - start < 6 && std::isxdigit((unsigned char)s_[i_])) i_++;
                    append_utf8(out, std::strtoul(s_.substr(start, i_ - start).c_str(), nullptr, 16));
                    if (i_ < s_.size() && is_space(s_[i_])) i_++;
                } else {
                    out += s_[i_++];
                }
                continue;
            }
            if (!(std::isalnum(c) || c == '-' || c == '_' || c >= 0x80)) break;
            out += (char)c;
            i_++;
        }
        return out;
    }

    bool attribute(AttributeSelector& out) {
        i_++;
        skip_ws();
        out.name = to_lower(ident());
        if (out.name.empty()) return false;
        skip_ws();
        if (peek() == ']') {
            i_++;
            return true;
        }

        char c = peek();
        if (c == '=') {
            out.op = '=';
            i_++;
        } else if (c != '\0' && std::strchr("~|^$*", c) && i_ + 1 < s_.size() && s_[i_ + 1] == '=') {
            out.op = c;
            i_ += 2;
        } else {
            return false;
        }

        skip_ws();
        if (peek() == '"' || peek() == '\'') {
            char quote = s_[i_++];
            while (i_ < s_.size() && s_[i_] != quote) {
                if (s_[i_] == '\\' && i_ + 1 < s_.size()) i_++;
                out.value += s_[i_++];
            }
            if (i_ >= s_.size()) return false;
            i_++;
        } else {
            out.value = ident();
        }

        skip_ws();
        if (peek() == 'i' || peek() == 'I') {
            out.ignore_case = true;
            i_++;
            skip_ws();
        } else if (peek() == 's' || peek() == 'S') {
            i_++;
            skip_ws();
        }
        if (peek() != ']') return false;
        i_++;
        return true;
    }

    bool pseudo(PseudoClass& out, int& spec) {
        i_++;
        bool element = false;
        if (peek() == ':') {
            element = true;
            i_++;
        }
        std::string name = to_lower(ident());
        if (name.empty()) return false;

        std::string arg;
        if (peek() == '(') {
            size_t close = matching_paren(s_, i_);
            if (close == std::string::npos) return false;
            arg = s_.substr(i_ + 1, close - i_ - 1);
            i_ = close + 1;
        }

        if (name == "before" || name == "after") {
            out.kind = name == "before" ? PseudoKind::Before : PseudoKind::After;
            spec = 1;
            return true;
        }
        if (name == "host" || name == "slotted") {
            out.kind = name == "host" ? PseudoKind::Host : PseudoKind::Slotted;
            int arg_spec = 0;
            if (!arg.empty() && !parse_compound_list(arg, out.args, arg_spec)) out.kind = PseudoKind::Never;
            spec = (name == "host" ? 100 : 1) + arg_spec;
            return true;
        }
        if (element || name == "first-line" || name == "first-letter") {
            out.kind = PseudoKind::Never;
            spec = 1;
            return true;
        }

        spec = 100;
        if (name == "first-child") {
            out.kind = PseudoKind::NthChild;
            out.b = 1;
        } else if (name == "last-child") {
            out.kind = PseudoKind::NthLastChild;
            out.b = 1;
        } else if (name == "first-of-type") {
            out.kind = PseudoKind::NthOfType;
            out.b = 1;
        } else if (name == "last-of-type") {
            out.kind = PseudoKind::NthLastOfType;
            out.b = 1;
        } else if (name == "only-child") {
            out.kind = PseudoKind::OnlyChild;
        } else if (name == "only-of-type") {
            out.kind = PseudoKind::OnlyOfType;
        } else if (name == "nth-child" || name == "nth-last-child" || name == "nth-of-type" ||
                   name == "nth-last-of-type") {
            if (!parse_nth(arg, out.a, out.b)) return false;
            if (name == "nth-child") out.kind = PseudoKind::NthChild;
            if (name == "nth-last-child") out.kind = PseudoKind::NthLastChild;
            if (name == "nth-of-type") out.kind = PseudoKind::NthOfType;
            if (name == "nth-last-of-type") out.kind = PseudoKind::NthLastOfType;
        } else if (name == "root") {
            out.kind = PseudoKind::Root;
        } else if (name == "empty") {
            out.kind = PseudoKind::Empty;
        } else if (name == "link" || name == "any-link") {
            out.kind = PseudoKind::Link;
        } else if (name == "checked") {
            out.kind = PseudoKind::Checked;
        } else if (name == "disabled") {
            out.kind = PseudoKind::Disabled;
        } else if (name == "enabled") {
            out.kind = PseudoKind::Enabled;
        } else if (name == "hover") {
            out.kind = PseudoKind::Hover;
        } else if (name == "active") {
            out.kind = PseudoKind::Active;
        } else if (name == "focus" || name == "focus-visible") {
            out.kind = PseudoKind::Focus;
        } else if (name == "focus-within") {
            out.kind = PseudoKind::FocusWithin;
        } else if (name == "not" || name == "is" || name == "where" || name == "matches" ||
                   name == "any" || name == "-webkit-any" || name == "-moz-any") {
            int arg_spec = 0;
            if (!parse_compound_list(arg, out.args, arg_spec)) {
                out.kind = PseudoKind::Never;
                out.args.clear();
            } else {
                out.kind = name == "not" ? PseudoKind::Not : PseudoKind::Is;
                spec = name == "where" ? 0 : arg_spec;
            }
        } else {
            out.kind = PseudoKind::Never;
        }
        return true;
    }
};

bool parse_compound_list(const std::string& arg, std::vector<CompoundSelector>& out,
                         int& max_specificity) {
    for (const std::string& piece : split_commas(arg)) {
        SelectorParser p(piece);
        p.skip_ws();
        CompoundSelector compound;
        int spec = 0;
        if (!p.compound(compound, spec)) return false;
        p.skip_ws();
        if (!p.done()) return false;
        out.push_back(compound);
        max_specificity = std::max(max_specificity, spec);
    }
    return !out.empty();
}

bool parse_selector(const std::string& text, Selector& out) {
    SelectorParser p(text);
    p.skip_ws();
    int spec = 0;
    CompoundSelector first;
    if (!p.compound(first, spec)) return false;
    out.parts.push_back(first);

    while (true) {
        bool had_space = p.skip_ws();
        if (p.done()) break;
        char combinator = ' ';
        char c = p.peek();
        if (c == '>' || c == '+' || c == '~') {
            combinator = c;
            p.advance();
            p.skip_ws();
        } else if (!had_space) {
            return false;
        }
        CompoundSelector next;
        if (!p.compound(next, spec)) return false;
        out.combinators.push_back(combinator);
        out.parts.push_back(next);
    }
    out.specificity = spec;
    return true;
}

void parse_keyframes(const std::string& prelude, const std::string& s, size_t begin, size_t end,
                     Stylesheet& out) {
    KeyframesRule rule;
    rule.name = unquote(trim(prelude));
    if (rule.name.empty()) return;
    size_t i = begin;
    while (i < end) {
        while (i < end && (is_space(s[i]) || s[i] == ';' || s[i] == '}')) i++;
        if (i >= end) break;
        size_t stop = prelude_end(s, i, end);
        if (stop >= end || s[stop] != '{') break;
        std::string selector = to_lower(trim(s.substr(i, stop - i)));
        size_t close = block_end(s, stop, end);
        size_t inner_end = std::min(close, end);

        Keyframe frame;
        for (const std::string& piece : split_commas(selector)) {
            if (piece == "from") {
                frame.offsets.push_back(0.0f);
            } else if (piece == "to") {
                frame.offsets.push_back(1.0f);
            } else if (!piece.empty() && piece.back() == '%') {
                float v = std::strtof(piece.c_str(), nullptr) / 100.0f;
                if (v >= 0.0f && v <= 1.0f) frame.offsets.push_back(v);
            }
        }
        frame.declarations = parse_declarations(s.substr(stop + 1, inner_end - stop - 1));
        if (!frame.offsets.empty() && !frame.declarations.empty()) rule.frames.push_back(std::move(frame));
        i = close + 1;
    }
    if (!rule.frames.empty()) out.keyframes.push_back(std::move(rule));
}

void parse_font_face(const std::string& s, size_t begin, size_t end, Stylesheet& out) {
    FontFaceRule face;
    for (const Declaration& d : parse_declarations(s.substr(begin, end - begin))) {
        std::string prop = to_lower(d.property);
        if (prop == "font-family") face.family = d.value;
        if (prop == "src") face.src = d.value;
        if (prop == "font-weight") face.weight = d.value;
        if (prop == "font-style") face.style = d.value;
        if (prop == "unicode-range") face.unicode_range = d.value;
    }
    if (!face.family.empty() && !face.src.empty()) out.font_faces.push_back(std::move(face));
}

std::string resolve_nested(const std::string& parent, const std::string& nested) {
    std::vector<std::string> parents = split_commas(parent);
    std::string out;
    for (const std::string& child : split_commas(nested)) {
        if (child.empty()) continue;
        for (const std::string& p : parents) {
            if (p.empty()) continue;
            std::string full;
            bool has_amp = false;
            size_t i = 0;
            while (i < child.size()) {
                char c = child[i];
                if (c == '"' || c == '\'') {
                    size_t end = skip_string(child, i);
                    full.append(child, i, end - i);
                    i = end;
                    continue;
                }
                if (c == '&') {
                    full += p;
                    has_amp = true;
                } else {
                    full += c;
                }
                i++;
            }
            if (!has_amp) full = p + " " + child;
            if (!out.empty()) out += ", ";
            out += full;
        }
    }
    return out;
}

void parse_style_block(const std::string& s, size_t begin, size_t end, const std::string& selector,
                       const std::vector<std::string>& media, Stylesheet& out, int depth) {
    StyleRule rule;
    if (parse_selector_list(selector, rule.selectors)) {
        rule.declarations = parse_declarations(s.substr(begin, end - begin));
        rule.media = media;
        if (!rule.declarations.empty()) out.rules.push_back(std::move(rule));
    }
    if (depth >= kMaxNesting) return;
    size_t i = begin;
    while (i < end) {
        while (i < end && (is_space(s[i]) || s[i] == ';' || s[i] == '}')) i++;
        if (i >= end) break;
        size_t stop = prelude_end(s, i, end);
        if (stop >= end || s[stop] != '{') {
            i = stop + 1;
            continue;
        }
        std::string prelude = trim(s.substr(i, stop - i));
        size_t close = block_end(s, stop, end);
        size_t inner_begin = stop + 1;
        size_t inner_end = std::min(close, end);
        if (!prelude.empty() && prelude[0] == '@') {
            size_t name_end = 1;
            while (name_end < prelude.size() && !is_space(prelude[name_end]) && prelude[name_end] != '(') {
                name_end++;
            }
            std::string name = to_lower(prelude.substr(0, name_end));
            if (name == "@media") {
                std::vector<std::string> nested = media;
                nested.push_back(trim(prelude.substr(name_end)));
                parse_style_block(s, inner_begin, inner_end, selector, nested, out, depth + 1);
            } else if (name == "@supports" || name == "@layer" || name == "@scope") {
                parse_style_block(s, inner_begin, inner_end, selector, media, out, depth + 1);
            }
        } else if (!prelude.empty()) {
            std::string resolved = resolve_nested(selector, prelude);
            if (!resolved.empty()) parse_style_block(s, inner_begin, inner_end, resolved, media, out, depth + 1);
        }
        i = close + 1;
    }
}

void parse_rules(const std::string& s, size_t begin, size_t end,
                 const std::vector<std::string>& media, Stylesheet& out, int depth) {
    size_t i = begin;
    while (i < end) {
        while (i < end && is_space(s[i])) i++;
        if (i >= end) break;
        if (s[i] == '}' || s[i] == ';') {
            i++;
            continue;
        }

        size_t stop = prelude_end(s, i, end);
        std::string prelude = trim(s.substr(i, stop - i));
        if (stop >= end || s[stop] != '{') {
            if (depth == 0 && starts_with_ci(prelude, "@import")) parse_import(prelude, out);
            i = stop + 1;
            continue;
        }

        size_t close = block_end(s, stop, end);
        size_t inner_begin = stop + 1;
        size_t inner_end = std::min(close, end);

        if (!prelude.empty() && prelude[0] == '@') {
            size_t name_end = 1;
            while (name_end < prelude.size() && !is_space(prelude[name_end]) &&
                   prelude[name_end] != '(') {
                name_end++;
            }
            std::string name = to_lower(prelude.substr(0, name_end));
            if (depth < kMaxNesting) {
                if (name == "@media") {
                    std::vector<std::string> nested = media;
                    nested.push_back(trim(prelude.substr(name_end)));
                    parse_rules(s, inner_begin, inner_end, nested, out, depth + 1);
                } else if (name == "@supports" || name == "@layer" || name == "@document" ||
                           name == "@-moz-document" || name == "@scope") {
                    parse_rules(s, inner_begin, inner_end, media, out, depth + 1);
                } else if (name == "@keyframes" || name == "@-webkit-keyframes" ||
                           name == "@-moz-keyframes" || name == "@-o-keyframes") {
                    parse_keyframes(prelude.substr(name_end), s, inner_begin, inner_end, out);
                } else if (name == "@font-face") {
                    parse_font_face(s, inner_begin, inner_end, out);
                }
            }
        } else {
            parse_style_block(s, inner_begin, inner_end, prelude, media, out, depth);
        }
        i = close + 1;
    }
}

}  // namespace

std::vector<Declaration> parse_declarations(const std::string& text) {
    std::vector<Declaration> out;
    int depth = 0;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        char c = text[i];
        if (c == '"' || c == '\'') {
            i = skip_string(text, i);
            continue;
        }
        if (c == '(') {
            depth++;
        } else if (c == ')' && depth > 0) {
            depth--;
        } else if (c == '{' && depth == 0) {
            size_t close = block_end(text, i, text.size());
            i = close + 1;
            start = i;
            continue;
        } else if (c == ';' && depth == 0) {
            add_declaration(text.substr(start, i - start), out);
            start = i + 1;
        }
        i++;
    }
    if (start < text.size()) add_declaration(text.substr(start), out);
    return out;
}

bool parse_selector_list(const std::string& text, std::vector<Selector>& out) {
    for (const std::string& piece : split_commas(text)) {
        if (piece.empty()) continue;
        Selector selector;
        if (parse_selector(piece, selector)) out.push_back(std::move(selector));
    }
    return !out.empty();
}

Stylesheet parse_stylesheet(const std::string& css) {
    std::string clean = strip_comments(css);
    Stylesheet sheet;
    parse_rules(clean, 0, clean.size(), {}, sheet, 0);
    return sheet;
}
