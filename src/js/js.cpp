#include "js/js.h"

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <SDL.h>
#include <quickjs.h>

#include <cstring>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "css/animation.h"
#include "css/cascade.h"
#include "css/css.h"
#include "dom/html.h"
#include "ext/json.h"
#include "js/prelude.h"
#include "js/worker.h"
#include "ui/canvas.h"
#include "layout/style.h"
#include "net/http.h"
#include "net/storage.h"
#include "core/poll_loop.h"
#include "ext/extensions.h"
#include "media/media.h"

struct JsState;
struct World;

struct AsyncHttp {
    int id = 0;
    World* world = nullptr;
    std::string method;
    Url url;
    Url referer;
    std::string body;
    HttpHeaders headers;
    HttpProgress progress;
    std::mutex m;
    bool started = false;
    bool done = false;
    bool ready = false; // Accessed only on the owning thread.
    bool ok = false;
    HttpResponse response;
    Url final_url;
    std::string err;
};

struct World {
    JsState* state = nullptr;
    JSContext* ctx = nullptr;
    std::unordered_map<const Node*, JSValue> wrappers;
    std::string extension;
    std::string role;
};

struct JsState {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    World* world = nullptr;
    std::vector<std::unique_ptr<World>> worlds;
    ExtensionManager* extensions = nullptr;
    Animator* animator = nullptr;
    MediaManager* media = nullptr;
    LayoutBridge* layout = nullptr;
    std::function<void(const std::string&, const std::string&)> console;
    std::vector<std::shared_ptr<AsyncHttp>> http_jobs;
    PollLoop io_loop;
    int next_http = 1;
    std::vector<std::shared_ptr<WorkerThread>> workers;
    int next_worker = 1;
    std::string phase = "loading";
    Node* document = nullptr;
    Url url;
    int viewport_width = 1024;
    int viewport_height = 768;
    std::vector<std::unique_ptr<Node>> detached;
    std::unordered_set<const Node*> started_scripts;
    std::deque<Node*> pending_scripts;
    bool running_scripts = false;
    int script_budget = 40;
    int module_budget = 300;
    int inline_modules = 0;
    bool modules_started = false;
    std::deque<Node*> deferred_modules;
    std::vector<std::pair<std::string, std::string>> import_map;
    bool dirty = false;
    bool sheets_dirty = false;
    std::vector<const Node*> restyle_roots;
    bool restyle_overflow = false;
    bool has_navigation = false;
    Url navigation;
    std::chrono::steady_clock::time_point deadline;

    ~JsState();
    bool init(Node* doc, const Url& page_url, int width, int height, const std::string& extension,
              const std::string& role);
    World* create_world(const std::string& extension, const std::string& role);
    World* find_world(const std::string& extension, const std::string& role);
    void use(World* w);

    JSValue wrap(Node* node);
    JSValue wrap_list(const std::vector<const Node*>& nodes);
    Node* unwrap(JSValueConst value) const;

    bool connected(const Node* node) const;
    void touch(const Node* node, bool subtree, bool restyle = true);
    Node* adopt(std::unique_ptr<Node> node);
    std::unique_ptr<Node> take(Node* node);
    void insert(Node* parent, std::unique_ptr<Node> child, Node* before);
    bool move_into(Node* parent, Node* child, Node* before);
    void clear_children(Node* node);

    void queue_scripts(Node* node);
    void run_pending_scripts();
    void run_script(Node* script);
    void run_module(Node* script);
    void run_deferred_modules();
    void read_import_map(const std::string& text);
    bool resolve_specifier(const Url& base, const std::string& spec, std::string& out);
    JSValue compile_module(JSContext* context, const std::string& code, const std::string& name,
                           const std::string& meta_url);
    void set_current_script(Node* script);
    bool fetch(const Url& target, HttpResponse& response, Url& final_url, std::string& err);
    void inject(const std::vector<InjectedScript>& scripts, RunAt when);
    void call_ready(World* w, const char* state);
    void ready(const char* state);

    void arm_deadline();
    void pump_http();
    bool evaluate(World* w, const std::string& code, const std::string& name);
    JSValue call_global(World* w, const char* name, int argc, JSValue* argv);
    bool fire(Node* target, const std::string& type, bool bubbles, bool cancelable);
    void finish_entry();
    void report_exception();
};

