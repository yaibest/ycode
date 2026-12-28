# 外挂：MCP、钩子命令、技能、供应商

[设计总览](../README.md) · 计划：[第 31 批](../../plans/31-yagent.md) 第 3、4 步 · 同组：[总览](library.md)（AL1–AL7）、[协议层](protocol.md)（MP1–MP14）、[循环](loop.md)（LP1–LP12） · 相关：[MCP 库](../roles/mcp.md)、[技能](../roles/skills.md)

**状态**：2026-12-28 写成设计，没有开工。钩子的格式照 Claude Code 和 Codex 的文档核对过，MCP 照 2026-07-28 的规范核对过，都没有写代码。

## EX1 四种外挂，都在进程外面

| 想做的事 | 用什么 |
|---|---|
| 加工具 | MCP 服务器（EX5） |
| 拦一个调用、改它的参数、改完自动格式化、收工前再查一遍 | 钩子命令（EX3） |
| 教模型一套做法 | `SKILL.md`（EX6） |
| 加供应商 | 配置：档案，加 MP6 的表。协议古怪的，在本机起个网关，转成三个协议之一 |
| 斜杠命令、弹对话框、要记着状态的 | 长驻插件，以后（EX8） |
| 自己画界面、换编辑器、塞进来一个供应商对象 | 不做：这两样非得待在进程里 |

为什么都在外面：坏了只坏它自己，能给它时限，能停掉；用什么语言写都行；现成的 MCP 服务器和钩子脚本直接能用。C 的库也没有别的好办法，动态库一崩就全崩。

## EX2 对库来说只有两张表

工具都是 `ya_tool`（LP10），要拦要看的都是 `ya_hook`。循环不知道也不关心后面是谁：钩子命令、以后的插件、程序自己的代码填的是同一张表。

```c
typedef struct {
    unsigned points;       /* 要哪几个点：开始、你的话、调用之前、调用之后、压缩之前、收工前、结束 */
    const char *tools;     /* 只管这几个工具；空：全部 */
    int order, seconds;
    int on_fail;           /* 没答清楚时：拒绝（默认），或放行 */
    void (*fire)(void *u, uint64_t id, const ya_hook_in *in);   /* 现在或以后用 ya_hook_answer 结束 */
    void (*cancel)(void *u, uint64_t id);
    void *u;
} ya_hook;
```

- 它只能**回答**“拒绝、问你、放行、不管”，和“想改什么”。循环去改，它碰不到正在用的数据。
- 每个都有时限。按停下能停掉它。在等你回答的时候，它的钟停着。
- 一个接一个，按配置的顺序。几个意见不一：拒绝大过问你，问你大过放行，放行大过不管。
- 有一个改了参数，排在它前面的要对着新参数再看一遍，免得放行的是一个样、跑的是另一个样。第二遍还想改，算它出错。
- 程序自己的钩子（不经过命令）还可以在压缩时直接给出摘要。

## EX3 钩子命令

格式沿用 Claude Code 和 Codex 现成的，给它们写的脚本大多不用改。

```json
{ "hooks": { "PreToolUse": [
    { "matcher": "Bash|Edit", "hooks": [
        { "type": "command", "command": "./tools/check.sh", "timeout": 30 } ] } ] } }
```

- 文件由程序给：YCode 用数据目录的 `hooks.json`（你自己的，直接用）和项目的 `.ycode/hooks.json`（要你点头，EX7）。`.claude/settings.json` 和 `.codex/hooks.json` 不会自己去读，那是给别的程序写的。
- `command` 交给 shell；写了 `args` 就直接起程序，不经过 shell。只认 `type: "command"`，别的种类跳过并告诉你。
- `matcher` 只有字母、数字、`_`、`-`、`|` 时是名字；有别的字符就当正则；空和 `*` 是全部。

| 事件 | 什么时候 | 它能做什么 |
|---|---|---|
| `SessionStart` | 会话开始、重新打开、压缩之后 | 给提示词加话 |
| `UserPromptSubmit` | 你的话写盘之前 | 加话；不让发 |
| `PreToolUse` | 参数查过以后，问你之前 | 拒绝、问你、放行；改参数；加话 |
| `PostToolUse` | 有了结果，写盘之前 | 加话；让模型知道哪里不对 |
| `PreCompact` | 压缩之前 | 不让压缩 |
| `Stop` | 没有事做了 | 说还差什么，让它接着干。最多连着 3 次 |
| `SessionEnd` | 关掉时 | 只是告诉它 |

