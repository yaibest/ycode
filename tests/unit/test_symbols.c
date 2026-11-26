/* syntax/symbols.c: Winc's own cases (https://github.com/DEEIX-AI/Winc,
 * crates/winc-editor/src/navigation/symbols/tests.rs, Apache-2.0), with the
 * kinds in English. Each outline is written name:Kind[@container] joined by ", ". */
#include "unit.h"
#include "syntax/symbols.h"
#include <stdio.h>
#include <string.h>

static char OUT[4096];

static const char *outline(const char *ext, const char *text, bool with_kind) {
    char file[32];
    snprintf(file, sizeof file, "x.%s", ext);
    yc_symbol *s;
    int n = yc_symbols(text, strlen(text), yc_syn_detect(file), &s);
    OUT[0] = 0;
    size_t used = 0;
    for (int i = 0; i < n; i++) {
        if (with_kind)
            used += (size_t)snprintf(OUT + used, sizeof OUT - used, "%s%s:%s%s%s", i ? ", " : "", s[i].name, yc_symbol_kind_name(s[i].kind),
                                     s[i].container ? "@" : "", s[i].container ? s[i].container : "");
        else used += (size_t)snprintf(OUT + used, sizeof OUT - used, "%s%s", i ? ", " : "", s[i].name);
    }
    yc_symbols_free(s, n);
    return OUT;
}

#define OUTLINE(ext, text, want) do { const char *got = outline(ext, text, true); CHECK(!strcmp(got, want)); if (strcmp(got, want)) printf("    got:  %s\n    want: %s\n", got, want); } while (0)
#define NAMES(ext, text, want) do { const char *got = outline(ext, text, false); CHECK(!strcmp(got, want)); if (strcmp(got, want)) printf("    got:  %s\n    want: %s\n", got, want); } while (0)