namespace {

constexpr size_t kMemoryLimit = 256u * 1024 * 1024;
constexpr size_t kStackLimit = 4u * 1024 * 1024;
constexpr auto kTimeLimit = std::chrono::seconds(5);
constexpr int kMaxJobs = 100000;
const char* const kFragmentTag = "#document-fragment";

JSClassID g_node_class = 0;

JsState* state_of(JSContext* ctx) {
    World* w = static_cast<World*>(JS_GetContextOpaque(ctx));
    w->state->use(w);
    return w->state;
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string upper(std::string s) {
    for (char& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n\f");
    if (start == std::string::npos) return "";
    return s.substr(start, s.find_last_not_of(" \t\r\n\f") - start + 1);
}

std::string to_std(JSContext* ctx, JSValueConst value) {
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, value);
    if (!s) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return "";
    }
    std::string out(s, len);
    JS_FreeCString(ctx, s);
    return out;
}

std::string arg(JSContext* ctx, int argc, JSValueConst* argv, int i) {
    return i < argc ? to_std(ctx, argv[i]) : std::string();
}

JSValue str(JSContext* ctx, const std::string& s) { return JS_NewStringLen(ctx, s.data(), s.size()); }

void bytes_of(JSContext* ctx, JSValueConst value, std::string& out) {
    size_t size = 0;
    uint8_t* data = nullptr;
    if (JS_IsArrayBuffer(value)) {
        data = JS_GetArrayBuffer(ctx, &size, value);
    } else if (JS_GetTypedArrayType(value) >= 0) {
        data = JS_GetUint8Array(ctx, &size, value);
        if (!data) JS_FreeValue(ctx, JS_GetException(ctx));
    } else {
        out = to_std(ctx, value);
        return;
    }
    out.assign(reinterpret_cast<const char*>(data ? data : reinterpret_cast<const uint8_t*>("")), data ? size : 0);
}

bool is_fragment(const Node* n) { return n->type == NodeType::Element && n->tag == kFragmentTag; }

bool is_style_node(const Node* n) {
    return n->type == NodeType::Element && (n->tag == "style" || n->tag == "link");
}

bool has_style_node(const Node* n) {
    if (is_style_node(n)) return true;
    for (const auto& child : n->children) {
        if (has_style_node(child.get())) return true;
    }
    return false;
}

void collect_text(const Node* n, std::string& out) {
    if (n->type == NodeType::Text) {
        out += n->text;
        return;
    }
    for (const auto& child : n->children) collect_text(child.get(), out);
}

std::string escape(const std::string& s, bool attribute) {
    std::string out;
    for (char c : s) {
        if (c == '&') {
            out += "&amp;";
        } else if (c == '<' && !attribute) {
            out += "&lt;";
        } else if (c == '>' && !attribute) {
            out += "&gt;";
        } else if (c == '"' && attribute) {
            out += "&quot;";
        } else {
            out += c;
        }
    }
    return out;
}

void serialize(const Node* n, std::string& out) {
    if (n->type == NodeType::Text) {
        const Node* parent = n->parent;
        bool raw = parent && (parent->tag == "script" || parent->tag == "style");
        out += raw ? n->text : escape(n->text, false);
        return;
    }
    bool element = n->type == NodeType::Element && !is_fragment(n);
    if (element) {
        out += '<';
        out += n->tag;
        for (const auto& kv : n->attrs) {
            out += ' ';
            out += kv.first;
            out += "=\"";
            out += escape(kv.second, true);
            out += '"';
        }
        out += '>';
        if (is_void_element(n->tag)) return;
    }
    for (const auto& child : n->children) serialize(child.get(), out);
    if (element) out += "</" + n->tag + ">";
}

std::unique_ptr<Node> clone(const Node* n, bool deep) {
    auto copy = std::make_unique<Node>();
    copy->type = n->type;
    copy->tag = n->tag;
    copy->text = n->text;
    copy->attrs = n->attrs;
    if (deep) {
        for (const auto& child : n->children) copy->add_child(clone(child.get(), true));
    }
    return copy;
}

std::unique_ptr<Node> parse_fragment(const std::string& html) {
    std::unique_ptr<Node> parsed = parse_html("<html><head></head><body>" + html + "</body></html>");
    auto fragment = Node::make_element(kFragmentTag);
    Node* body = const_cast<Node*>(find_first(parsed.get(), "body"));
    Node* source = body ? body : parsed.get();
    for (auto& child : source->children) fragment->add_child(std::move(child));
    source->children.clear();
    return fragment;
}

void mark_started(const Node* n, std::unordered_set<const Node*>& started) {
    if (n->type == NodeType::Element && n->tag == "script") started.insert(n);
    for (const auto& child : n->children) mark_started(child.get(), started);
}

Node* sibling(Node* n, int step, bool elements) {
    Node* parent = n->parent;
    if (!parent) return nullptr;
    const auto& kids = parent->children;
    for (long i = 0; i < (long)kids.size(); i++) {
        if (kids[i].get() != n) continue;
        for (long j = i + step; j >= 0 && j < (long)kids.size(); j += step) {
            if (!elements || kids[j]->type == NodeType::Element) return kids[j].get();
        }
        return nullptr;
    }
    return nullptr;
}

Node* edge_child(Node* n, bool last, bool elements) {
    const auto& kids = n->children;
    for (size_t k = 0; k < kids.size(); k++) {
        Node* child = kids[last ? kids.size() - 1 - k : k].get();
        if (!elements || child->type == NodeType::Element) return child;
    }
    return nullptr;
}

Node* find_id(Node* n, const std::string& id) {
    for (const auto& child : n->children) {
        if (child->type == NodeType::Element && child->attr("id") == id) return child.get();
        if (Node* found = find_id(child.get(), id)) return found;
    }
    return nullptr;
}

JSValue node_list(JsState& S, Node* n, bool elements) {
    std::vector<const Node*> list;
    for (const auto& child : n->children) {
        if (!elements || child->type == NodeType::Element) list.push_back(child.get());
    }
    return S.wrap_list(list);
}

JSValue query(JSContext* ctx, JsState& S, Node* n, int argc, JSValueConst* argv, bool first) {
    std::string text = arg(ctx, argc, argv, 0);
    std::vector<Selector> selectors;
    if (!parse_selector_list(text, selectors)) {
        return JS_ThrowSyntaxError(ctx, "'%s' is not a valid selector", text.c_str());
    }
    std::vector<const Node*> found;
    select_elements(n, selectors, first, found);
    if (!first) return S.wrap_list(found);
    return found.empty() ? JS_NULL : S.wrap(const_cast<Node*>(found.front()));
}

JSValue set_text_content(JSContext* ctx, JsState& S, Node* n, int argc, JSValueConst* argv) {
    std::string value = argc > 0 && !JS_IsNull(argv[0]) ? to_std(ctx, argv[0]) : std::string();
    if (n->type == NodeType::Text) {
        n->text = value;
        S.touch(n, false, false);
    } else if (n->type == NodeType::Element) {
        S.clear_children(n);
        if (!value.empty()) S.insert(n, Node::make_text(value), nullptr);
    }
    return JS_UNDEFINED;
}

JSValue set_text_data(JSContext* ctx, JsState& S, Node* n, int argc, JSValueConst* argv) {
    if (n->type == NodeType::Text) {
        n->text = arg(ctx, argc, argv, 0);
        S.touch(n, false, false);
    }
    return JS_UNDEFINED;
}

JSValue set_inner_html(JSContext* ctx, JsState& S, Node* n, int argc, JSValueConst* argv) {
    if (n->type != NodeType::Element) return JS_UNDEFINED;
    std::unique_ptr<Node> fragment = parse_fragment(arg(ctx, argc, argv, 0));
    mark_started(fragment.get(), S.started_scripts);
    S.clear_children(n);
    S.insert(n, std::move(fragment), nullptr);
    return JS_UNDEFINED;
}

JSValue get_value(JSContext* ctx, JsState&, Node* n, int, JSValueConst*) {
    if (n->type != NodeType::Element) return JS_UNDEFINED;
    return str(ctx, n->tag == "option" ? option_value(n) : control_value(n));
}

JSValue set_value(JSContext* ctx, JsState& S, Node* n, int argc, JSValueConst* argv) {
    if (n->type != NodeType::Element) return JS_UNDEFINED;
    std::string value = arg(ctx, argc, argv, 0);
    if (n->tag == "select") {
        for (const Node* option : select_options(n)) {
            Node* o = const_cast<Node*>(option);
            if (option_value(o) == value) {
                o->attrs["selected"] = "";
            } else {
                o->attrs.erase("selected");
            }
        }
    } else {
        n->attrs["value"] = value;
    }
    S.touch(n, false);
    return JS_UNDEFINED;
}

using NodeFn = JSValue (*)(JSContext*, JsState&, Node*, int, JSValueConst*);

struct NodeAccessor {
    const char* name;
    NodeFn get;
    NodeFn set;
};

struct NodeMethod {
    const char* name;
    int length;
    NodeFn fn;
};

#define NODE_FN [](JSContext* ctx, JsState& S, Node* n, int argc, JSValueConst* argv) -> JSValue

const NodeAccessor kAccessors[] = {
    {"nodeType", NODE_FN {
         int type = n->type == NodeType::Text ? 3 : n->type == NodeType::Document ? 9 : is_fragment(n) ? 11 : 1;
         return JS_NewInt32(ctx, type);
     }, nullptr},
    {"nodeName", NODE_FN {
         if (n->type == NodeType::Text) return str(ctx, "#text");
         if (n->type == NodeType::Document) return str(ctx, "#document");
         return str(ctx, is_fragment(n) ? n->tag : upper(n->tag));
     }, nullptr},
    {"tagName", NODE_FN {
         return n->type == NodeType::Element && !is_fragment(n) ? str(ctx, upper(n->tag)) : JS_UNDEFINED;
     }, nullptr},
    {"localName", NODE_FN {
         return n->type == NodeType::Element && !is_fragment(n) ? str(ctx, n->tag) : JS_NULL;
     }, nullptr},
    {"parentNode", NODE_FN { return S.wrap(n->parent); }, nullptr},
    {"parentElement", NODE_FN {
         Node* parent = n->parent;
         return S.wrap(parent && parent->type == NodeType::Element ? parent : nullptr);
     }, nullptr},
    {"childNodes", NODE_FN { return node_list(S, n, false); }, nullptr},
    {"children", NODE_FN { return node_list(S, n, true); }, nullptr},
    {"childElementCount", NODE_FN {
         int count = 0;
         for (const auto& child : n->children) count += child->type == NodeType::Element ? 1 : 0;
         return JS_NewInt32(ctx, count);
     }, nullptr},
    {"firstChild", NODE_FN { return S.wrap(edge_child(n, false, false)); }, nullptr},
    {"lastChild", NODE_FN { return S.wrap(edge_child(n, true, false)); }, nullptr},
    {"firstElementChild", NODE_FN { return S.wrap(edge_child(n, false, true)); }, nullptr},
    {"lastElementChild", NODE_FN { return S.wrap(edge_child(n, true, true)); }, nullptr},
    {"nextSibling", NODE_FN { return S.wrap(sibling(n, 1, false)); }, nullptr},
    {"previousSibling", NODE_FN { return S.wrap(sibling(n, -1, false)); }, nullptr},
    {"nextElementSibling", NODE_FN { return S.wrap(sibling(n, 1, true)); }, nullptr},
    {"previousElementSibling", NODE_FN { return S.wrap(sibling(n, -1, true)); }, nullptr},
    {"textContent", NODE_FN {
         if (n->type == NodeType::Document) return JS_NULL;
         std::string text;
         collect_text(n, text);
         return str(ctx, text);
     }, set_text_content},
    {"nodeValue", NODE_FN { return n->type == NodeType::Text ? str(ctx, n->text) : JS_NULL; }, set_text_data},
    {"data", NODE_FN { return n->type == NodeType::Text ? str(ctx, n->text) : JS_UNDEFINED; }, set_text_data},
    {"innerHTML", NODE_FN {
         std::string html;
         for (const auto& child : n->children) serialize(child.get(), html);
         return str(ctx, html);
     }, set_inner_html},
    {"outerHTML", NODE_FN {
         std::string html;
         serialize(n, html);
         return str(ctx, html);
     }, nullptr},
    {"value", get_value, set_value},
    {"isConnected", NODE_FN { return JS_NewBool(ctx, S.connected(n)); }, nullptr},
    {"ownerDocument", NODE_FN {
         return n->type == NodeType::Document ? JS_NULL : S.wrap(S.document);
     }, nullptr},
};

const NodeMethod kMethods[] = {
    {"getAttribute", 1, NODE_FN {
         auto it = n->attrs.find(lower(arg(ctx, argc, argv, 0)));
         return it == n->attrs.end() ? JS_NULL : str(ctx, it->second);
     }},
    {"setAttribute", 2, NODE_FN {
         if (n->type != NodeType::Element) return JS_UNDEFINED;
         std::string name = lower(arg(ctx, argc, argv, 0));
         std::string value = arg(ctx, argc, argv, 1);
         auto it = n->attrs.find(name);
         if (it != n->attrs.end() && it->second == value) return JS_UNDEFINED;
         n->attrs[name] = value;
         S.touch(n, false);
         return JS_UNDEFINED;
     }},
    {"removeAttribute", 1, NODE_FN {
         if (n->attrs.erase(lower(arg(ctx, argc, argv, 0))) > 0) S.touch(n, false);
         return JS_UNDEFINED;
     }},
    {"hasAttribute", 1, NODE_FN {
         return JS_NewBool(ctx, n->attrs.count(lower(arg(ctx, argc, argv, 0))) > 0);
     }},
    {"getAttributeNames", 0, NODE_FN {
         JSValue names = JS_NewArray(ctx);
         uint32_t i = 0;
         for (const auto& kv : n->attrs) JS_SetPropertyUint32(ctx, names, i++, str(ctx, kv.first));
         return names;
     }},
    {"appendChild", 1, NODE_FN {
         Node* child = argc > 0 ? S.unwrap(argv[0]) : nullptr;
         if (!child) return JS_ThrowTypeError(ctx, "appendChild: argument is not a Node");
         if (!S.move_into(n, child, nullptr)) return JS_EXCEPTION;
         return JS_DupValue(ctx, argv[0]);
     }},
    {"insertBefore", 2, NODE_FN {
         Node* child = argc > 0 ? S.unwrap(argv[0]) : nullptr;
         Node* before = argc > 1 ? S.unwrap(argv[1]) : nullptr;
         if (!child) return JS_ThrowTypeError(ctx, "insertBefore: argument is not a Node");
         if (!S.move_into(n, child, before)) return JS_EXCEPTION;
         return JS_DupValue(ctx, argv[0]);
     }},
    {"removeChild", 1, NODE_FN {
         Node* child = argc > 0 ? S.unwrap(argv[0]) : nullptr;
         if (!child || child->parent != n) {
             return JS_ThrowTypeError(ctx, "removeChild: the node is not a child of this node");
         }
         S.adopt(S.take(child));
         return JS_DupValue(ctx, argv[0]);
     }},
    {"replaceChild", 2, NODE_FN {
         Node* fresh = argc > 0 ? S.unwrap(argv[0]) : nullptr;
         Node* old = argc > 1 ? S.unwrap(argv[1]) : nullptr;
         if (!fresh || !old || old->parent != n) {
             return JS_ThrowTypeError(ctx, "replaceChild: the node is not a child of this node");
         }
         if (fresh != old) {
             if (!S.move_into(n, fresh, old)) return JS_EXCEPTION;
             S.adopt(S.take(old));
         }
         return JS_DupValue(ctx, argv[1]);
     }},
    {"remove", 0, NODE_FN {
         if (n->parent) S.adopt(S.take(n));
         return JS_UNDEFINED;
     }},
    {"cloneNode", 1, NODE_FN {
         bool deep = argc > 0 && JS_ToBool(ctx, argv[0]) > 0;
         return S.wrap(S.adopt(clone(n, deep)));
     }},
    {"contains", 1, NODE_FN {
         for (Node* other = argc > 0 ? S.unwrap(argv[0]) : nullptr; other; other = other->parent) {
             if (other == n) return JS_NewBool(ctx, true);
         }
         return JS_NewBool(ctx, false);
     }},
    {"querySelector", 1, NODE_FN { return query(ctx, S, n, argc, argv, true); }},
    {"querySelectorAll", 1, NODE_FN { return query(ctx, S, n, argc, argv, false); }},
    {"matches", 1, NODE_FN {
         std::string text = arg(ctx, argc, argv, 0);
         std::vector<Selector> selectors;
         if (!parse_selector_list(text, selectors)) {
             return JS_ThrowSyntaxError(ctx, "'%s' is not a valid selector", text.c_str());
         }
         return JS_NewBool(ctx, element_matches(n, selectors));
     }},
    {"getElementById", 1, NODE_FN { return S.wrap(find_id(n, arg(ctx, argc, argv, 0))); }},
    {"createElement", 1, NODE_FN {
         return S.wrap(S.adopt(Node::make_element(lower(arg(ctx, argc, argv, 0)))));
     }},
    {"createTextNode", 1, NODE_FN { return S.wrap(S.adopt(Node::make_text(arg(ctx, argc, argv, 0)))); }},
    {"createComment", 1, NODE_FN { return S.wrap(S.adopt(Node::make_text(""))); }},
    {"createDocumentFragment", 0, NODE_FN { return S.wrap(S.adopt(Node::make_element(kFragmentTag))); }},
};

#undef NODE_FN

JSValue call_method(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    JsState* S = state_of(ctx);
    Node* n = S->unwrap(this_val);
    if (!n) return JS_ThrowTypeError(ctx, "Illegal invocation");
    return kMethods[magic].fn(ctx, *S, n, argc, argv);
}

JSValue call_getter(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    JsState* S = state_of(ctx);
    Node* n = S->unwrap(this_val);
    if (!n) return JS_ThrowTypeError(ctx, "Illegal invocation");
    return kAccessors[magic].get(ctx, *S, n, argc, argv);
}

JSValue call_setter(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv, int magic) {
    JsState* S = state_of(ctx);
    Node* n = S->unwrap(this_val);
    if (!n) return JS_ThrowTypeError(ctx, "Illegal invocation");
    return kAccessors[magic].set(ctx, *S, n, argc, argv);
}

JSValue api_resolve(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    std::string href = trim(arg(ctx, argc, argv, 0));
    Url result;
    std::string err;
    bool ok = false;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        Url base;
        ok = parse_url(arg(ctx, argc, argv, 1), base, err) && resolve_url(base, href, result, err);
    } else {
        ok = href.find("://") != std::string::npos && parse_url(href, result, err);
    }
    if (!ok) return JS_ThrowTypeError(ctx, "Invalid URL: %s", href.c_str());
    return str(ctx, result.to_string());
}

JSValue api_http(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    JsState* S = state_of(ctx);
    std::string method = upper(arg(ctx, argc, argv, 0));
    std::string href = arg(ctx, argc, argv, 1);
    Url target;
    std::string err;
    if (!resolve_url(S->url, href, target, err)) {
        return JS_ThrowTypeError(ctx, "bad url '%s': %s", href.c_str(), err.c_str());
    }

    HttpResponse response;
    Url final_url;
    bool ok = false;
    if (method == "GET") {
        ok = S->fetch(target, response, final_url, err);
    } else if (method == "POST") {
        ok = http_post(target, arg(ctx, argc, argv, 2), arg(ctx, argc, argv, 3), S->url, response, final_url, err);
    } else {
        return JS_ThrowTypeError(ctx, "HTTP method %s is not supported", method.c_str());
    }
    S->arm_deadline();
    if (!ok) return JS_ThrowTypeError(ctx, "%s", err.c_str());

    JSValue result = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, result, "status", JS_NewInt32(ctx, response.status));
    JS_SetPropertyStr(ctx, result, "url", str(ctx, final_url.to_string()));
    JS_SetPropertyStr(ctx, result, "body", str(ctx, response.body));
    JSValue headers = JS_NewObject(ctx);
    for (const auto& kv : response.headers) {
        JS_SetPropertyStr(ctx, headers, kv.first.c_str(), str(ctx, kv.second));
    }
    JS_SetPropertyStr(ctx, result, "headers", headers);
    return result;
}

