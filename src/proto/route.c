/* Each event kind's audience (route.h). */
#include "proto/route.h"

int yc_audience(int kind) {
    switch (kind) {
    case EV_PROJECT: case EV_PROJECT_GONE: case EV_THREAD: case EV_THREAD_GONE: case EV_STATUS: case EV_SUMMARY:
    case EV_CONFIG: case EV_USAGE: case EV_COMMANDS: case EV_CHECKPOINTS: case EV_SETTINGS: case EV_MARKS: case EV_QUEUE:
    case EV_WORKTREE: case EV_AGENT_NEXT: case EV_BOT: case EV_BOT_GONE: case EV_PROJECT_SUMMARY: case EV_BOT_NOTE: case EV_SPACES: case EV_TREES: case EV_GROUP: case EV_LEAD:
        return YC_AUD_ALL;
    case EV_TOAST: case EV_GIT_DONE: case EV_FILE_SAVED: case EV_FILE_OP: case EV_REPLACED: case EV_FORMATTED:
    case EV_RUN_CONFIGS: case EV_ATTACHED: case EV_FETCHED: case EV_PROVIDER_MODELS: case EV_SKILL_STAGED: case EV_QUOTA_TEST: case EV_SPACE_DONE: case EV_GROUP_DONE: case EV_BOT_PACK: case EV_LEAD_DONE:
        return YC_AUD_REQUESTER;
    case EV_RES:
        return YC_AUD_SUBSCRIBERS;
    case EV_ITEM: case EV_APPEND: case EV_TRUNCATE:
        return YC_AUD_WATCHERS;
    case EV_TERM_DATA: case EV_TERM_EXIT:
        return YC_AUD_ATTACHED;
    case EV_AGENT_AUTH: case EV_ENVS:
        return YC_AUD_ALL;
    case EV_BYE: case EV_CLIENTS:
        return YC_AUD_ALL;
    case EV_HELLO: case EV_CAPS: case EV_UI_STATE: case EV_LINK: case EV_PONG: case EV_RAISE: case EV_NOTIFIER: case EV_ASKPASS: case EV_REMOTE_KEY: case EV_DIRECT_KEY: case EV_ENV_CACHE: case EV_ENV_BACKUP: case EV_HOSTBUILD: case EV_SRV_LINK: case EV_DESK: case EV_DESK_VIEWED: case EV_SRV_ASK: case EV_TOOLS:
        return YC_AUD_ONE;
    default:
        return YC_AUD_NONE;
    }
}

bool yc_audience_tray(int kind) {
    switch (kind) {
    case EV_THREAD: case EV_THREAD_GONE: case EV_STATUS: case EV_SUMMARY: case EV_MARKS: case EV_BOT: case EV_BOT_GONE:
    case EV_SETTINGS: case EV_HELLO: case EV_BYE: case EV_CLIENTS: case EV_DESK_VIEWED: case EV_LEAD: case EV_PROJECT_GONE:
        return true;
    default:
        return false;
    }
}

