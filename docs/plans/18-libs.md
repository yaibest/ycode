# 第 18 批：共享库 ybase、YKit、YAgent

[计划总览](README.md) · 设计：[共享库](../design/libs/libs.md)（LB0–LB8）

**状态**：2026-12-20 立项，只有设计，还没开工；排期等用户定。会动三个新仓库（`yaibest/ybase`、`yaibest/ykit`、`yaibest/yagent`）、ycode 和 YRemote（`../yremote`）。

## 目标

- ycode 和 YRemote 共用同一份底层（ybase），YRemote 不再自己维护 util、sha256、proc、fs、http、wake。
- 界面部件（YKit）和 agent 核心（YAgent）可以单独给别的应用用：无界面进程不链 CUI，YKit 和 YAgent 互不依赖。
- 两个应用钉同一组库的版本，跨库改动有工具，发版钉 tag。

## 步骤和闸门

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| 0 | **准备**：<br>• `tools/sub.sh`（status / push / bump / sync）；<br>• CI 和 pre-push hook 检查 submodule 指针在远端找得到；<br>• fork 的 `ycode` 分支改名为 `yaibest`；<br>• YRemote 的 CUI、libnpf 指针和 ycode 对齐；<br>• YRemote 的 libuv、yyjson、monocypher 改成目录（和 ycode 同一版本）；<br>• cui-kit 改名为 `ykit`（仓库、target、头文件目录）；<br>• D5：公开名字改成 `kit_` | LB0、LB6、LB7 | 无 | <br>• ycode 和 YRemote 都能干净地克隆和构建；<br>• `sub.sh status` 显示两个应用钉同一组版本；<br>• `shot-diff.sh` 截图逐字节一致；<br>• ycode 的 `ycode_unit` 和受影响的自测通过；<br>• YRemote 的测试通过 |
| 1 | **ybase**：<br>• 先做 D6（反向引用改成回调）和 D3（sched 下沉）；<br>• 把 base、os（通用部分）、text、syntax、media、diagram 搬进 `yaibest/ybase`；<br>• 同一步按符号表把前缀改成 `yb_`，改生成脚本、重新生成；<br>• 带上 CLAUDE.md、check-deps、测试、fuzz、syntax 差分、NOTICE、CI | LB2、LB6、LB8 | 0 | <br>• ycode 全量 `tests/run.sh` 通过；<br>• syntax 和 Winc `ad6d8bf` 的差分零差异；<br>• `tools/fuzz.sh replay` 无崩溃；<br>• `check-cross.sh` 通过；<br>• 手机端交叉编译通过；<br>• ybase 自己的 CI 在三个平台通过 |
| 2 | **YRemote 接入 ybase**：<br>• 删掉重复的 util、sha256、proc、fs、http、wake；<br>• clipboard、ipc、svc、time 里通用的合进 `yos` | LB2 | 1 | <br>• YRemote 的测试通过；<br>• 它的 `src/base`、`src/os` 里只剩它独有的能力；<br>• 两个应用钉同一个 ybase 提交 |
| 3 | **YAgent 第一期**：<br>• D1；<br>• 搬 llm、SSE 和 WS 编解码、acp、jsonl、mcplib、tooldetail、acp_meta、modelmeta、toolrow；<br>• 改名 `ya_`，文字改成 id 加 `.ftl` 片段 | LB4、LB5 | 1 | <br>• 相关单元测试和 fuzz 在 YAgent 的 CI 里跑；<br>• ycode 的翻译、写提交信息（直连和 CLI 两条路）照常工作；<br>• 手机端的工具行照常显示 |
| 4 | **YKit 部件**：按耦合从低到高，每个部件一步，ycode 里对应的 view 改成绑定层：<br>1. 树和列表；<br>2. 标签；<br>3. 分栏和 dock；<br>4. 终端（字节流）；<br>5. 编辑器（`kit_doc_provider`）；<br>6. agentui：工具行 → 消息卡片 → 审批卡和提问卡 → 输入框 | LB3、LB5 | 0 | 每个部件：<br>• `shot-diff.sh` 截图逐字节一致；<br>• 在 `YCODE_WINDOW=1100x600`、`900x700` 下用多数据看过；<br>• 按键到出帧 4 ms、滚动 2 ms 的基准不退步。<br>全部做完：YRemote 至少用上其中一个部件 |
| 5 | **YAgent 第二期**：<br>• D2：`ya_driver` / `ya_host`；<br>• 搬走四个驱动，ycode 的 core 只剩 host 的实现和线程、条目的状态 | LB4、LB5 | 3 | <br>• mock agent 的自测全部通过；<br>• 用真实的 Claude（haiku）、Codex、omp（最便宜的模型、最低思考层级）各跑一次自测；<br>• fuzz replay 无崩溃；<br>• 全量 `tests/run.sh` 通过 |
| 6 | **YAgent 第三期**：自研 agent 的运行时（AP11），直接在 YAgent 里写 | LB4；[api-client.md](../design/agent/api-client.md) AP11 | 5 | 按 AP11 的设计验收 |

```
0 ──► 1 ──► 2
      1 ──► 3 ──► 5 ──► 6
0 ──► 4（4 的编辑器部件要等 1，因为要用 ytext、ysyntax）
```

第 2、3、4 步可以并行。第 4 步的树、标签、分栏、终端只依赖第 0 步。

## 开工时先验证的

- **符号表替换能不能一次编过**（第 1 步）：先在临时分支上跑替换脚本，统计编译错误。预期只有宏拼接一处；多出来的，先补进脚本再正式做。
- **YRemote 的 sha256 为什么和 ycode 的不同**（第 2 步）：先查清楚是功能不同（比如流式接口）还是只是写法不同，再决定合并后的接口。
- **libuv、yyjson 两边的版本**（第 0 步）：逐字比较 YRemote 的 submodule 提交和 ycode 目录里的版本，不一致的以 ycode 的为准，并在 YRemote 跑一遍测试。

## 不做

- 不拆资源层、`state.c`、`store.c`、core 进程和重连，也不拆 `mcp.c`、用量统计、bot（LB8 之后的“不拆的”）。
- 不把 ybase、YKit、YAgent 合成一个仓库（LB0）。
- 第 1 步不留过渡头文件，不做新旧前缀并存。