#define API_FN [](JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) -> JSValue

struct ApiFunction {
    const char* name;
    int length;
    JSCFunction* fn;
};

const ApiFunction kApi[] = {
    {"log", 2, API_FN {
         std::string level = arg(ctx, argc, argv, 0);
         std::string text = arg(ctx, argc, argv, 1);
         std::printf("[js %s] %s\n", level.c_str(), text.c_str());
         JsState* S = state_of(ctx);
         if (S && S->console) S->console(level, text);
         return JS_UNDEFINED;
     }},
    {"url", 0, API_FN { return str(ctx, state_of(ctx)->url.to_string()); }},
    {"navigate", 1, API_FN {
         JsState* S = state_of(ctx);
         std::string href = trim(arg(ctx, argc, argv, 0));
         if (lower(href.substr(0, 11)) == "javascript:") return JS_UNDEFINED;
         Url target;
         std::string err;
         if (!resolve_url(S->url, href, target, err)) {
             return JS_ThrowTypeError(ctx, "cannot navigate to '%s': %s", href.c_str(), err.c_str());
         }
         S->navigation = target;
         S->has_navigation = true;
         return JS_UNDEFINED;
     }},
    {"resolve", 2, api_resolve},
    {"animate", 3, API_FN {
         JsState* S = state_of(ctx);
         Node* node = argc > 0 ? S->unwrap(argv[0]) : nullptr;
         Json frames, timing;
         std::string err;
         if (!S->animator || !node || !parse_json(arg(ctx, argc, argv, 1), frames, err) || !frames.is_array()) {
             return JS_NewInt32(ctx, 0);
         }
         parse_json(arg(ctx, argc, argv, 2), timing, err);
         std::vector<Animator::ScriptFrame> list;
         for (const Json& f : frames.items) {
             if (!f.is_array() || f.items.size() < 2) continue;
             Animator::ScriptFrame frame;
             frame.offset = (float)f.items[0].number;
             frame.css = f.items[1].text;
             if (f.items.size() > 2) frame.easing = f.items[2].text;
             list.push_back(std::move(frame));
         }
         auto number = [&](const char* key, double fallback) {
             const Json* v = timing.is_object() ? timing.get(key) : nullptr;
             return v && v->type == Json::Type::Number ? v->number : fallback;
         };
         Animator::ScriptTiming t;
         t.duration = number("duration", 0);
         t.delay = number("delay", 0);
         t.iterations = number("iterations", 1);
         t.direction = timing.string_or("direction", "normal");
         t.fill = timing.string_or("fill", "auto");
         t.easing = timing.string_or("easing", "linear");
         return JS_NewInt32(ctx, S->animator->script_animate(node, list, t, animation_clock_ms()));
     }},
    {"anim_control", 3, API_FN {
         JsState* S = state_of(ctx);
         int32_t id = 0;
         double value = 0;
         if (argc > 0) JS_ToInt32(ctx, &id, argv[0]);
         if (argc > 2) JS_ToFloat64(ctx, &value, argv[2]);
         if (S->animator) S->animator->script_control(id, arg(ctx, argc, argv, 1), value, animation_clock_ms());
         return JS_UNDEFINED;
     }},
    {"anim_state", 1, API_FN {
         JsState* S = state_of(ctx);
         int32_t id = 0;
         if (argc > 0) JS_ToInt32(ctx, &id, argv[0]);
         double current = 0;
         std::string state;
         if (!S->animator || !S->animator->script_state(id, animation_clock_ms(), current, state)) return JS_NULL;
         JSValue out = JS_NewArray(ctx);
         JS_SetPropertyUint32(ctx, out, 0, JS_NewFloat64(ctx, current));
         JS_SetPropertyUint32(ctx, out, 1, str(ctx, state));
         return out;
     }},
    {"storage_load", 0, API_FN {
         JsState* S = state_of(ctx);
         return str(ctx, local_storage_load(storage_origin(S->url)));
     }},
    {"storage_save", 1, API_FN {
         JsState* S = state_of(ctx);
         local_storage_save(storage_origin(S->url), arg(ctx, argc, argv, 0));
         return JS_UNDEFINED;
     }},
    {"media_control", 3, API_FN {
         JsState* S = state_of(ctx);
         Node* node = argc > 0 ? S->unwrap(argv[0]) : nullptr;
         double value = 0;
         if (argc > 2) JS_ToFloat64(ctx, &value, argv[2]);
         if (!S->media || !node) return JS_NewBool(ctx, false);
         return JS_NewBool(ctx, S->media->control(node, S->url, arg(ctx, argc, argv, 1), value));
     }},
        {"http_start", 4, API_FN {
         JsState* S = state_of(ctx);
         auto job = std::make_shared<AsyncHttp>();
         job->method = upper(arg(ctx, argc, argv, 0));
         std::string href = arg(ctx, argc, argv, 1);
         std::string err;
         if (!resolve_url(S->url, href, job->url, err)) {
             return JS_ThrowTypeError(ctx, "bad url '%s': %s", href.c_str(), err.c_str());
         }
         if (argc > 2 && !JS_IsUndefined(argv[2]) && !JS_IsNull(argv[2])) bytes_of(ctx, argv[2], job->body);
         if (argc > 3 && JS_IsArray(argv[3])) {
             int64_t length = 0;
             JS_GetLength(ctx, argv[3], &length);
             for (int64_t i = 0; i + 1 < length; i += 2) {
                 JSValue k = JS_GetPropertyInt64(ctx, argv[3], i);
                 JSValue v = JS_GetPropertyInt64(ctx, argv[3], i + 1);
                 job->headers.push_back({to_std(ctx, k), to_std(ctx, v)});
                 JS_FreeValue(ctx, k);
                 JS_FreeValue(ctx, v);
             }
         }
         job->id = S->next_http++;
         job->world = S->world;
         job->referer = S->url;
         S->http_jobs.push_back(job);
         S->pump_http();
         return JS_NewInt32(ctx, job->id);
     }},
    {"http_poll", 0, API_FN {
         JsState* S = state_of(ctx);
         S->io_loop.poll();
         JSValue list = JS_NewArray(ctx);
         uint32_t n = 0;
         for (size_t i = 0; i < S->http_jobs.size();) {
             std::shared_ptr<AsyncHttp> job = S->http_jobs[i];
             std::lock_guard<std::mutex> lock(job->m);
             if (job->world != S->world || !job->ready) {
                 i++;
                 continue;
             }
             JSValue r = JS_NewObject(ctx);
             JS_SetPropertyStr(ctx, r, "id", JS_NewInt32(ctx, job->id));
             if (job->ok) {
                 JS_SetPropertyStr(ctx, r, "status", JS_NewInt32(ctx, job->response.status));
                 JS_SetPropertyStr(ctx, r, "url", str(ctx, job->final_url.to_string()));
                 JS_SetPropertyStr(ctx, r, "body", JS_NewArrayBufferCopy(
                     ctx, reinterpret_cast<const uint8_t*>(job->response.body.data()), job->response.body.size()));
                 JSValue headers = JS_NewObject(ctx);
                 for (const auto& kv : job->response.headers) {
                     JS_SetPropertyStr(ctx, headers, kv.first.c_str(), str(ctx, kv.second));
                 }
                 JS_SetPropertyStr(ctx, r, "headers", headers);
             } else {
                 JS_SetPropertyStr(ctx, r, "error", str(ctx, job->err.empty() ? "network error" : job->err));
             }
             JS_SetPropertyUint32(ctx, list, n++, r);
             S->http_jobs.erase(S->http_jobs.begin() + (long)i);
         }
         S->pump_http();
         S->arm_deadline();
         return list;
     }},
    {"http_cancel", 1, API_FN {
         JsState* S = state_of(ctx);
         int32_t id = 0;
         if (argc > 0) JS_ToInt32(ctx, &id, argv[0]);
         for (size_t i = 0; i < S->http_jobs.size(); i++) {
             if (S->http_jobs[i]->id != id) continue;
             S->http_jobs[i]->progress.cancel = true;
             S->http_jobs.erase(S->http_jobs.begin() + (long)i);
             break;
         }
         S->pump_http();
         return JS_UNDEFINED;
     }},
    {"bytes", 3, API_FN {
         std::string op = arg(ctx, argc, argv, 0);
         std::string data;
         if (op == "decode") {
             if (argc > 1) bytes_of(ctx, argv[1], data);
             return str(ctx, data);
         }
         if (op == "encode") {
             data = arg(ctx, argc, argv, 1);
             return JS_NewArrayBufferCopy(ctx, reinterpret_cast<const uint8_t*>(data.data()), data.size());
         }
         if (op == "base64") {
             if (argc > 1) bytes_of(ctx, argv[1], data);
             static const char* const chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
             std::string out;
             out.reserve((data.size() + 2) / 3 * 4);
             for (size_t i = 0; i < data.size(); i += 3) {
                 uint32_t v = (uint8_t)data[i] << 16;
                 if (i + 1 < data.size()) v |= (uint8_t)data[i + 1] << 8;
                 if (i + 2 < data.size()) v |= (uint8_t)data[i + 2];
                 out += chars[(v >> 18) & 63];
                 out += chars[(v >> 12) & 63];
                 out += i + 1 < data.size() ? chars[(v >> 6) & 63] : '=';
                 out += i + 2 < data.size() ? chars[v & 63] : '=';
             }
             return str(ctx, out);
         }
         if (op == "random") {
             int32_t n = 0;
             if (argc > 1) JS_ToInt32(ctx, &n, argv[1]);
             if (n < 0 || n > 65536) return JS_ThrowRangeError(ctx, "getRandomValues: too many bytes");
             std::string out((size_t)n, '\0');
             if (n > 0 && RAND_bytes(reinterpret_cast<unsigned char*>(&out[0]), n) != 1) {
                 return JS_ThrowInternalError(ctx, "no random numbers available");
             }
             return JS_NewArrayBufferCopy(ctx, reinterpret_cast<const uint8_t*>(out.data()), out.size());
         }
         if (op == "digest") {
             if (argc > 1) bytes_of(ctx, argv[1], data);
             std::string name = upper(arg(ctx, argc, argv, 2));
             const EVP_MD* md = name == "SHA-1" ? EVP_sha1() : name == "SHA-256" ? EVP_sha256()
                              : name == "SHA-384" ? EVP_sha384() : name == "SHA-512" ? EVP_sha512() : nullptr;
             if (!md) return JS_ThrowTypeError(ctx, "digest: %s is not supported", name.c_str());
             unsigned char out[EVP_MAX_MD_SIZE];
             unsigned int len = 0;
             if (EVP_Digest(data.data(), data.size(), out, &len, md, nullptr) != 1) {
                 return JS_ThrowInternalError(ctx, "digest failed");
             }
             return JS_NewArrayBufferCopy(ctx, out, len);
         }
         return JS_ThrowTypeError(ctx, "bytes: unknown operation %s", op.c_str());
     }},
    {"mse", 4, API_FN {
         JsState* S = state_of(ctx);
         if (!S->media) return JS_ThrowTypeError(ctx, "media playback is not available");
         MediaManager& m = *S->media;
         std::string op = arg(ctx, argc, argv, 0);
         auto num = [&](int i) {
             double v = 0;
             if (i < argc) JS_ToFloat64(ctx, &v, argv[i]);
             return v;
         };
         auto id = [&](int i) { return (int)num(i); };
         if (op == "supported") return JS_NewBool(ctx, MediaManager::mse_supported(arg(ctx, argc, argv, 1)));
         if (op == "create") return JS_NewInt32(ctx, m.mse_create());
         if (op == "url") {
             m.mse_register_url(id(1), arg(ctx, argc, argv, 2));
             return JS_UNDEFINED;
         }
         if (op == "blob") {
             std::string data;
             if (argc > 2) bytes_of(ctx, argv[2], data);
             m.blob_register(arg(ctx, argc, argv, 1), std::move(data));
             return JS_UNDEFINED;
         }
         if (op == "revoke") {
             m.blob_revoke(arg(ctx, argc, argv, 1));
             return JS_UNDEFINED;
         }
         if (op == "attach") {
             Node* node = argc > 1 ? S->unwrap(argv[1]) : nullptr;
             return JS_NewBool(ctx, m.mse_attach(node, id(2), arg(ctx, argc, argv, 3)));
         }
         if (op == "detach") m.mse_detach(id(1));
         else if (op == "add") return JS_NewInt32(ctx, m.mse_add(id(1), arg(ctx, argc, argv, 2)));
         else if (op == "append") {
             std::string data;
             if (argc > 2) bytes_of(ctx, argv[2], data);
             return JS_NewBool(ctx, m.mse_append(id(1), reinterpret_cast<const uint8_t*>(data.data()), data.size()));
         } else if (op == "pending") return JS_NewInt32(ctx, m.mse_pending(id(1)));
         else if (op == "buffered") {
             JSValue list = JS_NewArray(ctx);
             uint32_t n = 0;
             for (const auto& r : m.mse_buffered(id(1))) {
                 JS_SetPropertyUint32(ctx, list, n++, JS_NewFloat64(ctx, r.first));
                 JS_SetPropertyUint32(ctx, list, n++, JS_NewFloat64(ctx, r.second));
             }
             return list;
         } else if (op == "remove") m.mse_remove(id(1), num(2), num(3));
         else if (op == "abort") m.mse_abort(id(1));
         else if (op == "set") m.mse_set(id(1), arg(ctx, argc, argv, 2), num(3));
         else if (op == "type") return JS_NewBool(ctx, m.mse_change_type(id(1), arg(ctx, argc, argv, 2)));
         else if (op == "drop") m.mse_remove_buffer(id(1));
         else if (op == "duration") m.mse_duration(id(1), num(2));
         else if (op == "end") m.mse_end(id(1));
         else return JS_ThrowTypeError(ctx, "mse: unknown operation %s", op.c_str());
         return JS_UNDEFINED;
     }},
    {"media_state", 1, API_FN {
         JsState* S = state_of(ctx);
         Node* node = argc > 0 ? S->unwrap(argv[0]) : nullptr;
         if (!S->media || !node) return JS_NULL;
         MediaInfo i = S->media->state(node);
         JSValue o = JS_NewObject(ctx);
         auto num = [&](const char* key, double v) { JS_SetPropertyStr(ctx, o, key, JS_NewFloat64(ctx, v)); };
         auto flag = [&](const char* key, bool v) { JS_SetPropertyStr(ctx, o, key, JS_NewBool(ctx, v)); };
         flag("exists", i.exists);
         flag("paused", i.paused);
         flag("ended", i.ended);
         flag("seeking", i.seeking);
         flag("muted", i.muted);
         num("currentTime", i.current);
         num("duration", i.duration);
         num("bufferedEnd", i.buffered_end);
         num("volume", i.volume);
         num("rate", i.rate);
         num("readyState", i.ready_state);
         num("networkState", i.network_state);
         num("videoWidth", i.width);
         num("videoHeight", i.height);
         num("error", i.error);
         flag("mse", i.mse);
         JSValue ranges = JS_NewArray(ctx);
         uint32_t count = 0;
         for (const auto& r : i.buffered) {
             JS_SetPropertyUint32(ctx, ranges, count++, JS_NewFloat64(ctx, r.first));
             JS_SetPropertyUint32(ctx, ranges, count++, JS_NewFloat64(ctx, r.second));
         }
         JS_SetPropertyStr(ctx, o, "buffered", ranges);
         JS_SetPropertyStr(ctx, o, "src", str(ctx, i.src));
         JS_SetPropertyStr(ctx, o, "errorMessage", str(ctx, i.error_text));
         return o;
     }},
    {"http", 4, api_http},
    {"layout_box", 2, API_FN {
         JsState* S = state_of(ctx);
         Node* node = argc > 0 ? S->unwrap(argv[0]) : nullptr;
         bool flush = argc < 2 || JS_ToBool(ctx, argv[1]);
         LayoutBox b;
         if (!S->layout || !node || !S->layout->layout_box(node, flush, b)) return JS_NULL;
         JSValue a = JS_NewArray(ctx);
         int values[13] = {b.x, b.y, b.w, b.h, b.fixed ? 1 : 0, b.border[0], b.border[1], b.border[2], b.border[3],
                           b.padding[0], b.padding[1], b.padding[2], b.padding[3]};
         for (uint32_t i = 0; i < 13; i++) JS_SetPropertyUint32(ctx, a, i, JS_NewInt32(ctx, values[i]));
         return a;
     }},
    {"layout_scroll", 1, API_FN {
         JsState* S = state_of(ctx);
         if (!S->layout) return JS_NewInt32(ctx, 0);
         if (argc > 0 && !JS_IsUndefined(argv[0])) {
             double y = 0;
             JS_ToFloat64(ctx, &y, argv[0]);
             if (std::isfinite(y)) S->layout->layout_scroll_to((int)std::lround(y));
         }
         return JS_NewInt32(ctx, S->layout->layout_scroll());
     }},
    {"layout_height", 0, API_FN {
         JsState* S = state_of(ctx);
         return JS_NewInt32(ctx, S->layout ? S->layout->layout_height() : 0);
     }},
    {"layout_box_scroll", 2, API_FN {
         JsState* S = state_of(ctx);
         Node* node = argc > 0 ? S->unwrap(argv[0]) : nullptr;
         if (!S->layout || !node) return JS_NULL;
         if (argc > 1 && !JS_IsUndefined(argv[1])) {
             double v = 0;
             JS_ToFloat64(ctx, &v, argv[1]);
             if (std::isfinite(v)) S->layout->layout_set_box_scroll(node, (int)std::lround(v));
         }
         int offset = 0, extent = 0;
         if (!S->layout->layout_box_scroll(node, offset, extent)) return JS_NULL;
         JSValue a = JS_NewArray(ctx);
         JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, offset));
         JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, extent));
         return a;
     }},
    {"layout_at", 2, API_FN {
         JsState* S = state_of(ctx);
         double x = 0, y = 0;
         if (argc > 0) JS_ToFloat64(ctx, &x, argv[0]);
         if (argc > 1) JS_ToFloat64(ctx, &y, argv[1]);
         if (!S->layout || !std::isfinite(x) || !std::isfinite(y)) return JS_NULL;
         const Node* node = S->layout->layout_element_at((int)x, (int)y);
         return node ? S->wrap(const_cast<Node*>(node)) : JS_NULL;
     }},
    {"layout_style", 1, API_FN {
         JsState* S = state_of(ctx);
         Node* node = argc > 0 ? S->unwrap(argv[0]) : nullptr;
         std::vector<std::pair<std::string, std::string>> props;
         if (!S->layout || !node || !S->layout->layout_style(node, props)) return JS_NULL;
         JSValue o = JS_NewObject(ctx);
         for (const auto& p : props) JS_SetPropertyStr(ctx, o, p.first.c_str(), str(ctx, p.second));
         return o;
     }},
    {"layout_var", 2, API_FN {
         JsState* S = state_of(ctx);
         Node* node = argc > 0 ? S->unwrap(argv[0]) : nullptr;
         if (!S->layout || !node) return str(ctx, "");
         return str(ctx, S->layout->layout_variable(node, arg(ctx, argc, argv, 1)));
     }},
    {"worker", 5, API_FN {
         JsState* S = state_of(ctx);
         std::string op = arg(ctx, argc, argv, 0);
         int32_t id = 0;
         if (op == "start") {
             int alive = 0;
             for (auto& w : S->workers) alive += w->finished ? 0 : 1;
             if (alive >= 16) return JS_ThrowRangeError(ctx, "Too many workers on this page");
             Url target;
             std::string err;
             if (!parse_url(arg(ctx, argc, argv, 1), target, err)) return JS_ThrowSyntaxError(ctx, "Invalid worker URL");
             auto w = std::make_shared<WorkerThread>();
             w->id = S->next_worker++;
             w->url = target;
             w->referer = S->url;
             w->source = arg(ctx, argc, argv, 2);
             w->module = arg(ctx, argc, argv, 3) == "module";
             w->name = arg(ctx, argc, argv, 4);
             S->workers.push_back(w);
             start_worker(w);
             return JS_NewInt32(ctx, w->id);
         }
         if (argc > 1) JS_ToInt32(ctx, &id, argv[1]);
         if (op == "post") {
             for (auto& w : S->workers) {
                 if (w->id != id) continue;
                 std::lock_guard<std::mutex> lock(w->m);
                 w->inbox.push_back(arg(ctx, argc, argv, 2));
                 w->wake.notify_one();
             }
             return JS_UNDEFINED;
         }
         if (op == "stop") {
             for (auto it = S->workers.begin(); it != S->workers.end(); ++it) {
                 if ((*it)->id != id) continue;
                 (*it)->stop = true;
                 (*it)->wake.notify_one();
                 S->workers.erase(it);
                 break;
             }
             return JS_UNDEFINED;
         }
         JSValue events = JS_NewArray(ctx);
         uint32_t n = 0;
         for (auto it = S->workers.begin(); it != S->workers.end();) {
             auto& w = *it;
             std::deque<std::pair<std::string, std::string>> out;
             bool finished = w->finished;
             {
                 std::lock_guard<std::mutex> lock(w->m);
                 out.swap(w->outbox);
             }
             for (auto& e : out) {
                 JSValue item = JS_NewArray(ctx);
                 JS_SetPropertyUint32(ctx, item, 0, JS_NewInt32(ctx, w->id));
                 JS_SetPropertyUint32(ctx, item, 1, str(ctx, e.first));
                 JS_SetPropertyUint32(ctx, item, 2, str(ctx, e.second));
                 JS_SetPropertyUint32(ctx, events, n++, item);
             }
             if (finished) {
                 JSValue item = JS_NewArray(ctx);
                 JS_SetPropertyUint32(ctx, item, 0, JS_NewInt32(ctx, w->id));
                 JS_SetPropertyUint32(ctx, item, 1, str(ctx, "closed"));
                 JS_SetPropertyUint32(ctx, item, 2, str(ctx, ""));
                 JS_SetPropertyUint32(ctx, events, n++, item);
                 it = S->workers.erase(it);
             } else {
                 ++it;
             }
         }
         return events;
     }},
    {"canvas", 10, API_FN {
         Node* node = argc > 1 ? state_of(ctx)->unwrap(argv[1]) : nullptr;
         std::string op = arg(ctx, argc, argv, 0);
         if (!node) return JS_UNDEFINED;
         auto num = [&](int i, double fallback = 0) {
             double v = fallback;
             if (i < argc && !JS_IsUndefined(argv[i])) JS_ToFloat64(ctx, &v, argv[i]);
             return std::isfinite(v) ? v : fallback;
         };
         auto flag = [&](int i) { return i < argc && JS_ToBool(ctx, argv[i]); };
         if (op == "loadImage") {
             canvas::request_image(node);
             return JS_UNDEFINED;
         }
         if (op == "imageSize") {
             int w = 0, h = 0;
             if (CanvasSurface* c = canvas::get(node, false)) {
                 w = c->width();
                 h = c->height();
             } else if (SDL_Surface* s = canvas::image_for(node)) {
                 w = s->w;
                 h = s->h;
             } else {
                 return JS_NULL;
             }
             JSValue a = JS_NewArray(ctx);
             JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, w));
             JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, h));
             return a;
         }
         CanvasSurface* c = canvas::get(node, true);
         if (!c) return JS_UNDEFINED;
         CanvasState& st = c->state();
         auto drew = [&]() {
             canvas::mark_dirty(node);
             return JS_UNDEFINED;
         };
         if (op == "size") {
             c->resize((int)num(2, 300), (int)num(3, 150));
             return drew();
         }
         if (op == "save") { c->save(); return JS_UNDEFINED; }
         if (op == "restore") { c->restore(); return JS_UNDEFINED; }
         if (op == "reset") {
             std::fill(c->pixels().begin(), c->pixels().end(), 0u);
             c->reset();
             return drew();
         }
         if (op == "transform" || op == "setTransform") {
             double v[6];
             for (int i = 0; i < 6; i++) v[i] = num(2 + i, (i == 0 || i == 3) ? 1 : 0);
             if (op == "transform") c->transform(v[0], v[1], v[2], v[3], v[4], v[5]);
             else c->set_transform(v[0], v[1], v[2], v[3], v[4], v[5]);
             return JS_UNDEFINED;
         }
         if (op == "getTransform") {
             JSValue a = JS_NewArray(ctx);
             for (uint32_t i = 0; i < 6; i++) JS_SetPropertyUint32(ctx, a, i, JS_NewFloat64(ctx, st.m[i]));
             return a;
         }
         if (op == "beginPath") { c->begin_path(); return JS_UNDEFINED; }
         if (op == "moveTo") { c->move_to(num(2), num(3)); return JS_UNDEFINED; }
         if (op == "lineTo") { c->line_to(num(2), num(3)); return JS_UNDEFINED; }
         if (op == "quadraticCurveTo") { c->quadratic_to(num(2), num(3), num(4), num(5)); return JS_UNDEFINED; }
         if (op == "bezierCurveTo") {
             c->bezier_to(num(2), num(3), num(4), num(5), num(6), num(7));
             return JS_UNDEFINED;
         }
         if (op == "arc") { c->arc(num(2), num(3), num(4), num(5), num(6), flag(7)); return JS_UNDEFINED; }
         if (op == "arcTo") { c->arc_to(num(2), num(3), num(4), num(5), num(6)); return JS_UNDEFINED; }
         if (op == "ellipse") {
             c->ellipse(num(2), num(3), num(4), num(5), num(6), num(7), num(8), flag(9));
             return JS_UNDEFINED;
         }
         if (op == "rect") { c->rect(num(2), num(3), num(4), num(5)); return JS_UNDEFINED; }
         if (op == "roundRect") { c->round_rect(num(2), num(3), num(4), num(5), num(6)); return JS_UNDEFINED; }
         if (op == "closePath") { c->close_path(); return JS_UNDEFINED; }
         if (op == "fill") { c->fill(flag(2)); return drew(); }
         if (op == "stroke") { c->stroke(); return drew(); }
         if (op == "clip") { c->clip(flag(2)); return JS_UNDEFINED; }
         if (op == "isPointInPath") return JS_NewBool(ctx, c->is_point_in_path(num(2), num(3), flag(4)));
         if (op == "fillRect") { c->fill_rect(num(2), num(3), num(4), num(5)); return drew(); }
         if (op == "strokeRect") { c->stroke_rect(num(2), num(3), num(4), num(5)); return drew(); }
         if (op == "clearRect") { c->clear_rect(num(2), num(3), num(4), num(5)); return drew(); }
         if (op == "fillStyle" || op == "strokeStyle" || op == "shadowColor") {
             uint32_t argb = 0;
             if (!canvas::parse_color(arg(ctx, argc, argv, 2), argb)) return JS_FALSE;
             if (op == "shadowColor") {
                 st.shadow_color = argb;
             } else {
                 CanvasPaint& p = op == "fillStyle" ? st.fill : st.stroke;
                 p.color = argb;
                 p.gradient.reset();
             }
             return JS_TRUE;
         }
         if (op == "fillGradient" || op == "strokeGradient") {
             JSValueConst list = argc > 2 ? argv[2] : JS_UNDEFINED;
             int64_t n = 0;
             if (!JS_IsArray(list) || JS_GetLength(ctx, list, &n) < 0 || n < 7) return JS_FALSE;
             auto at = [&](int64_t i) {
                 JSValue v = JS_GetPropertyInt64(ctx, list, i);
                 double d = 0;
                 JS_ToFloat64(ctx, &d, v);
                 JS_FreeValue(ctx, v);
                 return d;
             };
             auto g = std::make_shared<CanvasGradient>();
             g->radial = at(0) != 0;
             g->x0 = at(1);
             g->y0 = at(2);
             g->r0 = at(3);
             g->x1 = at(4);
             g->y1 = at(5);
             g->r1 = at(6);
             for (int64_t i = 7; i + 1 < n; i += 2) {
                 JSValue color = JS_GetPropertyInt64(ctx, list, i + 1);
                 uint32_t argb = 0;
                 bool ok = canvas::parse_color(to_std(ctx, color), argb);
                 JS_FreeValue(ctx, color);
                 if (ok) g->stops.emplace_back(std::max(0.0, std::min(1.0, at(i))), argb);
             }
             std::stable_sort(g->stops.begin(), g->stops.end(),
                              [](const std::pair<double, uint32_t>& a, const std::pair<double, uint32_t>& b) {
                                  return a.first < b.first;
                              });
             CanvasPaint& p = op == "fillGradient" ? st.fill : st.stroke;
             p.gradient = g;
             return JS_TRUE;
         }
         if (op == "lineWidth") { double v = num(2, -1); if (v > 0) st.line_width = v; return JS_UNDEFINED; }
         if (op == "miterLimit") { double v = num(2, -1); if (v > 0) st.miter_limit = v; return JS_UNDEFINED; }
         if (op == "globalAlpha") { double v = num(2, -1); if (v >= 0 && v <= 1) st.alpha = v; return JS_UNDEFINED; }
         if (op == "lineDashOffset") { st.dash_offset = num(2); return JS_UNDEFINED; }
         if (op == "shadowBlur") { st.shadow_blur = std::max(0.0, num(2)); return JS_UNDEFINED; }
         if (op == "shadowOffsetX") { st.shadow_x = num(2); return JS_UNDEFINED; }
         if (op == "shadowOffsetY") { st.shadow_y = num(2); return JS_UNDEFINED; }
         if (op == "smoothing") { st.smoothing = flag(2); return JS_UNDEFINED; }
         if (op == "lineDash") {
             st.dash.clear();
             JSValueConst list = argc > 2 ? argv[2] : JS_UNDEFINED;
             int64_t n = 0;
             if (JS_IsArray(list) && JS_GetLength(ctx, list, &n) >= 0) {
                 for (int64_t i = 0; i < n && i < 64; i++) {
                     JSValue v = JS_GetPropertyInt64(ctx, list, i);
                     double d = 0;
                     JS_ToFloat64(ctx, &d, v);
                     JS_FreeValue(ctx, v);
                     if (!std::isfinite(d) || d < 0) {
                         st.dash.clear();
                         return JS_UNDEFINED;
                     }
                     st.dash.push_back(d);
                 }
                 if (st.dash.size() % 2) st.dash.insert(st.dash.end(), st.dash.begin(), st.dash.end());
             }
             return JS_UNDEFINED;
         }
         if (op == "lineCap" || op == "lineJoin" || op == "composite" || op == "textAlign" || op == "textBaseline") {
             static const std::vector<std::string> caps = {"butt", "round", "square"};
             static const std::vector<std::string> joins = {"miter", "round", "bevel"};
             static const std::vector<std::string> composites = {
                 "source-over", "destination-out", "copy", "lighter", "destination-over", "source-atop",
                 "destination-in", "source-in", "xor"};
             static const std::vector<std::string> aligns = {"start", "end", "left", "right", "center"};
             static const std::vector<std::string> baselines = {"alphabetic", "top", "hanging", "middle",
                                                                "ideographic", "bottom"};
             const std::vector<std::string>& names = op == "lineCap" ? caps : op == "lineJoin" ? joins
                                                     : op == "composite" ? composites
                                                     : op == "textAlign" ? aligns : baselines;
             std::string v = arg(ctx, argc, argv, 2);
             auto it = std::find(names.begin(), names.end(), v);
             if (it == names.end()) return JS_FALSE;
             int index = (int)(it - names.begin());
             if (op == "lineCap") st.line_cap = index;
             if (op == "lineJoin") st.line_join = index;
             if (op == "composite") st.composite = index;
             if (op == "textAlign") st.text_align = index;
             if (op == "textBaseline") st.text_baseline = index;
             return JS_TRUE;
         }
         if (op == "font") {
             FontKey key;
             if (!canvas::parse_font(arg(ctx, argc, argv, 2), key)) return JS_FALSE;
             st.font = key;
             return JS_TRUE;
         }
         const canvas::TextBackend& text = canvas::text_backend();
         if (op == "measureText") {
             std::string s = arg(ctx, argc, argv, 2);
             JSValue a = JS_NewArray(ctx);
             JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, text.measure ? text.measure(s, st.font) : 0));
             JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, text.ascent ? text.ascent(st.font) : st.font.px));
             JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, text.descent ? text.descent(st.font) : st.font.px / 4));
             return a;
         }
         if (op == "fillText" || op == "strokeText") {
             std::string s = arg(ctx, argc, argv, 2);
             if (s.empty() || !text.render) return JS_UNDEFINED;
             for (char& ch : s) {
                 if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
             }
             SDL_Surface* glyphs = text.render(s, st.font);
             if (!glyphs) return JS_UNDEFINED;
             double w = glyphs->w;
             int ascent = text.ascent ? text.ascent(st.font) : st.font.px;
             int descent = text.descent ? text.descent(st.font) : st.font.px / 4;
             double x = num(3), y = num(4);
             double max_w = argc > 5 && !JS_IsUndefined(argv[5]) ? num(5, -1) : -1;
             double sx = max_w > 0 && w > max_w ? max_w / w : 1;
             double shown = w * sx;
             if (st.text_align == 1 || st.text_align == 3) x -= shown;
             else if (st.text_align == 4) x -= shown / 2;
             double top = y - ascent;
             if (st.text_baseline == 1) top = y;
             else if (st.text_baseline == 2) top = y - ascent * 0.2;
             else if (st.text_baseline == 3) top = y - (ascent + descent) / 2.0;
             else if (st.text_baseline == 4 || st.text_baseline == 5) top = y - ascent - descent;
             if (sx != 1) {
                 c->save();
                 c->transform(sx, 0, 0, 1, x * (1 - sx), 0);
             }
             c->draw_text_mask(glyphs, x, top, op == "strokeText");
             if (sx != 1) c->restore();
             SDL_FreeSurface(glyphs);
             return drew();
         }
         if (op == "drawImage") {
             Node* source = argc > 2 ? state_of(ctx)->unwrap(argv[2]) : nullptr;
             if (!source) return JS_UNDEFINED;
             std::vector<uint32_t> copy;
             const uint32_t* px = nullptr;
             int w = 0, h = 0;
             if (CanvasSurface* other = canvas::get(source, false)) {
                 copy = other->pixels();
                 px = copy.data();
                 w = other->width();
                 h = other->height();
             } else if (SDL_Surface* s = canvas::image_for(source)) {
                 w = s->w;
                 h = s->h;
                 copy.resize((size_t)w * h);
                 SDL_LockSurface(s);
                 for (int y = 0; y < h; y++) {
                     std::memcpy(&copy[(size_t)y * w], static_cast<uint8_t*>(s->pixels) + (size_t)y * s->pitch, (size_t)w * 4);
                 }
                 SDL_UnlockSurface(s);
                 px = copy.data();
             }
             if (!px) return JS_UNDEFINED;
             double sx = num(3, 0), sy = num(4, 0), sw = num(5, w), sh = num(6, h);
             double dx = num(7, 0), dy = num(8, 0), dw = num(9, sw), dh = num(10, sh);
             c->draw_image(px, w, h, sx, sy, sw, sh, dx, dy, dw, dh);
             return drew();
         }
         if (op == "getImageData") {
             int x = (int)std::floor(num(2)), y = (int)std::floor(num(3));
             int w = (int)num(4), h = (int)num(5);
             std::string bytes = c->get_image_data(x, y, w, h);
             return JS_NewArrayBufferCopy(ctx, reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
         }
         if (op == "putImageData") {
             size_t size = 0;
             uint8_t* data = argc > 2 ? JS_GetUint8Array(ctx, &size, argv[2]) : nullptr;
             if (!data) {
                 JS_FreeValue(ctx, JS_GetException(ctx));
                 data = argc > 2 ? JS_GetArrayBuffer(ctx, &size, argv[2]) : nullptr;
                 if (!data) {
                     JS_FreeValue(ctx, JS_GetException(ctx));
                     return JS_UNDEFINED;
                 }
             }
             int w = (int)num(3), h = (int)num(4);
             c->put_image_data(std::string(reinterpret_cast<const char*>(data), size), w, h, (int)num(5), (int)num(6),
                               (int)num(7, 0), (int)num(8, 0), (int)num(9, w), (int)num(10, h));
             return drew();
         }
         if (op == "toDataURL") {
             std::string png = canvas::encode_png(*c);
             static const char* abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
             std::string out = "data:image/png;base64,";
             for (size_t i = 0; i < png.size(); i += 3) {
                 uint32_t n = (uint32_t)(uint8_t)png[i] << 16;
                 if (i + 1 < png.size()) n |= (uint32_t)(uint8_t)png[i + 1] << 8;
                 if (i + 2 < png.size()) n |= (uint8_t)png[i + 2];
                 out += abc[(n >> 18) & 63];
                 out += abc[(n >> 12) & 63];
                 out += i + 1 < png.size() ? abc[(n >> 6) & 63] : '=';
                 out += i + 2 < png.size() ? abc[n & 63] : '=';
             }
             return str(ctx, out);
         }
         return JS_UNDEFINED;
     }},
    {"layout_gen", 0, API_FN {
         JsState* S = state_of(ctx);
         return JS_NewInt32(ctx, S->layout ? S->layout->layout_generation_id() : 0);
     }},
    {"viewport", 0, API_FN {
         JsState* S = state_of(ctx);
         JSValue size = JS_NewArray(ctx);
         JS_SetPropertyUint32(ctx, size, 0, JS_NewInt32(ctx, S->viewport_width));
         JS_SetPropertyUint32(ctx, size, 1, JS_NewInt32(ctx, S->viewport_height));
         return size;
     }},
    {"media", 1, API_FN {
         JsState* S = state_of(ctx);
         return JS_NewBool(ctx, media_matches(arg(ctx, argc, argv, 0), S->viewport_width, S->viewport_height));
     }},
    {"fragment", 1, API_FN {
         JsState* S = state_of(ctx);
         return S->wrap(S->adopt(parse_fragment(arg(ctx, argc, argv, 0))));
     }},
        {"ext_send", 4, API_FN {
         JsState* S = state_of(ctx);
         if (!S->extensions || S->world->extension.empty()) return JS_ThrowTypeError(ctx, "not an extension context");
         ExtMessage message;
         message.extension = S->world->extension;
         message.source = S->world->role;
         message.target = arg(ctx, argc, argv, 0);
         message.kind = arg(ctx, argc, argv, 1);
         int32_t id = 0;
         if (argc > 2) JS_ToInt32(ctx, &id, argv[2]);
         message.id = id;
         message.json = arg(ctx, argc, argv, 3);
         message.extra = S->url.to_string();
         S->extensions->post(std::move(message));
         return JS_UNDEFINED;
     }},
    {"ext_storage", 3, API_FN {
         JsState* S = state_of(ctx);
         if (!S->extensions || S->world->extension.empty()) return JS_ThrowTypeError(ctx, "not an extension context");
         std::string area = arg(ctx, argc, argv, 0);
         if (area != "local" && area != "sync" && area != "session" && area != "managed") {
             return JS_ThrowTypeError(ctx, "unknown storage area '%s'", area.c_str());
         }
         if (argc < 2 || JS_IsUndefined(argv[1])) return str(ctx, S->extensions->storage_get(S->world->extension, area));
         if (!S->extensions->storage_set(S->world->extension, area, arg(ctx, argc, argv, 1), arg(ctx, argc, argv, 2))) {
             return JS_ThrowRangeError(ctx, "storage quota exceeded");
         }
         return JS_UNDEFINED;
     }},
    {"ext_file", 1, API_FN {
         JsState* S = state_of(ctx);
         const Extension* ext = S->extensions && !S->world->extension.empty() ? S->extensions->find(S->world->extension) : nullptr;
         std::string data;
         if (!ext || !ext->read(arg(ctx, argc, argv, 0), data)) return JS_NULL;
         return str(ctx, data);
     }},
    {"ext_tab", 0, API_FN {
         JsState* S = state_of(ctx);
         return str(ctx, S->extensions ? S->extensions->tab_json() : std::string("{}"));
     }},
};

