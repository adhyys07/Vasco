#include <zlib.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "css/cascade.h"
#include "css/css.h"
#include "dom/dom.h"
#include "dom/html.h"
#include "net/decode.h"
#include "net/passwords.h"
#include "net/url.h"

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failures++;                                                        \
            std::printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        g_checks++;                                                                                 \
        auto va = (a);                                                                              \
        auto vb = (b);                                                                              \
        if (!(va == vb)) {                                                                          \
            g_failures++;                                                                           \
            std::printf("  FAILED %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);                  \
        }                                                                                           \
    } while (0)

std::string url_of(const std::string& raw) {
    Url u;
    std::string err;
    return parse_url(raw, u, err) ? u.to_string() : "<error>";
}

std::string resolved(const std::string& base, const std::string& href) {
    Url b, out;
    std::string err;
    if (!parse_url(base, b, err) || !resolve_url(b, href, out, err)) return "<error>";
    return out.to_string();
}

void test_urls() {
    Url u;
    std::string err;
    CHECK(parse_url("https://example.com:8443/a/b?q=1#top", u, err));
    CHECK_EQ(u.scheme, std::string("https"));
    CHECK_EQ(u.host, std::string("example.com"));
    CHECK_EQ(u.port, 8443);
    CHECK(parse_url("http://example.com", u, err));
    CHECK_EQ(u.port, 80);
    CHECK_EQ(u.path, std::string("/"));
    CHECK(parse_url("https://example.com/", u, err));
    CHECK_EQ(u.port, 443);
    CHECK_EQ(url_of("https://example.com/x"), std::string("https://example.com/x"));

    CHECK_EQ(resolved("https://a.com/dir/page.html", "other.html"), std::string("https://a.com/dir/other.html"));
    CHECK_EQ(resolved("https://a.com/dir/page.html", "/root.css"), std::string("https://a.com/root.css"));
    CHECK_EQ(resolved("https://a.com/dir/page.html", "../up.js"), std::string("https://a.com/up.js"));
    CHECK_EQ(resolved("https://a.com/dir/page.html", "//cdn.b.com/lib.js"), std::string("https://cdn.b.com/lib.js"));
    CHECK_EQ(resolved("https://a.com/dir/page.html", "http://c.org/"), std::string("http://c.org/"));
    CHECK_EQ(resolved("https://a.com/dir/page.html", "?q=2"), std::string("https://a.com/dir/page.html?q=2"));
}

const Node* nth_element(const Node* parent, int n) {
    for (const auto& c : parent->children) {
        if (c->type == NodeType::Element && n-- == 0) return c.get();
    }
    return nullptr;
}

void test_html() {
    auto doc = parse_html("<!doctype html><html><head><title>T &amp; U</title></head>"
                          "<body><p class=\"x\" id=main>Hello <b>world</b><br>again</p>"
                          "<ul><li>one<li>two</ul><img src=a.png alt='pic'></body></html>");
    CHECK(doc != nullptr);
    const Node* title = find_first(doc.get(), "title");
    CHECK(title != nullptr);
    if (title) CHECK_EQ(text_content(title), std::string("T & U"));
    const Node* p = find_first(doc.get(), "p");
    CHECK(p != nullptr);
    if (p) {
        CHECK_EQ(p->attr("class"), std::string("x"));
        CHECK_EQ(p->attr("id"), std::string("main"));
        CHECK_EQ(text_content(p), std::string("Hello worldagain"));
    }
    const Node* ul = find_first(doc.get(), "ul");
    CHECK(ul != nullptr);
    if (ul) {
        int items = 0;
        for (const auto& c : ul->children) items += c->type == NodeType::Element && c->tag == "li";
        CHECK_EQ(items, 2);
    }
    const Node* img = find_first(doc.get(), "img");
    CHECK(img != nullptr);
    if (img) {
        CHECK(img->children.empty());
        CHECK_EQ(img->attr("alt"), std::string("pic"));
    }
    CHECK_EQ(decode_entities("&lt;a&gt; &quot;b&quot; &#65;&#x42; &copy;"), std::string("<a> \"b\" AB \xC2\xA9"));

    auto table = parse_html("<table><tr><td>1</td><td>2</td></tr></table>");
    const Node* td = find_first(table.get(), "td");
    CHECK(td != nullptr);
    if (td) CHECK_EQ(text_content(td), std::string("1"));

    auto script = parse_html("<script>if (a < b && c > d) x = '</p>';</script><p>after</p>");
    const Node* s = find_first(script.get(), "script");
    CHECK(s != nullptr);
    if (s) CHECK(text_content(s).find("a < b && c > d") != std::string::npos);
    CHECK(find_first(script.get(), "p") != nullptr);
}

void test_select_controls() {
    auto doc = parse_html("<select><option value=a>A</option><option selected>B</option></select>"
                          "<input value='typed'><textarea>notes</textarea>");
    const Node* select = find_first(doc.get(), "select");
    CHECK(select != nullptr);
    if (select) {
        CHECK_EQ(select_options(select).size(), (size_t)2);
        const Node* chosen = selected_option(select);
        CHECK(chosen != nullptr);
        if (chosen) CHECK_EQ(option_value(chosen), std::string("B"));
    }
    const Node* input = find_first(doc.get(), "input");
    if (input) CHECK_EQ(control_value(input), std::string("typed"));
    const Node* area = find_first(doc.get(), "textarea");
    if (area) CHECK_EQ(control_value(area), std::string("notes"));
}

void test_css() {
    Stylesheet sheet = parse_stylesheet(
        "/* comment */ body { margin: 0; color: #333 }\n"
        "#main > p.lead, a:hover { font-weight: bold !important }\n"
        "@media (max-width: 600px) { .nav { display: none } }\n"
        "@keyframes spin { from { opacity: 0 } to { opacity: 1 } }\n"
        "@font-face { font-family: 'Inter'; src: url(inter.woff2) }\n"
        "@import url('more.css') screen;\n");
    CHECK(sheet.rules.size() >= 3);
    if (sheet.rules.size() >= 3) {
        const StyleRule& body = sheet.rules[0];
        CHECK_EQ(body.selectors.size(), (size_t)1);
        CHECK_EQ(body.declarations.size(), (size_t)2);
        if (body.declarations.size() == 2) {
            CHECK_EQ(body.declarations[0].property, std::string("margin"));
            CHECK_EQ(body.declarations[1].value, std::string("#333"));
        }
        const StyleRule& lead = sheet.rules[1];
        CHECK_EQ(lead.selectors.size(), (size_t)2);
        CHECK(!lead.declarations.empty() && lead.declarations[0].important);
        if (lead.selectors.size() == 2) {
            CHECK(lead.selectors[0].specificity > lead.selectors[1].specificity);
            CHECK_EQ(lead.selectors[0].parts.size(), (size_t)2);
        }
        bool found_media = false;
        for (const StyleRule& r : sheet.rules) found_media |= !r.media.empty();
        CHECK(found_media);
    }
    CHECK_EQ(sheet.keyframes.size(), (size_t)1);
    if (!sheet.keyframes.empty()) CHECK_EQ(sheet.keyframes[0].name, std::string("spin"));
    CHECK_EQ(sheet.font_faces.size(), (size_t)1);
    if (!sheet.font_faces.empty()) CHECK(sheet.font_faces[0].family.find("Inter") != std::string::npos);
    CHECK_EQ(sheet.imports.size(), (size_t)1);

    std::vector<Declaration> decls = parse_declarations("color: red; background: url(a;b.png) no-repeat");
    CHECK_EQ(decls.size(), (size_t)2);
    if (decls.size() == 2) CHECK(decls[1].value.find("a;b.png") != std::string::npos);

    std::vector<Selector> selectors;
    CHECK(parse_selector_list("div.a#b[data-x=\"1\"]:not(.c) ~ span", selectors));
    CHECK_EQ(selectors.size(), (size_t)1);
    if (!selectors.empty()) {
        CHECK_EQ(selectors[0].parts.size(), (size_t)2);
        CHECK_EQ(selectors[0].combinators.size(), (size_t)1);
        if (!selectors[0].parts.empty()) {
            const CompoundSelector& c = selectors[0].parts[0];
            CHECK_EQ(c.tag, std::string("div"));
            CHECK_EQ(c.id, std::string("b"));
            CHECK_EQ(c.classes.size(), (size_t)1);
            CHECK_EQ(c.attributes.size(), (size_t)1);
        }
    }
}

const Node* by_id(const Node* n, const std::string& id) {
    if (n->type == NodeType::Element && n->attr("id") == id) return n;
    for (const auto& child : n->children) {
        if (const Node* found = by_id(child.get(), id)) return found;
    }
    return nullptr;
}

bool near(double a, double b) { return std::fabs(a - b) < 0.01; }

void test_transforms() {
    auto doc = parse_html(
        "<div id=a style='transform: rotate(90deg) translateX(100px)'></div>"
        "<div id=b style='transform: translate(-50%, -50%) rotate(360deg)'></div>"
        "<div id=c style='transform: scale(2) translateX(20px)'></div>"
        "<div id=d style='transform: scaleX(-1)'></div>");
    StyleMap styles = compute_styles(doc.get(), {}, 800, 600);
    const Node* a = by_id(doc.get(), "a");
    const Node* b = by_id(doc.get(), "b");
    const Node* c = by_id(doc.get(), "c");
    const Node* d = by_id(doc.get(), "d");
    CHECK(a && b && c && d && styles.count(a) && styles.count(b) && styles.count(c) && styles.count(d));
    if (!(a && b && c && d && styles.count(a) && styles.count(b) && styles.count(c) && styles.count(d))) return;
    const Transform& ta = styles[a].transform;
    CHECK(near(ta.rotate_deg, 90));
    CHECK(near(ta.translate_x.px, 0));
    CHECK(near(ta.translate_y.px, 100));
    const Transform& tb = styles[b].transform;
    CHECK(near(tb.rotate_deg, 360));
    CHECK(near(tb.translate_x.percent, -50));
    CHECK(near(tb.translate_y.percent, -50));
    const Transform& tc = styles[c].transform;
    CHECK(near(tc.scale_x, 2) && near(tc.scale_y, 2));
    CHECK(near(tc.translate_x.px, 40));
    const Transform& td = styles[d].transform;
    CHECK(near(td.scale_x, -1) && near(td.scale_y, 1) && near(td.rotate_deg, 0));
}

void test_decode() {
    std::string original;
    for (int i = 0; i < 200; i++) original += "Vasco test line " + std::to_string(i) + "\n";
    uLongf size = compressBound(original.size());
    std::string packed(size, '\0');
    CHECK(compress2(reinterpret_cast<Bytef*>(&packed[0]), &size, reinterpret_cast<const Bytef*>(original.data()),
                    original.size(), 9) == Z_OK);
    packed.resize(size);
    std::string body = packed, err;
    CHECK(decode_content("deflate", body, err));
    CHECK(body == original);

    body = original;
    CHECK(decode_content("identity", body, err));
    CHECK(body == original);
}

void test_passwords() {
    if (!PasswordStore::supported()) return;
    const char* dir = std::getenv("VASCO_TEST_DIR");
    std::string path = std::string(dir ? dir : ".") + "/test-passwords.dat";
    std::remove(path.c_str());
    {
        PasswordStore store;
        store.load(path);
        CHECK(store.all().empty());
        store.remember("https://example.com", "ada", "pa\tss%word\n");
        store.remember("https://example.com", "bob", "hunter2");
        store.remember("https://example.com", "ada", "changed");
        store.never("https://nope.test");
    }
    std::string raw;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) raw.append(buf, n);
        std::fclose(f);
    }
    CHECK(!raw.empty());
    CHECK(raw.find("hunter2") == std::string::npos);
    PasswordStore again;
    again.load(path);
    CHECK_EQ(again.all().size(), (size_t)3);
    CHECK(again.has("https://example.com", "ada", "changed"));
    CHECK(again.has("https://example.com", "bob", "hunter2"));
    CHECK(!again.has("https://example.com", "ada", "pa\tss%word\n"));
    CHECK(again.is_never("https://nope.test"));
    CHECK_EQ(again.for_origin("https://example.com").size(), (size_t)2);
    again.remove(0);
    CHECK_EQ(again.for_origin("https://example.com").size(), (size_t)1);
    std::remove(path.c_str());
}

}  // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"urls", test_urls},       {"html", test_html}, {"form controls", test_select_controls},
        {"css", test_css},         {"content decoding", test_decode}, {"passwords", test_passwords},
        {"transforms", test_transforms},
    };
    for (const auto& t : tests) {
        int before = g_failures;
        t.second();
        std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", t.first);
    }
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