int yc_cmd_scope(int kind) {
    switch (kind) {
    /* reading, and what is the client's own: its subscriptions, its window's state, its pings, a terminal it watches */
    case CMD_HELLO: case CMD_SUB: case CMD_UNSUB: case CMD_PING: case CMD_BYE: case CMD_UI_STATE_SAVE:
    case CMD_TERM_ACK: case CMD_TERM_DETACH: case CMD_THREAD_SEEN: case CMD_USAGE: case CMD_QUOTA: case CMD_FETCH_FILE:
    case CMD_UPLOAD: case CMD_UPLOADED:   /* (only carriers: the command inside is weighed when it runs) */
    case CMD_DESK_OPEN:   /* (a VIEW grade's grant sees only: core/remote/desk.c caps it) */
        return YC_SCOPE_VIEW;
    /* the core's machine only: a complete quit ends every agent; the window raised, the update, the file manager are
     * that machine's (remote.md "衔接"); CMD_INTERRUPTED is the core's own; CMD_BRIDGE only the first frame */
    case CMD_QUIT: case CMD_RAISE: case CMD_UPDATE: case CMD_REVEAL: case CMD_THEMES_REVEAL: case CMD_INTERRUPTED: case CMD_BRIDGE:
        return YC_SCOPE_LOCAL;
    case CMD_ADD_PROJECT: case CMD_REMOVE_PROJECT: case CMD_NEW_THREAD: case CMD_DELETE_THREAD: case CMD_SET_AGENT: case CMD_PROMPT:
    case CMD_CANCEL: case CMD_PERMISSION: case CMD_SET_CONFIG: case CMD_RENAME_THREAD: case CMD_REVERT: case CMD_REFRESH_AGENTS:
    case CMD_GIT_COMMIT: case CMD_GIT_PUSH: case CMD_GIT_DISCARD: case CMD_GIT_SWITCH: case CMD_GIT_PULL: case CMD_GIT_FETCH:
    case CMD_GIT_MESSAGE: case CMD_GIT_PR: case CMD_GIT_STAGE: case CMD_TERM_OPEN: case CMD_RUN_CONFIGS: case CMD_TERM_INPUT:
    case CMD_TERM_RESIZE: case CMD_TERM_CLOSE: case CMD_SAVE_FILE: case CMD_FILE_OP: case CMD_SEARCH_REPLACE: case CMD_BACKUP_SAVE:
    case CMD_FORMAT: case CMD_SETTINGS_SET: case CMD_REVIEWED: case CMD_ATTACH_IMAGE: case CMD_QUEUE: case CMD_FORCE_STOP:
    case CMD_NO_AUTO_CONTINUE: case CMD_IMPORT_THREAD: case CMD_THREAD_MARK: case CMD_AGENT_ACCOUNT: case CMD_AGENT_AUTH:
    case CMD_PROVIDER_MODELS: case CMD_GIT_CANCEL: case CMD_WORKTREE: case CMD_BOT_CREATE: case CMD_BOT_DELETE: case CMD_BOT_PAUSE:
    case CMD_BOT_HOME_NEW: case CMD_BOT_MEMORY: case CMD_BOT_SKILL: case CMD_BOT_PACK: case CMD_BOT_LOOK: case CMD_AUTOMATION_SET: case CMD_AUTOMATION_DELETE: case CMD_AUTOMATION_RUN: case CMD_BOT_ANSWER:
    case CMD_CONFLICT_TAKE: case CMD_GIT_STASH: case CMD_EXPORT_THREAD: case CMD_THEME_NEW: case CMD_MCP: case CMD_SKILL:
    case CMD_DIRECT: case CMD_TAKEOVER: case CMD_ROLE: case CMD_STORAGE: case CMD_BG_STOP: case CMD_CONTINUE: case CMD_BOT_CHANNEL:
    case CMD_BOT_LIMITS: case CMD_HANDBACK: case CMD_BOT_PROJECTS: case CMD_SYNTAX: case CMD_QUOTA_TEST: case CMD_PROJECT_MOVE:
    case CMD_PROJECT_ICON: case CMD_SPACE: case CMD_PROJECT_SPACE: case CMD_PICTURE: case CMD_INTRO: case CMD_GROUP: case CMD_LEAD: case CMD_WORK: case CMD_TRANSLATE: case CMD_DIRECT_TEST: case CMD_TRANSLATE_TEXT:
    case CMD_TOOLS:   /* (this machine's files and ports: what a terminal here reaches) */
    case CMD_SRV: case CMD_SRV_ANSWER: case CMD_SRV_FILE:   /* (a server's commands run as this machine's user: servers.md SV14) */
        return YC_SCOPE_FULL;
    case CMD_ENV: case CMD_UI_STATE_GET: case CMD_REMOTE: case CMD_DEVICE: case CMD_DESK: case CMD_SRV_LINK:   /* this computer's environments: its own windows' (a remote one has no business there) */
        return YC_SCOPE_LOCAL;
    default:
        return YC_SCOPE_NONE;
    }
}