#undef API_FN

// QuickJS releases differ in whether the callback receives a runtime or a context.
template<class InterruptContext>
int interrupt_handler(InterruptContext*, void* opaque) {
    return std::chrono::steady_clock::now() > static_cast<JsState*>(opaque)->deadline ? 1 : 0;
}

}  // namespace

JsState::~JsState() {
    for (auto& job : http_jobs) job->progress.cancel = true;
    for (auto& w : workers) {
        w->stop = true;
        w->wake.notify_one();
    }
    workers.clear();
    http_jobs.clear();
    for (auto& w : worlds) {
        for (auto& kv : w->wrappers) JS_FreeValue(w->ctx, kv.second);
        w->wrappers.clear();
    }
    for (auto& w : worlds) JS_FreeContext(w->ctx);
    worlds.clear();
    if (rt) JS_FreeRuntime(rt);
}

void JsState::use(World* w) {
    world = w;
    ctx = w->ctx;
}

World* JsState::find_world(const std::string& extension, const std::string& role) {
    for (auto& w : worlds) {
        if (w->extension == extension && w->role == role) return w.get();
    }
    return nullptr;
}

// Module specifiers resolve against the importing module's URL. Classic scripts are named
// "<url> (inline script)", so that suffix is dropped before resolving.
static char* normalize_module(JSContext* ctx, const char* base_name, const char* name, void* opaque) {
    JsState* S = static_cast<JsState*>(opaque);
    std::string base = base_name ? base_name : "";
    size_t cut = base.find(" (");
    if (cut != std::string::npos) base.erase(cut);
    Url base_url;
    std::string err;
    if (base.empty() || !parse_url(base, base_url, err)) base_url = S->url;
    std::string resolved;
    if (!S->resolve_specifier(base_url, name, resolved)) {
        JS_ThrowTypeError(ctx, "Failed to resolve module specifier \"%s\"", name);
        return nullptr;
    }
    return js_strdup(ctx, resolved.c_str());
}

