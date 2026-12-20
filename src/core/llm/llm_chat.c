/* OpenAI's Chat Completions (api-client.md AP5): the request's body, each streamed chunk ("data: {...}", "[DONE]")
 * and a whole answer read into llm.h's events. Fields not known are passed over. Pure. */
#include "core/llm/llm_codec.h"
#include <stdlib.h>
#include <string.h>

char *yc_llm_chat_body(const yc_llm_req *r, const yc_llm_quirks *q, size_t *n) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *msgs = yyjson_mut_arr(d);
    yyjson_mut_obj_add_str(d, o, "model", r->model ? r->model : "");
    if (r->system && *r->system) {
        yyjson_mut_val *m = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, m, "role", "system");
        yyjson_mut_obj_add_str(d, m, "content", r->system);
        yyjson_mut_arr_append(msgs, m);
    }
    for (int i = 0; i < r->nmsgs; i++) {
        yyjson_mut_val *m = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, m, "role", r->msgs[i].role ? r->msgs[i].role : "user");
        yyjson_mut_obj_add_str(d, m, "content", r->msgs[i].content ? r->msgs[i].content : "");
        yyjson_mut_arr_append(msgs, m);
    }
    yyjson_mut_obj_add_val(d, o, "messages", msgs);
    yyjson_mut_obj_add_bool(d, o, "stream", true);
    if (!q->no_stream_options) {
        yyjson_mut_val *so = yyjson_mut_obj(d);
        yyjson_mut_obj_add_bool(d, so, "include_usage", true);
        yyjson_mut_obj_add_val(d, o, "stream_options", so);
    }
    if (r->max_tokens > 0) yyjson_mut_obj_add_int(d, o, q->max_completion_tokens ? "max_completion_tokens" : "max_tokens", r->max_tokens);
    if (r->temperature >= 0) yyjson_mut_obj_add_real(d, o, "temperature", r->temperature);
    if (r->think == YC_LLM_THINK_OFF) {
        if (q->think_off == 1 && q->effort[0]) yyjson_mut_obj_add_str(d, o, "reasoning_effort", q->effort);
        else if (q->think_off == 2) {
            yyjson_mut_val *t = yyjson_mut_obj(d);
            yyjson_mut_obj_add_str(d, t, "type", "disabled");
            yyjson_mut_obj_add_val(d, o, "thinking", t);
        } else if (q->think_off == 3) yyjson_mut_obj_add_bool(d, o, "enable_thinking", false);
    }
    yyjson_mut_doc_set_root(d, o);
    char *out = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    if (!out) abort();
    return out;
}

static int finish_of(const char *s, size_t n) {
    if (!s) return YC_LLM_OTHER;
    if (n == 4 && !memcmp(s, "stop", 4)) return YC_LLM_STOP;
    if (n == 6 && !memcmp(s, "length", 6)) return YC_LLM_LENGTH;
    if ((n == 10 && !memcmp(s, "tool_calls", 10)) || (n == 13 && !memcmp(s, "function_call", 13))) return YC_LLM_TOOL;
    if (n == 14 && !memcmp(s, "content_filter", 14)) return YC_LLM_FILTER;
    return YC_LLM_OTHER;
}

static void usage(yc_llm_dec *d, yyjson_val *us, yc_llm_fn fn, void *u) {
    if (!yyjson_is_obj(us)) return;
    yc_llm_event e = { 0 };
    e.kind = YC_LLM_USAGE;
    e.in = yc_llm_jint(us, "prompt_tokens");
    e.out = yc_llm_jint(us, "completion_tokens");
    e.cache_read = yc_llm_jint(yyjson_obj_get(us, "prompt_tokens_details"), "cached_tokens");
    if (!e.cache_read) e.cache_read = yc_llm_jint(us, "prompt_cache_hit_tokens");   /* (DeepSeek's) */
    e.reasoning = yc_llm_jint(yyjson_obj_get(us, "completion_tokens_details"), "reasoning_tokens");
    if (e.in || e.out) yc_llm_say(d, fn, u, &e);
}