**给它的**（标准输入，一个 JSON）：`session_id`、`transcript_path`（我们的格式，LP3）、`cwd`、`hook_event_name`、`permission_mode`、`model`；工具的还有 `tool_name`、`tool_input`、`tool_use_id`、`tool_response`；另外按事件有 `prompt`、`source`、`trigger`、`stop_hook_active`、`last_assistant_message`、`reason`。环境变量有 `CLAUDE_PROJECT_DIR`，没有任何 key。

- 四种模式写成 `plan`（只读）、`default`（先问）、`acceptEdits`（改动不问）、`bypassPermissions`（完全访问）。
- **工具的名字和参数换成那边的叫法**，回来的 `updatedInput` 再换回来。`matcher` 两种名字都认。

  | 我们的 | 它看到的 |
  |---|---|
  | `bash`：`command`、`timeout` 秒 | `Bash`：`command`、`timeout` 毫秒 |
  | `read` `write`：`path` | `Read` `Write`：`file_path`（绝对路径） |
  | `edit`：`path`、`edits` | `Edit`：`file_path`、`old_string`、`new_string`；不止一处时另有 `edits` |
  | `grep`、`find` | `Grep`、`Glob` |
  | MCP 工具 | `mcp__服务器__工具` |

**它怎么答**：

- 退出码 0，不打印：不管。
- 退出码 0，打印 JSON：`hookSpecificOutput` 里的 `permissionDecision`（`allow`、`deny`、`ask`）、`permissionDecisionReason`、`updatedInput`、`additionalContext`；或者顶层的 `decision: "block"` 加 `reason`；`continue: false` 加 `stopReason` 停下整轮；`systemMessage` 给你看。
- 退出码 0，打印的不是 JSON：`SessionStart` 和 `UserPromptSubmit` 当作加的话，别的忽略。
- 退出码 2：拒绝，标准错误里是原因。
- 别的都算没答清楚（EX4）。

加给模型的话最多 1 万字，打印的最多读 1 MB。默认的时限：600 秒，`UserPromptSubmit` 30 秒，`SessionEnd` 一共 1.5 秒；`timeout` 可以改。

“放行”只是不再问你，放不开“只读”（LP5）。

## EX4 没答清楚就是拒绝（2026-12-28 定）

起不来、退出码不是 0 也不是 2（哪怕它打印了“放行”）、超时、打印的像 JSON 却读不通、`permissionDecision` 是不认识的词：都一样，**当作拒绝，写明是哪个钩子、为什么**。不问你，也不放行。

| 事件 | 怎么个拒绝法 |
|---|---|
| `PreToolUse` | 这个调用不执行，告诉模型哪个钩子出了什么错 |
| `UserPromptSubmit` | 你的话不发，还给你，写明原因 |
| `PreCompact` | 不压缩。窗口已经满了就停下，写明原因 |
| `PostToolUse` | 已经跑过了，结果留着，把错误附在后面 |
| `SessionStart`、`Stop`、`SessionEnd` | 没有可拒绝的，照常往下走，把错误给你看 |

- **和那两家的默认不同**：它们默认放行（Claude Code 写了 `"onFailure": "block"` 才拒绝）。我们反过来，写了 `"onFailure": "continue"` 才放行。说明文档和设置页要写明，免得照搬过来的脚本突然拦住东西时摸不着头脑。
- 同一个钩子连着 3 次没答清楚，界面给一个“这个会话里停用它”的按钮。不会自己停用。

## EX5 MCP 客户端

第一版只要工具。不做：服务器反过来问你或问模型、资源和提示词的列表、OAuth 登录。

**连上**：

| | 本机进程（stdio） | HTTP |
|---|---|---|
| 新的（2026-07-28，没有握手） | 先发 `server/discover`。答得上，或者答“版本不支持”（-32022，里面有它支持的） | 直接发，带 `MCP-Protocol-Version`、`Mcp-Method`、`Mcp-Name` |
| 旧的（2025-11-25 和更早） | 答别的错误，或 3 秒没声音：改发 `initialize` | 回 400 而且不是新的错误格式：改发 `initialize`，记住 `Mcp-Session-Id` |

