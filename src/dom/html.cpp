#include "dom/html.h"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <vector>

#include "layout/style.h"

namespace {

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

void append_utf8(std::string& out, uint32_t cp) {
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

struct NamedEntity {
    const char* name;
    uint32_t codepoint;
};

const NamedEntity kEntities[] = {
    {"amp", '&'},       {"lt", '<'},         {"gt", '>'},         {"quot", '"'},
    {"apos", '\''},     {"nbsp", 0xA0},      {"copy", 0xA9},      {"reg", 0xAE},
    {"trade", 0x2122},  {"mdash", 0x2014},   {"ndash", 0x2013},   {"hellip", 0x2026},
    {"bull", 0x2022},   {"middot", 0xB7},    {"laquo", 0xAB},     {"raquo", 0xBB},
    {"lsquo", 0x2018},  {"rsquo", 0x2019},   {"ldquo", 0x201C},   {"rdquo", 0x201D},
    {"times", 0xD7},    {"deg", 0xB0},
};

bool is_one_of(const std::string& tag, std::initializer_list<const char*> tags) {
    for (const char* t : tags) {
        if (tag == t) return true;
    }
    return false;
}

bool closes_paragraph(const std::string& tag) {
    return is_one_of(tag, {"p", "div", "ul", "ol", "li", "dl", "pre", "blockquote", "h1", "h2",
                           "h3", "h4", "h5", "h6", "hr", "table", "address", "form", "header",
                           "footer", "section", "article", "nav"});
}

bool drops_blank_text(const Node* parent) {
    if (parent->type == NodeType::Document) return true;
    return is_one_of(parent->tag, {"html", "head", "ul", "ol", "dl", "table", "tr"});
}

class Parser {
public:
    explicit Parser(const std::string& source) : s_(source) {}

    std::unique_ptr<Node> run() {
        auto doc = std::make_unique<Node>();
        doc->type = NodeType::Document;
        stack_.push_back(doc.get());

        while (i_ < s_.size()) {
            if (s_[i_] == '<' && parse_markup()) continue;
            parse_text();
        }
        return doc;
    }

private:
    const std::string& s_;
    size_t i_ = 0;
    std::vector<Node*> stack_;  // open elements; stack_[0] is the document

    Node* current() { return stack_.back(); }

    bool starts_with(const char* prefix) const {
        return s_.compare(i_, std::strlen(prefix), prefix) == 0;
    }

    size_t find_ci(const std::string& lower_needle, size_t from) const {
        for (size_t k = from; k + lower_needle.size() <= s_.size(); k++) {
            size_t m = 0;
            while (m < lower_needle.size() &&
                   std::tolower((unsigned char)s_[k + m]) == lower_needle[m]) {
                m++;
            }
            if (m == lower_needle.size()) return k;
        }
        return std::string::npos;
    }

    void skip_past(char c) {
        size_t end = s_.find(c, i_);
        i_ = (end == std::string::npos) ? s_.size() : end + 1;
    }

    std::string read_name(size_t& j) const {
        size_t start = j;
        while (j < s_.size() &&
               (std::isalnum((unsigned char)s_[j]) || s_[j] == '-' || s_[j] == ':')) {
            j++;
        }
        return to_lower(s_.substr(start, j - start));
    }

    bool parse_markup() {
        if (starts_with("<!--")) {
            size_t end = s_.find("-->", i_ + 4);
            i_ = (end == std::string::npos) ? s_.size() : end + 3;
            return true;
        }
        if (starts_with("<!") || starts_with("<?")) {  // doctype, processing instruction
            skip_past('>');
            return true;
        }
        if (starts_with("</")) {
            size_t j = i_ + 2;
            if (j >= s_.size() || !std::isalpha((unsigned char)s_[j])) return false;
            std::string name = read_name(j);
            i_ = j;
            skip_past('>');
            close_element(name);
            return true;
        }

        size_t j = i_ + 1;
        if (j >= s_.size() || !std::isalpha((unsigned char)s_[j])) return false;
        auto element = Node::make_element(read_name(j));
        bool self_closing = parse_attributes(j, *element);
        i_ = j;
        open_element(std::move(element), self_closing);
        return true;
    }

    bool parse_attributes(size_t& j, Node& element) const {
        while (j < s_.size()) {
            while (j < s_.size() && is_space(s_[j])) j++;
            if (j >= s_.size()) break;
            if (s_[j] == '>') {
                j++;
                return false;
            }
            if (s_[j] == '/') {
                j++;
                if (j < s_.size() && s_[j] == '>') {
                    j++;
                    return true;
                }
                continue;
            }

            size_t start = j;
            while (j < s_.size() && !is_space(s_[j]) && s_[j] != '=' && s_[j] != '>' &&
                   s_[j] != '/') {
                j++;
            }
            std::string key = to_lower(s_.substr(start, j - start));
            if (key.empty()) {  
                j++;
                continue;
            }

            while (j < s_.size() && is_space(s_[j])) j++;
            std::string value;
            if (j < s_.size() && s_[j] == '=') {
                j++;
                while (j < s_.size() && is_space(s_[j])) j++;
                if (j < s_.size() && (s_[j] == '"' || s_[j] == '\'')) {
                    char quote = s_[j++];
                    size_t value_start = j;
                    while (j < s_.size() && s_[j] != quote) j++;
                    value = s_.substr(value_start, j - value_start);
                    if (j < s_.size()) j++;
                } else {
                    size_t value_start = j;
                    while (j < s_.size() && !is_space(s_[j]) && s_[j] != '>') j++;
                    value = s_.substr(value_start, j - value_start);
                }
            }
            if (!element.attrs.count(key)) element.attrs[key] = decode_entities(value);
        }
        return false;
    }

    void open_element(std::unique_ptr<Node> element, bool self_closing) {
        const std::string tag = element->tag;

        if (closes_paragraph(tag) && current()->tag == "p") stack_.pop_back();
        if (tag == "li" || tag == "dt" || tag == "dd") close_list_item(tag);
        if ((tag == "option" || tag == "optgroup") && current()->tag == "option") stack_.pop_back();
        if (tag == "optgroup" && current()->tag == "optgroup") stack_.pop_back();

        Node* node = current()->add_child(std::move(element));
        if (self_closing || is_void_element(tag)) return;

        if (tag == "script" || tag == "style" || tag == "textarea") {
            read_raw_text(node);
            return;
        }

        stack_.push_back(node);

        if (tag == "pre") {  
            if (i_ < s_.size() && s_[i_] == '\r') i_++;
            if (i_ < s_.size() && s_[i_] == '\n') i_++;
        }
    }

    void close_list_item(const std::string& tag) {
        for (size_t k = stack_.size(); k-- > 1;) {
            const std::string& open = stack_[k]->tag;
            bool is_item = (tag == "li") ? open == "li" : (open == "dt" || open == "dd");
            if (is_item) {
                stack_.resize(k);
                return;
            }
            if (open == "ul" || open == "ol" || open == "dl") return;
        }
    }

    void close_element(const std::string& name) {
        for (size_t k = stack_.size(); k-- > 1;) {
            if (stack_[k]->tag == name) {
                stack_.resize(k); 
                return;
            }
        }
       
    }

   
    void read_raw_text(Node* node) {
        size_t end = find_ci("</" + node->tag, i_);
        if (end == std::string::npos) end = s_.size();
        std::string raw = s_.substr(i_, end - i_);
        if (node->tag == "textarea") raw = decode_entities(raw);
        if (!raw.empty()) node->add_child(Node::make_text(raw));
        i_ = end;
        skip_past('>');
    }
    
    void parse_text() {
        size_t start = i_++;  
        while (i_ < s_.size() && s_[i_] != '<') i_++;
        add_text(decode_entities(s_.substr(start, i_ - start)));
    }

    void add_text(const std::string& text) {
        if (text.empty()) return;
        Node* parent = current();

        bool blank = true;
        for (char c : text) {
            if (!is_space(c)) {
                blank = false;
                break;
            }
        }
        if (blank && drops_blank_text(parent)) return;

        if (!parent->children.empty() && parent->children.back()->type == NodeType::Text) {
            parent->children.back()->text += text; 
            return;
        }
        parent->add_child(Node::make_text(text));
    }
};

}  // namespace

std::unique_ptr<Node> parse_html(const std::string& source) {
    return Parser(source).run();
}

std::string decode_entities(const std::string& input) {
    std::string out;
    out.reserve(input.size());

    size_t i = 0;
    while (i < input.size()) {
        if (input[i] != '&') {
            out += input[i++];
            continue;
        }

        size_t semi = input.find(';', i + 1);
        if (semi == std::string::npos || semi - i > 10) {
            out += input[i++];
            continue;
        }

        std::string name = input.substr(i + 1, semi - i - 1);
        uint32_t codepoint = 0;
        bool ok = false;

        if (!name.empty() && name[0] == '#') {
            bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
            std::string digits = name.substr(hex ? 2 : 1);
            const char* allowed = hex ? "0123456789abcdefABCDEF" : "0123456789";
            if (!digits.empty() && digits.find_first_not_of(allowed) == std::string::npos) {
                codepoint = (uint32_t)std::stoul(digits, nullptr, hex ? 16 : 10);
                ok = codepoint > 0 && codepoint < 0x110000 &&
                     !(codepoint >= 0xD800 && codepoint <= 0xDFFF);
            }
        } else {
            for (const NamedEntity& e : kEntities) {
                if (name == e.name) {
                    codepoint = e.codepoint;
                    ok = true;
                    break;
                }
            }
        }

        if (!ok) {  
            out += input[i++];
            continue;
        }
        append_utf8(out, codepoint);
        i = semi + 1;
    }
    return out;
}