static JSModuleDef* load_module(JSContext* ctx, const char* name, void* opaque) {
    JsState* S = static_cast<JsState*>(opaque);
    Url target;
    std::string err;
    if (!parse_url(name, target, err)) {
        JS_ThrowReferenceError(ctx, "could not load module '%s': %s", name, err.c_str());
        return nullptr;
    }
    if (S->module_budget <= 0) {
        JS_ThrowReferenceError(ctx, "module limit reached, skipped '%s'", name);
        return nullptr;
    }
    S->module_budget--;
    HttpResponse response;
    Url final_url;
    if (!S->fetch(target, response, final_url, err) || response.status >= 400) {
        std::string reason = err.empty() ? "HTTP " + std::to_string(response.status) : err;
        JS_ThrowReferenceError(ctx, "could not load module '%s': %s", name, reason.c_str());
        return nullptr;
    }
    std::printf("js: module %s (%zu bytes)\n", name, response.body.size());
    JSValue func = S->compile_module(ctx, response.body, name, final_url.to_string());
    if (JS_IsException(func)) return nullptr;
    JSModuleDef* m = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(func));
    JS_FreeValue(ctx, func);
    return m;
}

bool JsState::init(Node* doc, const Url& page_url, int width, int height, const std::string& extension,
                   const std::string& role) {
    document = doc;
    url = page_url;
    viewport_width = width;
    viewport_height = height;

    rt = JS_NewRuntime();
    if (!rt) return false;
    JS_SetMemoryLimit(rt, kMemoryLimit);
    JS_SetMaxStackSize(rt, kStackLimit);
    JS_SetInterruptHandler(rt, interrupt_handler, this);
    JS_NewClassID(rt, &g_node_class);
    JSClassDef node_class{};
    node_class.class_name = "Node";
    if (JS_NewClass(rt, g_node_class, &node_class) < 0) return false;
    JS_SetModuleLoaderFunc(rt, normalize_module, load_module, this);
    return create_world(extension, role) != nullptr;
}

