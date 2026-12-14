#include "dom/forms.h"

#include <cctype>
#include <cstdio>
#include <vector>

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string control_type(const Node* control) {
    std::string type = to_lower(control->attr("type"));
    if (control->tag == "button") return type.empty() ? "submit" : type;
    return type.empty() ? "text" : type;
}

const Node* root_of(const Node* node) {
    while (node->parent) node = node->parent;
    return node;
}

Node* root_of(Node* node) {
    while (node->parent) node = node->parent;
    return node;
}

const Node* find_by_id(const Node* node, const std::string& id) {
    if (node->type == NodeType::Element && node->attr("id") == id) return node;
    for (const auto& child : node->children) {
        if (const Node* found = find_by_id(child.get(), id)) return found;
    }
    return nullptr;
}

bool is_control(const Node* node) {
    if (node->type != NodeType::Element) return false;
    const std::string& tag = node->tag;
    return tag == "input" || tag == "button" || tag == "textarea" || tag == "select";
}

void collect_controls(const Node* node, const Node* form, std::vector<const Node*>& out) {
    if (is_control(node)) {
        if (form_owner(node) == form) out.push_back(node);
        return;
    }
    for (const auto& child : node->children) collect_controls(child.get(), form, out);
}

std::vector<const Node*> controls_of(const Node* form) {
    std::vector<const Node*> out;
    collect_controls(root_of(form), form, out);
    return out;
}

void append_encoded(std::string& out, const std::string& text) {
    for (char ch : text) {
        unsigned char c = (unsigned char)ch;
        if (std::isalnum(c) || c == '*' || c == '-' || c == '.' || c == '_') {
            out += ch;
        } else if (c == ' ') {
            out += '+';
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
}

void add_pair(std::string& body, const std::string& name, const std::string& value) {
    if (!body.empty()) body += '&';
    append_encoded(body, name);
    body += '=';
    append_encoded(body, value);
}

std::string with_crlf(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (c == '\r') continue;
        if (c == '\n') {
            out += "\r\n";
        } else {
            out += c;
        }
    }
    return out;
}

void uncheck_radios(Node* node, const std::string& name, const Node* form, const Node* keep) {
    if (node != keep && node->type == NodeType::Element && node->tag == "input" &&
        to_lower(node->attr("type")) == "radio" && node->attr("name") == name &&
        form_owner(node) == form) {
        node->attrs.erase("checked");
    }
    for (auto& child : node->children) uncheck_radios(child.get(), name, form, keep);
}

}  // namespace

const Node* form_owner(const Node* control) {
    if (!control) return nullptr;
    const std::string& form_id = control->attr("form");
    if (!form_id.empty()) {
        const Node* form = find_by_id(root_of(control), form_id);
        if (form && form->tag == "form") return form;
    }
    for (const Node* p = control->parent; p; p = p->parent) {
        if (p->type == NodeType::Element && p->tag == "form") return p;
    }
    return nullptr;
}

bool is_submit_button(const Node* control) {
    if (!control) return false;
    std::string type = control_type(control);
    if (control->tag == "button") return type == "submit";
    return control->tag == "input" && (type == "submit" || type == "image");
}

const Node* default_button(const Node* form) {
    for (const Node* control : controls_of(form)) {
        if (is_submit_button(control) && !control->attrs.count("disabled")) return control;
    }
    return nullptr;
}

bool build_submission(const Node* form, const Node* submitter, const Url& base,
                      FormSubmission& out, std::string& err) {
    std::string body;
    for (const Node* control : controls_of(form)) {
        const std::string& name = control->attr("name");
        if (name.empty() || control->attrs.count("disabled")) continue;

        std::string type = control_type(control);
        bool is_input = control->tag == "input";
        if (control->tag == "button" ||
            (is_input && (type == "submit" || type == "image" || type == "reset" ||
                          type == "button"))) {
            if (control == submitter && is_submit_button(control)) {
                add_pair(body, name, control->attr("value"));
            }
            continue;
        }
        if (is_input && type == "file") continue;
        if (is_input && (type == "checkbox" || type == "radio")) {
            if (control->attrs.count("checked")) {
                add_pair(body, name,
                         control->attrs.count("value") ? control->attr("value") : "on");
            }
            continue;
        }

        std::string value = control_value(control);
        if (control->tag == "textarea") value = with_crlf(value);
        add_pair(body, name, value);
    }

    std::string action = form->attr("action");
    std::string method = to_lower(form->attr("method"));
    if (submitter) {
        if (submitter->attrs.count("formaction")) action = submitter->attr("formaction");
        if (submitter->attrs.count("formmethod")) method = to_lower(submitter->attr("formmethod"));
    }

    if (!resolve_url(base, action, out.url, err)) return false;
    out.post = method == "post";
    if (out.post) {
        out.body = body;
    } else {
        out.url.path = out.url.path.substr(0, out.url.path.find('?')) + "?" + body;
        out.body.clear();
    }
    return true;
}

void toggle_checkbox(Node* checkbox) {
    if (checkbox->attrs.count("checked")) {
        checkbox->attrs.erase("checked");
    } else {
        checkbox->attrs["checked"] = "";
    }
}

void check_radio(Node* radio) {
    std::string name = radio->attr("name");
    if (!name.empty()) uncheck_radios(root_of(radio), name, form_owner(radio), radio);
    radio->attrs["checked"] = "";
}

void select_next_option(Node* select) {
    std::vector<const Node*> options = select_options(select);
    if (options.empty()) return;
    const Node* current = selected_option(select);
    size_t index = 0;
    for (size_t i = 0; i < options.size(); i++) {
        if (options[i] == current) index = i;
    }
    for (const Node* option : options) const_cast<Node*>(option)->attrs.erase("selected");
    const_cast<Node*>(options[(index + 1) % options.size()])->attrs["selected"] = "";
}

void insert_text(Node* control, const std::string& text) {
    std::string value = control_value(control);
    for (char c : text) {
        if ((c == '\n' || c == '\r') && control->tag != "textarea") continue;
        value += c;
    }
    control->attrs["value"] = value;
}

void delete_last_char(Node* control) {
    std::string value = control_value(control);
    if (!value.empty()) {
        size_t i = value.size() - 1;
        while (i > 0 && ((unsigned char)value[i] & 0xC0) == 0x80) i--;
        value.erase(i);
    }
    control->attrs["value"] = value;
}