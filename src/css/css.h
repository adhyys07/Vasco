#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct AttributeSelector {
    std::string name;
    char op = 0;
    std::string value;
    bool ignore_case = false;
};

struct CompoundSelector;

enum class PseudoKind {
    NthChild,
    NthLastChild,
    NthOfType,
    NthLastOfType,
    OnlyChild,
    OnlyOfType,
    Root,
    Empty,
    Link,
    Checked,
    Disabled,
    Enabled,
    Not,
    Is,
    Hover,
    Active,
    Focus,
    FocusWithin,
    Host,
    Slotted,
    Before,
    After,
    Never
};

struct PseudoClass {
    PseudoKind kind = PseudoKind::Never;
    int a = 0;
    int b = 0;
    std::vector<CompoundSelector> args;
};

struct CompoundSelector {
    std::string tag;
    std::string id;
    std::vector<std::string> classes;
    std::vector<AttributeSelector> attributes;
    std::vector<PseudoClass> pseudos;
    std::string pseudo_element;
};

struct Selector {
    std::vector<CompoundSelector> parts;
    std::vector<char> combinators;
    int specificity = 0;
};

struct Declaration {
    std::string property;
    std::string value;
    bool important = false;
};

struct StyleRule {
    std::vector<Selector> selectors;
    std::vector<Declaration> declarations;
    std::vector<std::string> media;
};

struct Keyframe {
    std::vector<float> offsets;
    std::vector<Declaration> declarations;
};

struct KeyframesRule {
    std::string name;
    std::vector<Keyframe> frames;
};

struct CssImport {
    std::string url;
    std::string media;
};

struct FontFaceRule {
    std::string family;
    std::string src;
    std::string weight;
    std::string style;
    std::string unicode_range;
};

struct Node;

struct Stylesheet {
    std::vector<StyleRule> rules;
    // For a <style> or <link> inside a shadow root: the root and its host. The rules then match only
    // inside that shadow tree, plus :host and ::slotted(). Document sheets leave both null.
    const Node* scope = nullptr;
    const Node* scope_host = nullptr;
    std::vector<CssImport> imports;
    std::vector<KeyframesRule> keyframes;
    std::vector<FontFaceRule> font_faces;
};

Stylesheet parse_stylesheet(const std::string& css);
std::vector<Declaration> parse_declarations(const std::string& text);
bool parse_selector_list(const std::string& text, std::vector<Selector>& out);
bool media_matches(const std::string& query, int viewport_width, int viewport_height);
// What (prefers-color-scheme: dark) answers, in CSS and in matchMedia.
void set_prefers_dark_scheme(bool dark);
// A CSS color value, as <canvas> fillStyle and friends take it. alpha is 0..1.
bool css_color(const std::string& text, uint32_t& rgb, float& alpha);
