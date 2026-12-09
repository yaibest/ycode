/* Each event kind's audience (route.h). */
#include "proto/route.h"

int yc_audience(int kind) {
    switch (kind) {
    case EV_PROJECT: case EV_PROJECT_GONE: case EV_THREAD: case EV_THREAD_GONE: case EV_STATUS: case EV_SUMMARY:
    case EV_CONFIG: case EV_USAGE: case EV_COMMANDS: case EV_CHECKPOINTS: case EV_SETTINGS: case EV_MARKS: case EV_QUEUE:
    case EV_WORKTREE: case EV_AGENT_NEXT: case EV_BOT: case EV_BOT_GONE: case EV_PROJECT_SUMMARY:
        return YC_AUD_ALL;
    case EV_TOAST: case EV_GIT_DONE: case EV_FILE_SAVED: case EV_FILE_OP: case EV_REPLACED: case EV_FORMATTED:
    case EV_RUN_CONFIGS: case EV_ATTACHED: case EV_PROVIDER_MODELS: case EV_SKILL_STAGED: case EV_QUOTA_TEST:
        return YC_AUD_REQUESTER;
    case EV_RES:
        return YC_AUD_SUBSCRIBERS;
    case EV_ITEM: case EV_APPEND: case EV_TRUNCATE:
        return YC_AUD_WATCHERS;
    case EV_TERM_DATA: case EV_TERM_EXIT:
        return YC_AUD_ATTACHED;
    case EV_AGENT_AUTH:
        return YC_AUD_ALL;
    case EV_BYE: case EV_CLIENTS:
        return YC_AUD_ALL;
    case EV_HELLO: case EV_UI_STATE: case EV_LINK: case EV_PONG: case EV_RAISE:
        return YC_AUD_ONE;
    default:
        return YC_AUD_NONE;
    }
}

bool yc_audience_tray(int kind) {
    switch (kind) {
    case EV_THREAD: case EV_THREAD_GONE: case EV_STATUS: case EV_SUMMARY: case EV_MARKS: case EV_BOT: case EV_BOT_GONE:
    case EV_SETTINGS: case EV_HELLO: case EV_BYE: case EV_CLIENTS:
        return true;
    default:
        return false;
    }
}
