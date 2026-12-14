#pragma once
#include <string>

#include "dom/dom.h"
#include "net/url.h"


struct FormSubmission {
    bool post = false;
    Url url;
    std::string body;
};

const Node* form_owner(const Node* control);
bool is_submit_button(const Node* control);
const Node* default_button(const Node* form);
bool build_submission(const Node* form, const Node* submitter, const Url& base,
                      FormSubmission& out, std::string& err);

void toggle_checkbox(Node* checkbox);
void check_radio(Node* radio);
void select_next_option(Node* select);
void insert_text(Node* control, const std::string& text);
void delete_last_char(Node* control);