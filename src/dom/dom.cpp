#include "dom/dom.h"
#include <cstdio>

const Node* find_first(const Node* root, const std::string& tag) {
    if (!root) return nullptr;
    if (root->type == NodeType::Element && root->tag == tag) return root;
    for (const auto& child : root->children) {
        if (const Node* found = find_first(child.get(), tag)) return found;
    }
    return nullptr;
}

std::string text_content(const Node* node) {
    if (!node) return "";
    if (node->type == NodeType::Text) return node->text;
    std::string out;
    for (const auto& child : node->children) out += text_content(child.get());
    return out;
}

void dump_tree(const Node* node, int depth) {
	if (!node) return;
    for (int i = 0; i < depth; i++) std::fputs("  ", stdout);

	switch (node->type) {
		case NodeType::Document:
			std::fputs("#document\n", stdout);
            break;
        case NodeType::Element: {
            std::printf("<%s", node->tag.c_str());
            for (const auto& kv : node->attrs) {
                std::printf(" %s=\"%s\"", kv.first.c_str(), kv.second.c_str());
            }
            std::fputs(">\n", stdout);
            break;
        }
        case NodeType::Text: {
            std::string t = node->text;
            if (t.size() > 60) t = t.substr(0, 57) + "...";
            for (char& c : t) {
                if (c == '\n' || c == '\r' || c == '\t') c = ' ';
            }
            std::printf("#text \"%s\"\n", t.c_str());
            break;
        }
    }
 
    for (const auto& child : node->children) dump_tree(child.get(), depth + 1);
}

namespace {
    
std::string collapse_spaces(const std::string& text) {
    std::string out;
    bool space = false;
    for (char c : text) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
            space = !out.empty();
        } else {
            if (space) out += ' '; 
            out += c;
            space = false;
        }
    }
    return out;
}

void collect_options(const Node* node, std::vector<const Node*>& out) {
    for (const auto& child : node->children) {
        if (child->type != NodeType::Element) continue;
        if (child->tag == "option") {
            out.push_back(child.get());
        } else if (child->tag == "optgroup") {
            collect_options(child.get(), out);
        }
    }
}

} 

std::vector<const Node*> select_options(const Node* select) {
    std::vector<const Node*> out;
    if (select) collect_options(select, out);
    return out;
}

const Node* selected_option(const Node* select) {
    std::vector<const Node*> options = select_options(select);
    for (const Node* option : options) {
        if (option->attrs.count("selected")) return option;
    }
    return options.empty() ? nullptr : options.front();
}

std::string option_value(const Node* option) {
    if (!option) return "";
    if (option->attrs.count("value")) return option->attr("value");
    return collapse_spaces(text_content(option));
}

std::string control_value(const Node* control) {
    if (!control) return "";
    if (control->tag == "select") return option_value(selected_option(control));
    if (control->tag == "textarea" && !control->attrs.count("value")) {
        std::string text = text_content(control);
        if (!text.empty() && text[0] == '\r') text.erase(0, 1);
        if (!text.empty() && text[0] == '\n') text.erase(0, 1);
        return text;
    }
    return control->attr("value");
}