void test_symbols(void) {
    OUTLINE("rs",
            "//! fn not_this\nuse std::fmt;\n\npub const LIMIT: usize = 3;\n\npub(crate) struct Server {\n    port: u16,\n}\n\n"
            "impl fmt::Display for Server {\n    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {\n        let inner = 1;\n        Ok(())\n    }\n}\n\n"
            "/* fn hidden() {\n} */\npub async fn run() {}\nmacro_rules! log { () => {} }\n",
            "LIMIT:Variable, Server:Type, fmt::Display for Server:Module, fmt:Method@fmt::Display for Server, run:Function, log:Function");
    OUTLINE("py",
            "\"\"\"\ndef not_this():\n\"\"\"\nVERSION = \"1\"\n\nclass Shop:\n    tax = 0.1\n\n    def total(self):\n        count = 1\n"
            "        def inner():\n            pass\n\n# def commented():\nasync def main():\n    pass\n",
            "VERSION:Variable, Shop:Type, total:Method@Shop, inner:Function@total, main:Function");
    OUTLINE("js",
            "export default class Cart {\n  constructor(items) {\n    this.items = items;\n  }\n  async total(tax) {\n    if (tax) {\n      return 1;\n    }\n  }\n}\n"
            "export const sum = (a, b) => a + b;\nconst label = 'x';\nfunction render() {}\ndescribe('cart', () => {\n  it(\"adds\", function () {\n  });\n});\n",
            "Cart:Type, constructor:Method@Cart, total:Method@Cart, sum:Function, label:Variable, render:Function");
    OUTLINE("go", "type Server struct {}\n\nfunc (s *Server) Start() error {\n}\n\nfunc main() {\n}\n", "Server:Type, Start:Method@Server, main:Function");
    NAMES("c", "#define MAX 3\nstatic int count(const char *s)\n{\n    return strlen(s);\n}\nint x = foo(3);\n", "MAX, count, x");
    OUTLINE("java", "public class App {\n    public static void main(String[] args) {\n        while (true) {\n        }\n    }\n}\n", "App:Type, main:Method@App");
    OUTLINE("md", "# Title\n\n```sh\n# not a heading\n```\n## Install ##\n### Mac\n## Usage\n",
            "Title:Heading, Install:Heading@Title, Mac:Heading@Install, Usage:Heading@Title");
    NAMES("toml", "[package]\nname = \"x\"\n[[bin]]\n", "package, bin");
    NAMES("sh", "# deploy() {\ndeploy() {\n}\nfunction clean {\n}\n", "deploy, clean");
    NAMES("sql", "CREATE TABLE IF NOT EXISTS users (\n);\ncreate view v as select 1;\n", "users, v");
    NAMES("json", "{\"a\": 1}", "");
    OUTLINE("c",
            "typedef enum\n{\n    STATE_IDLE = 0,\n    STATE_RUN,\n} app_state_t;\n\ntypedef struct {\n    uint8_t  buf[64];\n    struct node *next;\n} uart_ctx_t;\n\n"
            "static struct {\n    int count;\n} s_stats;\n\nstruct node;\nstruct node {\n    struct node *next;\n};\ntypedef void (*uart_cb_t)(uint8_t);\n"
            "typedef unsigned char u8;\nuint32_t g_tick;\nextern volatile uint32_t g_ticks;\nuint8_t *p_buf;\nstatic const char *names[] = { \"a\" };\n"
            "__attribute__((weak)) void SysTick_Handler(void)\n{\n}\nstatic void\nuart_send(const uint8_t *data, uint16_t size)\n{\n    uart_ctx_t cfg = {0};\n    return;\n}\n"
            "void prototype(void);\n",
            "app_state_t:Type, uart_ctx_t:Type, s_stats:Variable, node:Type, uart_cb_t:Type, u8:Type, g_tick:Variable, g_ticks:Variable, "
            "p_buf:Variable, names:Variable, SysTick_Handler:Function, uart_send:Function");
    const char *cpp = "namespace example {\nclass Conversion {\npublic:\n    void set_destination(int id) { destination = id; }\n"
                      "    void add(const std::vector<Location>& rows,\n             const std::vector<unsigned>& limits) {\n        record(rows, limits);\n    }\n"
                      "    const std::pair<int, int>& destination_at(\n            unsigned row)\n            const {\n        return lookup(row);\n    }\n"
                      "    int count() const\n    {\n        return destination;\n    }\n    void declaration(const std::vector<Location>& rows,\n"
                      "                     unsigned limit);\n};\n}\n";
    OUTLINE("hpp", cpp, "example:Module, Conversion:Type, set_destination:Method@Conversion, add:Method@Conversion, destination_at:Method@Conversion, count:Method@Conversion");
    OUTLINE("h", cpp, "example:Module, Conversion:Type, set_destination:Method@Conversion, add:Method@Conversion, destination_at:Method@Conversion, count:Method@Conversion");
    yc_symbol *s;
    int n = yc_symbols(cpp, strlen(cpp), yc_syn_detect("x.h"), &s);
    CHECK(n > 3 && s[3].line == 4 && s[3].col == 9 && s[3].depth == 1);   /* add: its line, its column, inside Conversion */
    yc_symbols_free(s, n);
    NAMES("hpp",
          "class Store {\npublic:\n    explicit Store(int size,\n                   int limit) : size_(size), limit_{limit} {\n        Guard guard(size,\n                    limit);\n"
          "        if (size &&\n            limit) {\n        }\n    }\n    Store(const Store& other,\n          int limit) {\n        copy(other);\n    }\n"
          "    Store(Store&&) = delete;\n    Store(int size);\n    ~Store() { release(); }\n    void commented(int first,  // the first; isn't checked\n"
          "                   int second /* (unbalanced */) {\n    }\n    void defaulted(const std::string& name = \"x;{\",\n                   int limit = compute(1)) {\n    }\n"
          "    [[nodiscard]] int attributed(int first,\n                                 int second) const {\n    }\n    auto trailing(int first,\n"
          "                  int second) -> std::vector<int> {\n    }\n    void guarded(int first,\n                 int second) noexcept(true) override {\n    }\n"
          "    void optional(std::vector<int> values = {});\n    int field(1), other(2);\n};\nnamespace tools {\n    void indented(int first,\n"
          "                  int second) {\n    }\n    helper(int first,\n           int second) {\n    }\n}\n",
          "Store, Store, Store, ~Store, commented, defaulted, attributed, trailing, guarded, tools, indented");
    NAMES("lua",
          "--[[\nfor var=exp1,exp2,exp3 do\nend\nvar \xe4\xbb\x8e exp1 \xe5\x8f\x98\xe5\x8c\x96\xe5\x88\xb0 exp2\nlocal hidden = 1\n--]]\n"
          "function get5x(x)\n    return 5 * x\nend\nlocal text = [==[\nfunction inside()\n]] end\n]==]\nlocal a = [[same line]] local b = 2\n"
          "--[[ same line ]]\nfunction after()\nend\n",
          "get5x, after");
    NAMES("lua", "local s = find(\"[[\", '\\'[[')\nfunction quoted()\nend\n-- see [[ written\nfunction commented()\nend\n", "quoted, commented");
}
