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