World* JsState::create_world(const std::string& extension, const std::string& role) {
    std::string info;
    if (!extension.empty()) {
        if (!extensions || !extensions->find(extension)) return nullptr;
        info = "{\"role\":" + json_quote(role) + ",\"info\":" + extensions->info_json(extension) + "}";
    }
    JSContext* context = JS_NewContext(rt);
    if (!context) return nullptr;
    auto owned = std::make_unique<World>();
    World* w = owned.get();
    w->state = this;
    w->ctx = context;
    w->extension = extension;
    w->role = role;
    worlds.push_back(std::move(owned));
    JS_SetContextOpaque(context, w);
    use(w);

    JSValue proto = JS_NewObject(ctx);
    for (int i = 0; i < (int)std::size(kMethods); i++) {
        const NodeMethod& m = kMethods[i];
        JS_SetPropertyStr(ctx, proto, m.name,
                          JS_NewCFunctionMagic(ctx, call_method, m.name, m.length, JS_CFUNC_generic_magic, i));
    }
    for (int i = 0; i < (int)std::size(kAccessors); i++) {
        const NodeAccessor& a = kAccessors[i];
        JSValue getter = JS_NewCFunctionMagic(ctx, call_getter, a.name, 0, JS_CFUNC_generic_magic, i);
        JSValue setter = a.set ? JS_NewCFunctionMagic(ctx, call_setter, a.name, 1, JS_CFUNC_generic_magic, i)
                               : JS_UNDEFINED;
        JSAtom atom = JS_NewAtom(ctx, a.name);
        JS_DefinePropertyGetSet(ctx, proto, atom, getter, setter, JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
        JS_FreeAtom(ctx, atom);
    }

    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "__vasco_node_proto", JS_DupValue(ctx, proto));
    JS_SetClassProto(ctx, g_node_class, proto);

    JSValue api = JS_NewObject(ctx);
    for (const ApiFunction& f : kApi) JS_SetPropertyStr(ctx, api, f.name, JS_NewCFunction(ctx, f.fn, f.name, f.length));
    if (!extension.empty()) {
        JS_SetPropertyStr(ctx, global, "__vasco_ext", JS_DupValue(ctx, api));
        JS_SetPropertyStr(ctx, global, "__vasco_ext_info", str(ctx, info));
    }
    JS_SetPropertyStr(ctx, global, "__vasco", api);
    JS_SetPropertyStr(ctx, global, "__vasco_isolated", JS_NewBool(ctx, role == "content"));

    JSValue doc_object = wrap(document);
    JS_SetPropertyStr(ctx, doc_object, "currentScript", JS_NULL);
    JS_SetPropertyStr(ctx, global, "document", doc_object);
    JS_FreeValue(ctx, global);

    if (!evaluate(w, kWorkerCodec, "vasco-codec.js")) return nullptr;
    if (!evaluate(w, kVascoPrelude, "vasco-prelude.js")) return nullptr;
    if (!extension.empty() && !evaluate(w, kExtensionPrelude, "vasco-extension.js")) return nullptr;
    if (phase != "loading") {
        for (const char* state : {"interactive", "complete"}) {
            call_ready(w, state);
            finish_entry();
            if (phase == state) break;
        }
    }
    return w;
}

