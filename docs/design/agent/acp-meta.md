# ACP 的 `_meta`：语义开关加各家路径的映射表（AM1–AM8）

[设计总览](../README.md) · [会话的代为同意](auto-approve.md) · [pi 驱动](pi.md)

2026-12-11 定方向。**进度**：12-11 做了第 15 批第 3 步（AM1–AM4、AM7；实现说明在 `docs/agents.md` 的 `drv/acp.c` 一条）。和下面不同的地方：agy 的 `autoReview` 已实测（形状见 `docs/agents.md`），只见到 `default_fallback` 一种触发；AM_TIER 读得到但还没接到界面；表里多了 agy 顶层的 `name` 一行（不在 `_meta` 里，语义相同）；`fuzz_acpmeta` 是单独的 target。12-11 又做了第 4 步（AM5）：omp 的真实语义和 AM5 写的不同，见下面 AM5 的“实测”。依据：本机 `agy acp`（1.5.28）、`omp acp`（19.4.8）的 `initialize` + `session/new`（都没发提示）；agy 的 `changelog`；omp 的 ACP 源码（`@oh-my-pi/pi-coding-agent` 的 `src/modes/acp/`）；`tooldetail.c` 现在读的 `_meta.claudeCode`。

`_meta` 是 ACP 官方的扩展点，各家把标准里没有的东西放在里面。键由各家自己起名，语义不统一，所以**不能写成一个通用的解析器**。但可以让驱动只认语义（“能插话”“有升级原因”“能追加系统提示”），把“哪一家用哪条路径表达这个语义”收进一张表。新加一家 agent 只加表里的行，不在 `drv/acp.c` 里加 `if (agy)`。

## 现在看到的

| 来源 | 在哪条消息 | 路径 | 含义 |
|---|---|---|---|
| agy | `initialize` | `agentCapabilities._meta.antigravity.tier` | 套餐（`{name, id, upgradeUri}`；`session/new` 的 `_meta` 里也有一份） |
| agy | `initialize` | `agentCapabilities._meta.antigravity.systemPrompt.append` | 能追加系统提示 |
| agy | `initialize` | `agentCapabilities._meta.antigravity.autoReview` | 会在下面两处带升级原因 |
| agy | `tool_call`、`session/request_permission` | `_meta.antigravity.autoReview`（`auto` / `accept-edits` 模式下） | 这次为什么升级来问人、是不是自动放行的。**形状没核对** |
| agy | `session/fork` 的参数 | `_meta.jetbrains.air.fork.messageId` | 从某条消息所在的那一轮之后分叉（agy 借用了 JetBrains 的键名） |
| agy | `session/new` 的参数 | `_meta.antigravity.eagerMcpServers` 等 | 客户端给的 MCP 立即加载工具（默认按需） |
| omp | `initialize` 的根 | `_meta.steering.supported`（**没有厂商前缀**） | 一轮进行中再发 `session/prompt` 当插话处理。**从源码推断，没实测** |
| omp | `session/list` 的每项 | `_meta.messageCount`、`_meta.size` | 会话列表的附加信息 |
| claude-agent-acp | `tool_call` | `_meta.claudeCode.toolName` | 工具真名（`tooldetail.c` 已在读） |

## AM1 分两类

- **只读的提示**：工具真名、套餐名、升级原因、会话消息数。读不到就当没有，读错了也只是显示不对。做成纯表，**零风险**，先做。
- **改变行为的**：插话、追加系统提示、从某条消息分叉、MCP 立即加载。表只决定“开不开”和“往哪写”，行为代码各写一份、所有声明了的 agent 共用。逐项实测过才打开。

## AM2 表的形状

新文件 `third_party/yagent/src/tool/acp_meta.c`（纯函数，不碰 loop，`tests/unit` 能直接测），登进 `core_internal.h` 的文件表和 `YC_CORE` 列表。

```c
typedef enum {
    AM_TOOL_NAME,        /* tool_call: 工具真名 */
    AM_TIER,             /* initialize / session/new: 套餐名 */
    AM_REVIEW,           /* tool_call / request_permission: 升级原因 */
    AM_STEER,            /* initialize: 运行中的 session/prompt 是插话 */
    AM_SYS_APPEND,       /* initialize: 能追加系统提示；值是请求里要写的路径 */
    AM_FORK_AT,          /* session/fork: 从某条消息分叉；值是参数里要写的路径 */
    AM_MCP_EAGER,        /* session/new: MCP 立即加载 */
    AM_COUNT
} acp_meta_sem;

typedef struct { acp_meta_sem sem; const char *where; const char *path; } acp_meta_row;
/* where: "init" | "update" | "permission" | "new" | "fork"；path: 点分路径，从那条消息的 _meta 算起 */
```