/* a tool call's piece: a new one (an id, a name) or more of its arguments */
static bool tool_call(yc_llm_dec *d, yyjson_val *tc, int dflt, yc_llm_fn fn, void *u) {
    yyjson_val *f = yyjson_obj_get(tc, "function");
    int index = yc_llm_jindex(tc, "index", dflt);
    size_t nid = 0, nname = 0, nargs = 0;
    const char *id = yc_llm_jstr(tc, "id", &nid), *name = yc_llm_jstr(f, "name", &nname), *args = yc_llm_jstr(f, "arguments", &nargs);
    int slot = yc_llm_tool_slot(d, index, true);
    if (slot < 0) { yc_llm_fail(d, fn, u, YC_LLM_E_PROTOCOL, "too many tool calls"); return false; }
    if (!d->tools[slot].open && (id || name)) {
        d->tools[slot].open = true;
        yc_llm_event e = { 0 };
        e.kind = YC_LLM_TOOL_START;
        e.index = index;
        e.id = id;
        e.nid = nid;
        e.text = name;
        e.n = nname;
        yc_llm_say(d, fn, u, &e);
    }
    return !args || yc_llm_tool_args(d, fn, u, slot, args, nargs);
}

void yc_llm_chat_event(yc_llm_dec *d, yyjson_val *root, yc_llm_fn fn, void *u) {
    yyjson_val *err = yyjson_obj_get(root, "error");
    if (err) {   /* an error in the middle of the stream */
        size_t n = 0;
        const char *m = yyjson_is_obj(err) ? yc_llm_jstr(err, "message", &n) : yyjson_is_str(err) ? yyjson_get_str(err) : NULL;
        char *why = m ? yb_strndup(m, yb_utf8_cut(m, n ? n : strlen(m), 500)) : NULL;
        yc_llm_fail(d, fn, u, YC_LLM_E_SERVER, why ? why : "the server stopped with an error");
        free(why);
        return;
    }
    yyjson_val *ch = yyjson_arr_get_first(yyjson_obj_get(root, "choices"));
    if (yyjson_is_obj(ch)) {
        yyjson_val *delta = yyjson_obj_get(ch, "delta");
        size_t n;
        const char *s;
        if ((s = yc_llm_jstr(delta, "reasoning_content", &n)) || (s = yc_llm_jstr(delta, "reasoning", &n))) yc_llm_say_text(d, fn, u, YC_LLM_REASONING, s, n);
        if ((s = yc_llm_jstr(delta, "content", &n))) yc_llm_say_text(d, fn, u, YC_LLM_TEXT, s, n);
        size_t i, m;
        yyjson_val *tc;
        yyjson_arr_foreach(yyjson_obj_get(delta, "tool_calls"), i, m, tc)
            if (yyjson_is_obj(tc) && !tool_call(d, tc, (int)i, fn, u)) return;
        const char *fr = yc_llm_jstr(ch, "finish_reason", &n);
        if (fr) {
            d->finish = finish_of(fr, n);
            d->have_finish = true;
            yc_llm_tools_end(d, fn, u);
        }
    }
    usage(d, yyjson_obj_get(root, "usage"), fn, u);   /* (the last chunk, its choices empty) */
}

void yc_llm_chat_whole(yc_llm_dec *d, yyjson_val *root, yc_llm_fn fn, void *u) {
    if (yyjson_obj_get(root, "error")) { yc_llm_chat_event(d, root, fn, u); return; }
    yyjson_val *ch = yyjson_arr_get_first(yyjson_obj_get(root, "choices"));
    if (!yyjson_is_obj(ch)) { yc_llm_fail(d, fn, u, YC_LLM_E_PROTOCOL, "the answer has no choice"); return; }
    yyjson_val *msg = yyjson_obj_get(ch, "message");
    size_t n;
    const char *s;
    if ((s = yc_llm_jstr(msg, "reasoning_content", &n)) || (s = yc_llm_jstr(msg, "reasoning", &n))) yc_llm_say_text(d, fn, u, YC_LLM_REASONING, s, n);
    if ((s = yc_llm_jstr(msg, "content", &n))) yc_llm_say_text(d, fn, u, YC_LLM_TEXT, s, n);
    size_t i, m;
    yyjson_val *tc;
    yyjson_arr_foreach(yyjson_obj_get(msg, "tool_calls"), i, m, tc)
        if (yyjson_is_obj(tc) && !tool_call(d, tc, (int)i, fn, u)) return;
    const char *fr = yc_llm_jstr(ch, "finish_reason", &n);
    if (fr) { d->finish = finish_of(fr, n); d->have_finish = true; }
    usage(d, yyjson_obj_get(root, "usage"), fn, u);
}