JSValue JsState::wrap(Node* node) {
    if (!node) return JS_NULL;
    auto& wrappers = world->wrappers;
    auto it = wrappers.find(node);
    if (it != wrappers.end()) return JS_DupValue(ctx, it->second);
    JSValue object = JS_NewObjectClass(ctx, g_node_class);
    if (JS_IsException(object)) return object;
    JS_SetOpaque(object, node);
    wrappers.emplace(node, JS_DupValue(ctx, object));
    return object;
}

JSValue JsState::wrap_list(const std::vector<const Node*>& nodes) {
    JSValue array = JS_NewArray(ctx);
    for (size_t i = 0; i < nodes.size(); i++) {
        JS_SetPropertyUint32(ctx, array, (uint32_t)i, wrap(const_cast<Node*>(nodes[i])));
    }
    return array;
}

Node* JsState::unwrap(JSValueConst value) const {
    return static_cast<Node*>(JS_GetOpaque(value, g_node_class));
}

bool JsState::connected(const Node* node) const {
    for (const Node* n = node; n; n = n->parent) {
        if (n == document) return true;
    }
    return false;
}

// Notes a change to a connected node. Its parent's subtree is what may style differently:
// that covers sibling selectors (+, ~, :nth-child) and the node's own descendants.
void JsState::touch(const Node* node, bool subtree, bool restyle) {
    if (!connected(node)) return;
    dirty = true;
    for (const Node* n = node; n; n = n->parent) {
        if (is_style_node(n)) {
            sheets_dirty = true;
            return;
        }
    }
    if (subtree && has_style_node(node)) sheets_dirty = true;
    if (!restyle || restyle_overflow) return;
    const Node* root = node->parent ? node->parent : node;
    if (std::find(restyle_roots.begin(), restyle_roots.end(), root) != restyle_roots.end()) return;
    restyle_roots.push_back(root);
    if (restyle_roots.size() > 64) {
        restyle_overflow = true;
        restyle_roots.clear();
    }
}

Node* JsState::adopt(std::unique_ptr<Node> node) {
    if (!node) return nullptr;
    Node* raw = node.get();
    raw->parent = nullptr;
    detached.push_back(std::move(node));
    return raw;
}

std::unique_ptr<Node> JsState::take(Node* node) {
    if (Node* parent = node->parent) {
        touch(node, true);
        auto& kids = parent->children;
        for (auto it = kids.begin(); it != kids.end(); ++it) {
            if (it->get() != node) continue;
            std::unique_ptr<Node> owned = std::move(*it);
            kids.erase(it);
            owned->parent = nullptr;
            return owned;
        }
        return nullptr;
    }
    for (auto it = detached.begin(); it != detached.end(); ++it) {
        if (it->get() != node) continue;
        std::unique_ptr<Node> owned = std::move(*it);
        detached.erase(it);
        return owned;
    }
    return nullptr;
}

void JsState::insert(Node* parent, std::unique_ptr<Node> child, Node* before) {
    if (is_fragment(child.get())) {
        std::vector<std::unique_ptr<Node>> kids = std::move(child->children);
        child->children.clear();
        adopt(std::move(child));
        for (auto& kid : kids) insert(parent, std::move(kid), before);
        return;
    }
    Node* raw = child.get();
    auto& kids = parent->children;
    auto pos = std::find_if(kids.begin(), kids.end(),
                            [&](const std::unique_ptr<Node>& k) { return before && k.get() == before; });
    child->parent = parent;
    kids.insert(pos, std::move(child));
    touch(raw, true);
    if (connected(raw)) queue_scripts(raw);
}

bool JsState::move_into(Node* parent, Node* child, Node* before) {
    if (parent->type == NodeType::Text || child->type == NodeType::Document) {
        JS_ThrowTypeError(ctx, "HierarchyRequestError: this node cannot be inserted here");
        return false;
    }
    for (const Node* p = parent; p; p = p->parent) {
        if (p == child) {
            JS_ThrowTypeError(ctx, "HierarchyRequestError: a node cannot be inserted into itself");
            return false;
        }
    }
    if (before && before->parent != parent) {
        JS_ThrowTypeError(ctx, "NotFoundError: the reference node is not a child of this node");
        return false;
    }
    if (before == child) return true;
    std::unique_ptr<Node> owned = take(child);
    if (!owned) {
        JS_ThrowTypeError(ctx, "this node cannot be moved");
        return false;
    }
    insert(parent, std::move(owned), before);
    return true;
}

void JsState::clear_children(Node* node) {
    if (node->children.empty()) return;
    touch(node, true);
    for (auto& child : node->children) {
        child->parent = nullptr;
        detached.push_back(std::move(child));
    }
    node->children.clear();
}

void JsState::queue_scripts(Node* node) {
    if (node->type == NodeType::Element) {
        if (node->tag == "template" || node->tag == "noscript") return;
        if (node->tag == "script") {
            if (started_scripts.insert(node).second) pending_scripts.push_back(node);
            return;
        }
    }
    for (const auto& child : node->children) queue_scripts(child.get());
}

void JsState::run_pending_scripts() {
    if (running_scripts) return;
    running_scripts = true;
    while (!pending_scripts.empty()) {
        Node* script = pending_scripts.front();
        pending_scripts.pop_front();
        run_script(script);
    }
    running_scripts = false;
}

void JsState::run_script(Node* script) {
    if (!connected(script)) return;
    std::string type = lower(trim(script->attr("type")));
    if (type == "importmap") {
        std::string text;
        collect_text(script, text);
        read_import_map(text);
        return;
    }
    if (type == "module") {
        // Modules behave like deferred scripts: they wait until the classic scripts have run,
        // unless they are async or the page has finished parsing.
        if (phase == "loading" && !modules_started && !script->attrs.count("async")) {
            deferred_modules.push_back(script);
            return;
        }
        run_module(script);
        return;
    }
    static const char* const kClassicTypes[] = {"", "text/javascript", "application/javascript",
                                                "application/ecmascript", "text/ecmascript",
                                                "application/x-javascript", "text/jscript"};
    if (std::find(std::begin(kClassicTypes), std::end(kClassicTypes), type) == std::end(kClassicTypes)) return;
    if (script->attrs.count("nomodule")) return;

    std::string src = trim(script->attr("src"));
    std::string code;
    std::string name;
    if (!src.empty()) {
        Url target;
        std::string err;
        if (!resolve_url(url, src, target, err)) {
            std::printf("js: bad script url %s: %s\n", src.c_str(), err.c_str());
            return;
        }
        if (script_budget <= 0) {
            std::printf("js: script limit reached, skipped %s\n", target.to_string().c_str());
            return;
        }
        script_budget--;
        HttpResponse response;
        Url final_url;
        if (!fetch(target, response, final_url, err) || response.status >= 400) {
            std::string reason = err.empty() ? "HTTP " + std::to_string(response.status) : err;
            std::printf("js: %s failed: %s\n", target.to_string().c_str(), reason.c_str());
            fire(script, "error", false, false);
            return;
        }
        code = std::move(response.body);
        name = final_url.to_string();
        std::printf("js: %s (%zu bytes)\n", name.c_str(), code.size());
    } else {
        collect_text(script, code);
        name = url.to_string() + " (inline script)";
    }

    set_current_script(script);
    evaluate(worlds.front().get(), code, name);
    set_current_script(nullptr);
    if (!src.empty()) fire(script, "load", false, false);
}

void JsState::run_module(Node* script) {
    if (!connected(script)) return;
    std::string src = trim(script->attr("src"));
    std::string code;
    std::string name = url.to_string() + "#module-" + std::to_string(++inline_modules);
    if (!src.empty()) {
        // An external module is entered through a one-line stub so that it goes through the
        // loader and shares one instance with every other import of the same URL.
        Url target;
        std::string err;
        if (!resolve_url(url, src, target, err)) {
            std::printf("js: bad module url %s: %s\n", src.c_str(), err.c_str());
            fire(script, "error", false, false);
            return;
        }
        code = "import " + json_quote(target.to_string()) + ";";
    } else {
        collect_text(script, code);
    }

    World* w = worlds.front().get();
    set_current_script(nullptr);
    use(w);
    arm_deadline();
    bool ok = false;
    JSValue func = compile_module(ctx, code, name, url.to_string());
    if (JS_IsException(func)) {
        report_exception();
    } else {
        JSValue result = JS_EvalFunction(ctx, func);
        use(w);
        if (JS_IsException(result)) {
            report_exception();
        } else {
            finish_entry();
            use(w);
            if (JS_PromiseState(ctx, result) == JS_PROMISE_REJECTED) {
                JS_Throw(ctx, JS_PromiseResult(ctx, result));
                report_exception();
            } else {
                ok = true;
            }
        }
        JS_FreeValue(ctx, result);
    }
    finish_entry();
    if (!src.empty()) fire(script, ok ? "load" : "error", false, false);
}

void JsState::run_deferred_modules() {
    modules_started = true;
    while (!deferred_modules.empty()) {
        Node* script = deferred_modules.front();
        deferred_modules.pop_front();
        run_module(script);
    }
}

JSValue JsState::compile_module(JSContext* context, const std::string& code, const std::string& name,
                                const std::string& meta_url) {
    JSValue func = JS_Eval(context, code.c_str(), code.size(), name.c_str(),
                           JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(func)) return func;
    JSModuleDef* m = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(func));
    JSValue meta = JS_GetImportMeta(context, m);
    if (JS_IsException(meta)) {
        JS_FreeValue(context, JS_GetException(context));
    } else {
        JS_DefinePropertyValueStr(context, meta, "url", str(context, meta_url), JS_PROP_C_W_E);
        JS_FreeValue(context, meta);
    }
    return func;
}

static bool url_like(const std::string& spec) {
    return spec.rfind("/", 0) == 0 || spec.rfind("./", 0) == 0 || spec.rfind("../", 0) == 0;
}

void JsState::read_import_map(const std::string& text) {
    Json root;
    std::string err;
    if (!parse_json(text, root, err) || !root.is_object()) {
        std::printf("js: ignored an import map that is not valid JSON: %s\n", err.c_str());
        return;
    }
    const Json* imports = root.get("imports");
    if (!imports || !imports->is_object()) return;
    for (size_t i = 0; i < imports->keys.size() && i < imports->items.size(); i++) {
        const Json& value = imports->items[i];
        std::string key = imports->keys[i];
        if (key.empty() || !value.is_string()) continue;
        Url target;
        if (!resolve_url(url, value.text, target, err)) continue;
        std::string mapped = target.to_string();
        if (key.back() == '/' && mapped.back() != '/') continue;
        Url parsed;
        if (url_like(key) && resolve_url(url, key, parsed, err)) key = parsed.to_string();
        import_map.emplace_back(key, mapped);
    }
}

bool JsState::resolve_specifier(const Url& base, const std::string& spec, std::string& out) {
    std::string err;
    std::string key = spec;
    bool is_url = false;
    Url parsed;
    if (url_like(spec)) {
        if (!resolve_url(base, spec, parsed, err)) return false;
        key = parsed.to_string();
        is_url = true;
    } else if (spec.find("://") != std::string::npos && parse_url(spec, parsed, err)) {
        key = parsed.to_string();
        is_url = true;
    }
    const std::pair<std::string, std::string>* best = nullptr;
    for (const auto& entry : import_map) {
        const std::string& k = entry.first;
        if (k == key) {
            best = &entry;
            break;
        }
        if (k.back() == '/' && key.compare(0, k.size(), k) == 0 && (!best || k.size() > best->first.size())) {
            best = &entry;
        }
    }
    if (best) {
        out = best->second + key.substr(best->first.size());
        return true;
    }
    if (!is_url) return false;
    out = key;
    return true;
}