- 读：`acp_meta_get(sem, where, msg)` 按表的顺序取**第一个有的**路径。同一个语义可以有多家的行。
- 写：`acp_meta_put(sem, doc, obj, value)` 按这个 agent 在 `initialize` 时命中的那一行的路径写（AM_SYS_APPEND、AM_FORK_AT 要知道往哪写，不只是能不能）。
- 会话上存结果：`acp_sess` 加 `uint32_t meta_caps`（位）和每个“写”的语义命中的行号，`initialize` 回来时算一次。
- 路径深度、长度有上限（深度 6，每段 64 字节），超出视为没有。

## AM3 标准优先，`_meta` 是别名

ACP 标准化了某一项之后（`session/fork`、`usage_update`、`session_info_update` 都是先有各家写法、后进标准的），驱动改读标准字段，表里那一行留作别名，再过一阵删。表的每一行旁边注明看到它的 CLI 版本和日期，方便判断能不能删。

## AM4 先做的：只读提示

- **AM_TOOL_NAME**：把 `tooldetail.c` 里写死的 `_meta.claudeCode.toolName` 改成查表，行为不变。
- **AM_REVIEW**：`on_permission` 把原因交给 `yc_ev_permission`（新参数，或放进条目的 `detail`）；卡片上显示。[代为同意](auto-approve.md) AA8 的“不可逆的操作仍然问我”靠它。
- **AM_TIER**：套餐名给用量页和状态栏的额度提示（现在 agy 的套餐只从 `agy usage` 取）。

## AM5 再做的：插话

- ACP 现在不能插话，消息一律排到这一轮之后（`docs/agents-session.md` 的“排队和插话”）。`meta_caps` 有 AM_STEER 时，`drv_steer` 在一轮进行中直接发 `session/prompt`，条目是 `IT_STEER`；这个请求的回复不结束这一轮（只有原来那条 `session/prompt` 的回复结束）。
- 打开前要用真实 omp 核对：运行中再发 `session/prompt` 是不是真的插进这一轮、回复什么时候来、停止时两个请求各回什么。核对的结果写进表的那一行。
- **实测**（omp 19.4.8，12-11）：不是“这个请求的回复不结束这一轮”，而是**原来那条请求立刻回 `cancelled`，新那条接手这一轮**，最后由新那条回 `end_turn`；正在跑的命令被中止后重跑；插话后停止，新那条也回 `cancelled`。驱动照这个做（`docs/agents.md` 的 `drv/acp.c` 一条）。

## AM6 之后的：系统提示、分叉、MCP

- **AM_SYS_APPEND**：角色的背景（J2）现在拼在第一条消息前面。agent 声明了能追加系统提示时改放进系统提示，不占对话。
- **AM_FORK_AT**：G8 的回退在 ACP 上可以用 `session/fork` 加这条路径，从某一轮之后分叉，不必重放。
- **AM_MCP_EAGER**：ycode 给 agent 的 MCP（`docs/agents-mcp.md`）工具少，立即加载更好；按需加载时 agent 要先 `call_mcp_tool` 查一次。

## AM7 健壮性

- `_meta` 是外部输入：`fuzz_driver`（字节 0 选 ACP 驱动）和 `fuzz_tooldetail` 加种子，覆盖超深、超长、类型不对（期望对象来了字符串）的 `_meta`；`acp_meta.c` 的纯函数另有一个小的 `fuzz_acpmeta`（任意 JSON 加任意路径）。
- 未知的键一律忽略，不报错、不记日志刷屏。

## AM8 测试

- `tests/unit/test_acp_meta`：每一行的读写；同一语义多家行的优先次序；深度、长度上限。
- mock-acp 加开关：`initialize` 声明 agy 风格或 omp 风格的 `_meta`，自测断言卡片上有升级原因（AM_REVIEW）、插话成了 `IT_STEER`（AM_STEER）。