- 新的每个请求都在 `_meta` 里带版本、我们是谁、会什么。工具参数标了 `x-mcp-header` 的，另外放一份到请求头；标得不合规定的，那个工具不要。
- 停掉一个调用：HTTP 关掉那个连接，本机进程发 `notifications/cancelled`。
- 一个 HTTP 回答可能是 JSON，也可能是 SSE，都要能读。

**工具怎么给模型**：

- 名字是 `mcp__服务器__工具`，不合规的字符换成 `_`，超过 64 个就截短加几位哈希。
- 开会话时一起起，最多等 10 秒。晚到的，工具在下一次问模型之前加进来（历史里一条，MP3 第 2 条）；起不来的告诉你，会话照常。
- 全部工具一共 128 个、512 KB（MP13），一个说明最多 2 KB。超出的不给模型，列出是哪些。
- 服务器自带的使用说明进提示词，每个最多 2 KB。

**审批**：都按“跑命令”那一类，要问你。它自己标的“只读”不信，除非你在配置里说信这个服务器。YCode 自己的服务是信的。

**结果**：文字照用，图片变成图片块，别的写成一行说明。`isError` 当失败。

**坏了**：进程退出，正在跑的调用算失败；下次用到时再起，10 分钟里最多 3 次。一个调用默认 60 秒，配置可以改。关会话：先关它的输入，2 秒没退就杀掉整个进程组。

配置沿用已有的库（`mcp/mcplib`、[MCP 库](../roles/mcp.md)）：`mcp.json` 里的服务器、项目的 `.mcp.json`（要你点头）。

## EX6 技能

一个文件夹加一个 `SKILL.md`，沿用已有的扫描和开关（[技能](../roles/skills.md)）：

- 程序把清单交给库：名字、一句说明、路径。清单进提示词，最多 200 个、共 32 KB，超出的不进清单，告诉你是哪些。
- 用到时模型自己用 `read` 去读，里面提到的文件也一样。库里没有专门的机制。
- 写了 `disable-model-invocation` 的不进清单，只能你自己点名。
- 你打 `/名字`：程序把 `SKILL.md` 的内容附在你的话后面。

## EX7 信任

项目里带来的钩子和 MCP 配置，等于让别人的仓库在你电脑上跑程序。

- 第一次要你点头，把要跑的命令完整列给你看。没点头之前不跑，会话照常。
- 按内容记：这一条配置的哈希，加上它提到的、项目里面的那些文件的哈希。变了就再问，切分支、拉代码带来的也一样。
- 只能记到直接提到的文件。脚本里再调用别的脚本，看不出来，提示里写明。
- 记在数据目录里，不写进项目。
- 没人看着的会话里，没点过头的一律不跑。

## EX8 长驻插件（以后）

要记着状态的、要弹对话框的、要加斜杠命令的，一次性的命令做不了。它们走插件系统已经设计好的协议（标准输入输出上的 JSON-RPC；握手 5 秒、一个请求 30 秒、一行 1 MB、同时 64 个；崩了退避重启，10 分钟 5 次就停用），多一组接口：登记工具、登记钩子。填的还是 EX2 的两张表，循环不用改。

要等插件系统的宿主先做出来，**不在这一批**。

## 怎么测

- **钩子**：一张表，脚本 × 事件 → 结果：每种退出码、每种答法、超时、起不来、打印 100 MB、打印半个 JSON、改参数、两个钩子互相改、在它跑的时候按停下。EX4 的每一格各一个。
- **给别人写的脚本**：从 Claude Code 的文档里取几个例子，原样放进来跑。
- **MCP**：`tests/` 里两个假服务器，新旧各一个，stdio 和 HTTP 都有：很慢、中途退出、乱码、超大的结果、工具名重复、`list_changed`。再拿三个公开的服务器各跑一次。
- **信任**：改一个字、改它提到的脚本、切分支，都要再问。
- **fuzz**：钩子的输出、MCP 的每种消息、`hooks.json`。

## 不做的

- 钩子的其他种类（发 HTTP、问模型、起子 agent）和那边的其他事件。
- 自动导入别的程序的钩子配置。
- 从钩子里换模型、换密钥、改发出去的请求。