void JsState::set_current_script(Node* script) {
    use(worlds.front().get());
    JSValue doc_object = wrap(document);
    JS_SetPropertyStr(ctx, doc_object, "currentScript", wrap(script));
    JS_FreeValue(ctx, doc_object);
}

bool JsState::fetch(const Url& target, HttpResponse& response, Url& final_url, std::string& err) {
    bool ok = extensions ? extensions->fetch(target, response, final_url, err) : http_get(target, response, final_url, err);
    arm_deadline();
    return ok;
}

void JsState::inject(const std::vector<InjectedScript>& scripts, RunAt when) {
    for (const InjectedScript& script : scripts) {
        if (script.run_at != when) continue;
        World* w = script.main_world ? worlds.front().get() : find_world(script.extension, "content");
        if (!w) w = create_world(script.extension, "content");
        if (w) evaluate(w, script.code, script.name);
    }
}

void JsState::call_ready(World* w, const char* state) {
    JSValue value = JS_NewString(w->ctx, state);
    JSValue result = call_global(w, "__vasco_ready", 1, &value);
    JS_FreeValue(w->ctx, result);
    JS_FreeValue(w->ctx, value);
}

void JsState::ready(const char* state) {
    phase = state;
    for (size_t i = 0; i < worlds.size(); i++) {
        call_ready(worlds[i].get(), state);
        finish_entry();
    }
}

void JsState::arm_deadline() { deadline = std::chrono::steady_clock::now() + kTimeLimit; }


void JsState::pump_http() {
    int active = 0;
    for (auto& job : http_jobs) {
        std::lock_guard<std::mutex> lock(job->m);
        if (job->started && !job->done) active++;
    }
    for (auto& job : http_jobs) {
        if (active >= 6) break;
        {
            std::lock_guard<std::mutex> lock(job->m);
            if (job->started) continue;
            job->started = true;
        }
        active++;
        std::weak_ptr<AsyncHttp> weak = job;
        io_loop.watch([weak] {
            auto current = weak.lock();
            if (!current || current->progress.cancel) return PollLoop::State::Cancelled;
            std::lock_guard<std::mutex> lock(current->m);
            return current->done ? PollLoop::State::Ready : PollLoop::State::Pending;
        }, [weak] {
            if (auto current = weak.lock()) current->ready = true;
        });
        std::thread([job] {
            http_set_thread_progress(&job->progress);
            HttpResponse response;
            Url final_url;
            std::string err;
            bool ok = http_fetch(job->method, job->url, job->body, job->headers, &job->referer, response, final_url, err);
            http_set_thread_progress(nullptr);
            std::lock_guard<std::mutex> lock(job->m);
            job->done = true;
            job->ok = ok;
            job->response = std::move(response);
            job->final_url = final_url;
            job->err = err;
        }).detach();
    }
}

bool JsState::evaluate(World* w, const std::string& code, const std::string& name) {
    use(w);
    arm_deadline();
    JSValue result = JS_Eval(ctx, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL);
    use(w);
    bool ok = !JS_IsException(result);
    if (!ok) report_exception();
    JS_FreeValue(ctx, result);
    finish_entry();
    return ok;
}

JSValue JsState::call_global(World* w, const char* name, int argc, JSValue* argv) {
    use(w);
    arm_deadline();
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue fn = JS_GetPropertyStr(ctx, global, name);
    JSValue result = JS_UNDEFINED;
    if (JS_IsFunction(ctx, fn)) {
        result = JS_Call(ctx, fn, global, argc, argv);
        use(w);
        if (JS_IsException(result)) {
            report_exception();
            result = JS_UNDEFINED;
        }
    }
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, global);
    return result;
}

// Every world has its own listeners on the shared DOM, so an event is dispatched in each of them.
bool JsState::fire(Node* target, const std::string& type, bool bubbles, bool cancelable) {
    bool prevented = false;
    for (size_t i = 0; i < worlds.size(); i++) {
        World* w = worlds[i].get();
        use(w);
        JSValue args[4] = {wrap(target), str(ctx, type), JS_NewBool(ctx, bubbles), JS_NewBool(ctx, cancelable)};
        JSValue result = call_global(w, "__vasco_fire", 4, args);
        if (JS_ToBool(w->ctx, result) > 0) prevented = true;
        JS_FreeValue(w->ctx, result);
        for (JSValue& value : args) JS_FreeValue(w->ctx, value);
    }
    finish_entry();
    return prevented;
}

void JsState::finish_entry() {
    arm_deadline();
    for (int i = 0; i < kMaxJobs; i++) {
        JSContext* job_ctx = nullptr;
        int status = JS_ExecutePendingJob(rt, &job_ctx);
        if (status == 0) break;
        if (status < 0) {
            if (job_ctx) use(static_cast<World*>(JS_GetContextOpaque(job_ctx)));
            report_exception();
        }
    }
    run_pending_scripts();
}

void JsState::report_exception() {
    JSValue error = JS_GetException(ctx);
    std::string message = to_std(ctx, error);
    if (JS_IsObject(error)) {
        JSValue stack = JS_GetPropertyStr(ctx, error, "stack");
        if (JS_IsException(stack)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
        } else if (JS_IsString(stack)) {
            message += "\n" + to_std(ctx, stack);
        }
        JS_FreeValue(ctx, stack);
    }
    JS_FreeValue(ctx, error);
    std::string where;
    if (world && !world->extension.empty()) {
        const Extension* ext = extensions ? extensions->find(world->extension) : nullptr;
        where = " [" + (ext ? ext->name : world->extension) + ", " + world->role + "]";
    }
    std::printf("js error%s: %s\n", where.c_str(), message.c_str());
    if (console) console("error", "Uncaught " + message + where);
}

JsEngine::JsEngine() = default;

JsEngine::~JsEngine() = default;

void JsEngine::set_extensions(ExtensionManager* extensions) { extensions_ = extensions; }

void JsEngine::set_animator(Animator* animator) {
    animator_ = animator;
    if (state_) state_->animator = animator;
}

void JsEngine::set_media(MediaManager* media) {
    media_ = media;
    if (state_) state_->media = media;
}

void JsEngine::set_console(std::function<void(const std::string& level, const std::string& text)> sink) {
    console_ = std::move(sink);
    if (state_) state_->console = console_;
}

void JsEngine::set_layout(LayoutBridge* layout) {
    layout_ = layout;
    if (state_) state_->layout = layout;
}

void JsEngine::reset() { state_.reset(); }

void JsEngine::start(Node* document, const Url& url, int viewport_width, int viewport_height,
                     const std::string& extension, const std::string& role) {
    state_.reset();
    if (!document) return;
    std::string main_extension = extension;
    std::string main_role = role;
    if (main_extension.empty() && extensions_ && is_extension_url(url) && extensions_->find(url.host)) {
        main_extension = url.host;
        main_role = "page";
    }
    auto state = std::make_unique<JsState>();
    state->extensions = extensions_;
    state->animator = animator_;
    state->media = media_;
    state->layout = layout_;
    state->console = console_;
    if (!state->init(document, url, viewport_width, viewport_height, main_extension, main_role)) {
        std::printf("js: the JavaScript engine could not start\n");
        return;
    }
    state_ = std::move(state);
    JsState& S = *state_;
    std::vector<InjectedScript> injected;
    if (extensions_ && main_extension.empty()) injected = extensions_->scripts_for(url);
    S.inject(injected, RunAt::Start);
    S.queue_scripts(document);
    S.run_pending_scripts();
    S.run_deferred_modules();
    S.inject(injected, RunAt::End);
    S.ready("interactive");
    S.ready("complete");
    S.inject(injected, RunAt::Idle);
}

void JsEngine::set_viewport(int width, int height) {
    if (!state_) return;
    state_->viewport_width = width;
    state_->viewport_height = height;
}

bool JsEngine::fire(const Node* target, const std::string& type, bool bubbles, bool cancelable) {
    if (!state_ || !target) return false;
    return state_->fire(const_cast<Node*>(target), type, bubbles, cancelable);
}

void JsEngine::fire_motion(const Node* target, const std::string& type, const std::string& name, double elapsed_s) {
    if (!state_ || !target) return;
    JsState& S = *state_;
    if (!S.connected(target)) return;
    for (size_t i = 0; i < S.worlds.size(); i++) {
        World* w = S.worlds[i].get();
        S.use(w);
        JSValue args[4] = {S.wrap(const_cast<Node*>(target)), str(w->ctx, type), str(w->ctx, name),
                           JS_NewFloat64(w->ctx, elapsed_s)};
        JSValue result = S.call_global(w, "__vasco_fire_motion", 4, args);
        JS_FreeValue(w->ctx, result);
        for (JSValue& value : args) JS_FreeValue(w->ctx, value);
    }
    S.finish_entry();
}

void JsEngine::animation_event(int id, const std::string& type) {
    if (!state_) return;
    JsState& S = *state_;
    for (size_t i = 0; i < S.worlds.size(); i++) {
        World* w = S.worlds[i].get();
        S.use(w);
        JSValue args[2] = {JS_NewInt32(w->ctx, id), str(w->ctx, type)};
        JSValue result = S.call_global(w, "__vasco_animation_event", 2, args);
        JS_FreeValue(w->ctx, result);
        for (JSValue& value : args) JS_FreeValue(w->ctx, value);
    }
    S.finish_entry();
}

void JsEngine::run_code(const std::string& code, const std::string& name) {
    if (state_) state_->evaluate(state_->worlds.front().get(), code, name);
}

void JsEngine::run_timers() {
    if (!state_) return;
    JsState& S = *state_;
    for (size_t i = 0; i < S.worlds.size(); i++) {
        World* w = S.worlds[i].get();
        JSValue result = S.call_global(w, "__vasco_run_timers", 0, nullptr);
        JS_FreeValue(w->ctx, result);
        S.finish_entry();
    }
}

int JsEngine::next_timer_delay() {
    if (!state_) return -1;
    JsState& S = *state_;
    int best = -1;
    for (size_t i = 0; i < S.worlds.size(); i++) {
        World* w = S.worlds[i].get();
        JSValue result = S.call_global(w, "__vasco_next_timer", 0, nullptr);
        int32_t delay = -1;
        if (JS_IsNumber(result)) JS_ToInt32(w->ctx, &delay, result);
        JS_FreeValue(w->ctx, result);
        if (delay >= 0 && (best < 0 || delay < best)) best = delay;
    }
    return best;
}

bool JsEngine::deliver(const ExtMessage& message) {
    if (!state_) return false;
    JsState& S = *state_;
    World* w = S.find_world(message.extension, message.target);
    if (!w && message.target == "content" && message.kind == "exec") w = S.create_world(message.extension, "content");
    if (!w) return false;
    JSValue args[5] = {str(w->ctx, message.kind), JS_NewInt32(w->ctx, message.id), str(w->ctx, message.json),
                       str(w->ctx, message.source), str(w->ctx, message.extra)};
    JSValue result = S.call_global(w, "__vasco_ext_deliver", 5, args);
    JS_FreeValue(w->ctx, result);
    for (JSValue& value : args) JS_FreeValue(w->ctx, value);
    S.finish_entry();
    return true;
}

bool JsEngine::take_navigation(Url& target) {
    if (!state_ || !state_->has_navigation) return false;
    state_->has_navigation = false;
    target = state_->navigation;
    return true;
}

bool JsEngine::take_restyle_roots(std::vector<const Node*>& roots) {
    roots.clear();
    if (!state_) return false;
    bool partial = !state_->restyle_overflow;
    roots.swap(state_->restyle_roots);
    state_->restyle_overflow = false;
    return partial;
}

bool JsEngine::take_dirty(bool& stylesheets_changed) {
    stylesheets_changed = false;
    if (!state_ || !state_->dirty) return false;
    stylesheets_changed = state_->sheets_dirty;
    state_->dirty = false;
    state_->sheets_dirty = false;
    return true;
}
