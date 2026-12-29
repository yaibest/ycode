/* What ycode's core gives YAgent's drivers (drv/driver.h ya_host): its threads' fields, its functions as they are
 * (its structs have YAgent's tags: yc_thread is struct ya_conv, yc_item struct ya_item, yc_agent struct ya_agent), the
 * loop. Installed once, before a driver starts (core.c). */
#include "core/core_internal.h"
#include "core/agent/errand.h"
#include "core/mcp/leadtool.h"
#include "core/mcp/tasktool.h"
#include "core/mcp/mcp.h"
#include "core/git/wttrees.h"
#include "core/lead/leads.h"

/* the values both sides use: YAgent's are ycode's */
typedef char yc_yahost_values_match[(YA_TS_PENDING == TS_PENDING && YA_TS_RUNNING == TS_RUNNING && YA_TS_DONE == TS_DONE && YA_TS_FAILED == TS_FAILED
    && YA_TS_SKIPPED == TS_SKIPPED && YA_TH_IDLE == TH_IDLE && YA_TH_STARTING == TH_STARTING && YA_TH_RUNNING == TH_RUNNING && YA_TH_ERROR == TH_ERROR
    && YA_IT_USER == IT_USER && YA_IT_TOOL == IT_TOOL && YA_IT_PERMISSION == IT_PERMISSION && YA_IT_INFO == IT_INFO && YA_IT_STEER == IT_STEER
    && YA_ROLLBACK_FAILED == YC_ROLLBACK_FAILED && YA_ROLLBACK_DONE == YC_ROLLBACK_DONE && YA_ROLLBACK_ASKED == YC_ROLLBACK_ASKED
    && YA_BG_END_LEFT == YC_BG_END_LEFT && YA_BG_END_GONE == YC_BG_END_GONE && YA_BG_TASKS == YC_BG_TASKS && YA_BG_WHAT == YC_BG_WHAT
    && YA_BG_CMD_MAX == YC_BG_CMD_MAX && YA_CMDS == YC_CMDS && YA_CMD_DESC == YC_CMD_DESC) ? 1 : -1];

static bool quitting(void) { return CORE.quitting; }
static const char *answer_reason(void) { return yc_answer_reason; }
static bool own_tools(void) { return yc_setting_bool("agents.ycodeTools", true); }   /* (PREF_AGENT_TOOLS) */
/* not asked about by the agent: the core asks the person itself (plan 22, ssh/srvperm.c), a background task: agent/tasks.c), or it is the main conversation's own list, or how far one that does an item is (plan 30) */
static bool own_tool(const ya_conv *t, const char *name) { return yc_srvtool_is(name) || yc_leadtool_unasked(t, name) || yc_tasktool_unasked(t, name); }

/* a thread's fields (the driver reads them as they are; writes only drv, session, resume_at) */
#define TH(t) ((yc_thread *)(t))
static char **agent_env(const yc_agent *a, const ya_conv *t, char **extra, char **err) {
    char **env = yc_agent_env(a, extra, err);
    if (t) TH(t)->no_push = yc_lead_no_push(t);   /* plan 30 */
    return env && t && TH(t)->no_push ? yc_lead_no_push_env(env) : env;
}
static void **c_drv(const ya_conv *t) { return &TH(t)->drv; }
static char **c_session(const ya_conv *t) { return &TH(t)->session; }
static char **c_resume_at(const ya_conv *t) { return &TH(t)->resume_at; }
static bool account_ok(const ya_conv *t) { return TH(t)->account_ok; }
static const int *c_status(const ya_conv *t) { return &TH(t)->status; }
static char *const *c_agent(const ya_conv *t) { return &TH(t)->agent; }
static char *const *c_title(const ya_conv *t) { return &TH(t)->title; }
static char *const *c_config_json(const ya_conv *t) { return &TH(t)->config_json; }
static char *const *c_bg(const ya_conv *t) { return &TH(t)->bg; }
static const int *c_turn(const ya_conv *t) { return &TH(t)->turn; }
static const int *c_handoff_turn(const ya_conv *t) { return &TH(t)->handoff_turn; }
static bool *c_rename_pending(const ya_conv *t) { return &TH(t)->rename_pending; }
static const int64_t *c_id(const ya_conv *t) { return &TH(t)->id; }
static const int64_t *c_parent(const ya_conv *t) { return &TH(t)->parent; }
static const double *c_cancel_at(const ya_conv *t) { return &TH(t)->cancel_at; }
static const ya_driver *const *c_driver(const ya_conv *t) { return &TH(t)->driver; }
static int c_nitems(const ya_conv *t) { return t->nitems; }
static ya_item *c_item(const ya_conv *t, int i) { return &TH(t)->items[i]; }
#define IT(it) ((yc_item *)(it))
static const int *i_kind(const ya_item *it) { return &it->kind; }
static const int *i_seq(const ya_item *it) { return &it->seq; }
static int *i_resolved(const ya_item *it) { return &IT(it)->resolved; }
static char **i_token(const ya_item *it) { return &IT(it)->token; }
static char *const *i_tool_id(const ya_item *it) { return &it->tool_id; }
static char *const *i_title(const ya_item *it) { return &it->title; }
static char *const *i_msg_id(const ya_item *it) { return &it->msg_id; }
static char **i_output(const ya_item *it) { return &IT(it)->output; }
static char *const *a_id(const ya_agent *a) { return &a->id; }
static char *const *a_url(const ya_agent *a) { return &a->url; }

