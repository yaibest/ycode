/* syntax/definition.c: Winc's own cases (https://github.com/DEEIX-AI/Winc,
 * crates/winc-editor/src/navigation/definition/tests.rs, Apache-2.0). */
#include "unit.h"
#include "syntax/definition.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the column of name's definition in line, -1 none */
static int finds(const char *name, const char *line) {
    yc_def_finder *f = yc_def_finder_new(name, false, false);
    yc_definition d;
    int col = f && yc_def_in_line(f, line, strlen(line), &d) ? d.col : -1;
    yc_def_finder_free(f);
    return col;
}

#define FINDS(name, line, col) do { int got = finds(name, line); CHECK(got == (col)); if (got != (col)) printf("    %s in \"%s\": got %d want %d\n", name, line, got, col); } while (0)

void test_definition(void) {
    static const struct { const char *line; int col; } run[] = {
        { "pub fn run(x: u8) {", 7 }, { "    let mut run = 1;", 12 }, { "struct run;", 7 }, { "def run(self):", 4 }, { "    async def run():", 14 },
        { "class run:", 6 }, { "run = 3", 0 }, { "run: int = 3", 0 }, { "func run() {}", 5 }, { "func (s *Server) run() {", 17 },
        { "function run(a) {", 9 }, { "export const run = () => 1;", 13 }, { "  run: function () {", 2 }, { "  async run(a, b) {", 8 },
        { "  public static int run(String a) {", 20 }, { "static int run(void)", 11 }, { "int *run(int a) {", 5 }, { "#define run 1", 8 },
        { "run() {", 0 }, { "int run(int running)", 4 }, { "  async run(a, run) {", 8 },
    };
    for (size_t i = 0; i < sizeof run / sizeof run[0]; i++) FINDS("run", run[i].line, run[i].col);
    static const char *const uses[] = { "run();", "    return run(x);", "x = run(y)", "if run == 3:", "running = 1", "    run(a) + 1",
                                        "int x = run(3);", "self.run()", "run()" };
    for (size_t i = 0; i < sizeof uses / sizeof uses[0]; i++) FINDS("run", uses[i], -1);

    /* the whole text, line by line; local: indented assignments too */
    const char *py = "x = run()\r\ndef run():\r\n    run = 2\r\nrun = 1\r\n";
    yc_def_finder *f = yc_def_finder_new("run", false, false), *l = yc_def_finder_new("run", true, false);
    yc_definition *d;
    int n = yc_def_in_text(f, py, strlen(py), yc_syn_detect("a.py"), &d);
    CHECK(n == 2 && d[0].line == 1 && d[0].col == 4 && d[1].line == 3 && d[1].col == 0);
    free(d);
    n = yc_def_in_text(l, py, strlen(py), yc_syn_detect("a.py"), &d);
    CHECK(n == 3 && d[1].line == 2 && d[1].col == 4);
    free(d);
    yc_definition one;
    CHECK(!yc_def_in_line(l, "    run == 2", 12, &one));
    yc_def_finder_free(f);
    yc_def_finder_free(l);
    CHECK(yc_def_finder_new("a b", false, false) == NULL && yc_def_finder_new("", false, false) == NULL);

    static const struct { const char *name, *line; int col; } more[] = {
        { "bar", "int Foo::bar(int x) {", 9 }, { "compute", "    int compute(int x) {", 8 },
        { "cache", "    private final Map<String, Integer> cache = new HashMap<>();", 39 }, { "Name", "    public string Name { get; set; }", 18 },
        { "build", "  void build(BuildContext c) {", 7 }, { "Update", "    void Update()", 9 }, { "count", "final count = 0;", 6 },
        { "size", "  readonly size?: number;", 11 }, { "helper", "function M.helper(a)", 11 }, { "count", "local count = 0", 6 },
        { "valid?", "  def valid?", 6 }, { "name", "  attr_reader :id, :name", 20 }, { "helper", "  defp helper(x) do", 7 },
        { "Repo", "defmodule MyApp.Repo do", 16 }, { "helper", "helper :: Int -> Int", 0 }, { "helper", "helper x y = x + y", 0 },
        { "helper", "let rec helper x =", 8 }, { "helper", "sub helper {", 4 }, { "x", "my $x = 1;", 4 }, { "add_tests", "FUNCTION(add_tests name)", 9 },
        { "build", "build: deps", 0 }, { "users", "create table if not exists app.users (", 31 }, { "helper", "(defn helper [x]", 6 },
        { "$total", "$total = 0;", 0 },
    };
    for (size_t i = 0; i < sizeof more / sizeof more[0]; i++) FINDS(more[i].name, more[i].line, more[i].col);
    static const struct { const char *name, *line; } not_defs[] = {
        { "save", "    return save(x) {" }, { "Foo", "    new Foo(a) {" }, { "total", "$total = 0;" }, { "valid", "  def valid?" },
        { "helper", "await helper()" }, { "helper", "export default helper(config)" },
    };
    for (size_t i = 0; i < sizeof not_defs / sizeof not_defs[0]; i++) FINDS(not_defs[i].name, not_defs[i].line, -1);
}
