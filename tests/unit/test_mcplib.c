/* ycode's MCP library and Claude's own servers (core/mcp/mcplib.c, batch 8 step 5). */
#include "unit.h"
#include "core/mcp/mcplib.h"
#include <stdlib.h>
#include <string.h>

void test_mcplib(void) {
    yc_mcp_lib *l = calloc(1, sizeof *l), *back = calloc(1, sizeof *back);
    char *problems = NULL;
    const char *json = "{\"servers\":[{\"name\":\"echo\",\"transport\":\"stdio\",\"command\":\"python3\",\"args\":[\"-m\",\"x\"],\"env\":{\"TOKEN\":\"${HOME}\"}},"
                       "{\"name\":\"web\",\"transport\":\"http\",\"url\":\"https://x/mcp\",\"headers\":{\"Authorization\":\"Bearer k\"},\"enabled\":false},"
                       "{\"name\":\"bad name\",\"command\":\"x\"},{\"name\":\"nourl\",\"transport\":\"http\"},{\"name\":\"echo\",\"command\":\"again\"}]}";
    CHECK(yc_mcp_lib_parse(json, strlen(json), l, &problems));
    CHECK(l->n == 2 && !strcmp(l->s[0].name, "echo") && l->s[0].transport == YC_MCP_STDIO && l->s[0].nargs == 2 && l->s[0].enabled);
    CHECK(l->s[0].nenv == 1 && !strcmp(l->s[0].env[0], "TOKEN=${HOME}"));
    CHECK(l->s[1].transport == YC_MCP_HTTP && !l->s[1].enabled && l->s[1].nheaders == 1 && !strcmp(l->s[1].headers[0], "Authorization: Bearer k"));
    CHECK(problems && strstr(problems, "core-mcp-bad-name") && strstr(problems, "core-mcp-no-url"));
    size_t n = 0;
    char *out = yc_mcp_lib_write(l, &n);
    CHECK(out && yc_mcp_lib_parse(out, n, back, NULL) && back->n == 2 && !strcmp(back->s[1].headers[0], "Authorization: Bearer k"));
    free(out);
    free(problems);
    const char *claude = "{\"mcpServers\":{\"fs\":{\"type\":\"stdio\",\"command\":\"npx\",\"args\":[\"-y\",\"fs\"]}},"
                         "\"projects\":{\"/p\":{\"mcpServers\":{\"gh\":{\"type\":\"http\",\"url\":\"https://api/mcp\"}}},\"/q\":{\"mcpServers\":{\"no\":{\"command\":\"z\"}}}}}";
    yc_mcp_server got[8];
    int k = yc_mcp_import_claude(claude, strlen(claude), "/p", got, 8);
    CHECK(k == 2 && !strcmp(got[0].name, "fs") && !strcmp(got[1].name, "gh") && got[1].transport == YC_MCP_HTTP);
    for (int i = 0; i < k; i++) yc_mcp_server_free(&got[i]);
    CHECK(yc_mcp_import_claude("{nope", 5, NULL, got, 8) == 0);
    yc_mcp_lib_clear(l);
    yc_mcp_lib_clear(back);
    free(l);
    free(back);
}