void yc_yahost_install(void) {
    ya_host h = {
        .loop = &CORE.loop, .quitting = quitting, .answer_reason = answer_reason, .own_tools = own_tools, .own_tool = own_tool, .account_ok = account_ok, .limits = yc_errand_limits,
        .c_drv = c_drv, .c_session = c_session, .c_resume_at = c_resume_at, .c_status = c_status, .c_agent = c_agent, .c_title = c_title,
        .c_config_json = c_config_json, .c_bg = c_bg, .c_turn = c_turn, .c_handoff_turn = c_handoff_turn, .c_rename_pending = c_rename_pending,
        .c_id = c_id, .c_parent = c_parent, .c_cancel_at = c_cancel_at, .c_driver = c_driver, .c_nitems = c_nitems, .c_item = c_item,
        .i_kind = i_kind, .i_seq = i_seq, .i_resolved = i_resolved, .i_token = i_token, .i_tool_id = i_tool_id, .i_title = i_title,
        .i_msg_id = i_msg_id, .i_output = i_output, .a_id = a_id, .a_url = a_url,
        .add_note = yc_add_note,
        .agent_argv = yc_agent_argv,
        .agent_codex_args = yc_agent_codex_args,
        .agent_env = agent_env,
        .agent_full_arg = yc_agent_full_arg,
        .agent_find = yc_agent_find,
        .agent_gone = yc_agent_gone,
        .agent_start_model = yc_agent_start_model,
        .argv_free = yc_argv_free,
        .catalog_defaults = yc_catalog_defaults,
        .catalog_probe_done = yc_catalog_probe_done,
        .catalog_probe_started = yc_catalog_probe_started,
        .catalog_put = yc_catalog_put,
        .config_keep = yc_config_keep,
        .ev_account_stop = yc_ev_account_stop,
        .ev_background = yc_ev_background,
        .ev_bg_command = yc_ev_bg_command,
        .ev_bg_ended = yc_ev_bg_ended,
        .ev_commands = yc_ev_commands,
        .ev_compact = yc_ev_compact,
        .ev_config = yc_ev_config,
        .ev_folder = yc_wtfound_folder,
        .ev_limit_hit = yc_ev_limit_hit,
        .ev_limits = yc_ev_limits,
        .ev_mcp_status = yc_ev_mcp_status,
        .ev_model = yc_errand_model,
        .ev_permission = yc_ev_permission,
        .ev_plan = yc_ev_plan,
        .ev_question = yc_ev_question,
        .ev_ready = yc_ev_ready,
        .ev_resume_point = yc_ev_resume_point,
        .ev_session = yc_ev_session,
        .ev_spent = yc_ev_spent,
        .ev_steer_failed = yc_ev_steer_failed,
        .ev_text = yc_ev_text,
        .ev_title = yc_ev_title,
        .ev_tool = yc_ev_tool,
        .ev_tool_detail = yc_ev_tool_detail,
        .ev_tool_note = yc_ev_tool_note,
        .ev_tool_output = yc_ev_tool_output,
        .ev_tool_runs_on = yc_ev_tool_runs_on,
        .ev_tool_tokens = yc_ev_tool_tokens,
        .ev_turn_ended = yc_ev_turn_ended,
        .ev_turn_started = yc_ev_turn_started,
        .ev_turn_unasked = yc_ev_turn_unasked,
        .ev_usage = yc_ev_usage,
        .item_emit = yc_item_emit,
        .item_get = yc_item_get,
        .mcp_claude_config = yc_mcp_claude_config,
        .mcp_lib_acp = yc_mcp_lib_acp,
        .mcp_lib_claude_config = yc_mcp_lib_claude_config,
        .mcp_lib_codex = yc_mcp_lib_codex,
        .mcp_own_off = yc_mcp_own_off,
        .mcp_own_off_any = yc_mcp_own_off_any,
        .mcp_port = yc_mcp_port,
        .mcp_token = yc_mcp_token,
        .meta_window = yc_meta_window,
        .permission_settled = yc_permission_settled,
        .question_answers = yc_question_answers,
        .rename_flush = yc_rename_flush,
        .role_background_file = yc_role_background_file,
        .role_mcp_listed = yc_role_mcp_listed,
        .role_mcp_only = yc_role_mcp_only,
        .role_preamble = yc_role_preamble,
        .rollback_answered = yc_rollback_answered,
        .save_resume = yc_save_resume,
        .save_thread = yc_save_thread,
        .session_instructions = yc_session_instructions,
        .instructed = yc_knows_instructed,
        .session_lost = yc_session_lost,
        .setting_bool = yc_setting_bool,
        .skill_report_add = yc_skill_report_add,
        .skills_claude_plugin = yc_skills_claude_plugin,
        .skills_claude_settings = yc_skills_claude_settings,
        .skills_codex = yc_skills_codex,
        .skills_reported = yc_skills_reported,
        .sub_thread = yc_sub_thread,
        .sub_thread_end = yc_sub_thread_end,
        .sub_thread_of = yc_sub_thread_of,
        .thread_cwd = yc_thread_cwd,
        .thread_get = yc_thread_get,
        .toast = yc_toast,
        .turn_resume_point = yc_turn_resume_point,
        .want_get = yc_want_get,
        .want_put = yc_want_put,
    };
    ya_set_host(&h);
}
