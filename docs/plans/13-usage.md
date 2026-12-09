# 第 13 批：用量统计和套餐额度

[计划总览](README.md) · 设计：[用量统计和套餐额度](../design/product/usage.md)（Q1–Q14）· 调研：[`research/ycode-用量与额度设计.html`](../../research/ycode-用量与额度设计.html)

**状态**：12-08 立项，用户定马上开工（首次索引默认开、最近的先做；费用默认显示、写明按 API 价折算）。
- 第 0 步（12-09）：样例取自本机日志的真实形状，写进单元测试（`tests/unit/test_usage.c`），没有另存样例文件（日志里有对话内容，不进仓库）；`get_usage`、`agy /usage`、`omp usage --json` 的回答形状记在设计 Q7。
- 第 1 步（12-09）：闸门都过了。单元测试覆盖 Q4 的规则和数据库、查询；`fuzz_usage` 60 秒 241 万次、`fuzz_modelmeta` 60 秒 102 万次无崩溃，`tools/fuzz.sh replay` 通过；首扫 20–22 s、增量 74–87 ms、footprint 多 4 MB（`docs/testing.md`）；和 ccusage 逐日对过（Claude、Codex 一致，差异已说明）。全量 `tests/run.sh` 留到第 4 步。
- 第 2 步（12-09）：闸门过了。USAGESTATS 在默认窗口和 900×700 下通过（还在 1100×600 手动跑过），截图看过：几百条请求、十几个模型、四十个项目、一整年；不横向溢出。和设计不同：用量页在设置窗口里（`docs/usage.md`）。
- 第 3 步（12-09）：闸门过了。QUOTA 通过（429 退避、401 不再查、形状不认识）；`fuzz_quota` 60 秒 505 万次（修了一处溢出后）；同主机由单元测试断言（`yc_quota_url`）；LIMITS、USAGE、PROVIDERS 照旧通过。供应商对话框里的额度设置和“测试”挪到第 5 步。
- 第 4 步（12-09）：闸门过了。QUOTACLI 通过（mock 的四种 CLI、花了 token 的被拒）；真实 CLI 手动各跑一次（`YCODE_QUOTA_REAL` 见 `docs/testing.md`：Claude Code、Codex、Antigravity、omp 都答了，没开对话）；`fuzz_quota` 60 秒 352 万次，replay 通过；全量 `tests/run.sh` 跑了：这一批的失败都改了并重跑通过，剩下的是已知失败（`docs/testing.md`）。
- 第 5 步（12-09）：agy 和 OpenCode 的统计、火山的 AK/SK 签名、new-api 的用户余额、供应商对话框的额度设置和“测试”做完（`docs/usage.md`）。HMAC 过 RFC 4231 向量；`fuzz_usage` 是一个 target，agy、OpenCode 两种格式并进去了（第一个字节选，不另开 target），60 秒 221 万次；`fuzz_quota` 60 秒 331 万次；QUOTA、PROVIDERS 通过；全量 `tests/run.sh` 341 过、2 败（都是已知的 WTROW）。**没做**：OpenCode 2 的额度（本机没装，核不了回答的形状），留作缺口。本批结束。

## 目标

“用量”页能回答两个问题：这台机器上所有 agent 会话**花了多少**（按日、周、月、年，按模型、来源、供应商、项目，缓存率，按 API 价折算的钱，热力图），以及每个账号和供应商**还剩多少**（套餐窗口、余额、到期）。额度不再要先跑一轮才有，也不读任何 CLI 的登录凭据。

## 步骤和闸门

每一步做完都单独有用，可以停在那里。

| 步 | 内容 | 设计 | 前置 | 闸门（全部满足才开下一步） |
|---|---|---|---|---|
| 0 | 核对外部格式：用本机的日志各取样例（只留数字、id、模型名，去掉正文）放进 `tests/unit/data/usage/`；`get_usage`、`codex app-server`、`agy /usage`、`omp usage --json` 各跑一次，存回答的样例（账号打码） | Q2、Q4、Q7 | 无 | 样例齐了；和设计不一样的地方先改设计 |
| 1 | 索引：`core/usage/`（scan、parse_claude、parse_codex、parse_omp、rollup、price、usage_db）、`usage.db`、vendored zstd 的解压部分、models.dev 的价格 | Q1–Q5 | 0 | 单元测试覆盖 Q4 列的每一条规则；3 个 fuzz target 各跑 60 秒无崩溃；`tools/fuzz.sh replay` 通过；本机全量首扫有数字（时间、峰值内存）写进 `docs/testing.md`；增量 < 200 ms；和 ccusage 对同一份日志的总数对一遍，差异逐条说明 |
| 2 | 统计界面：`RK_USAGE`、`RK_USAGE_HEAT`、kit 的图表部件、用量页的“统计”分段、命令面板入口 | Q6、Q10 | 1 | USAGESTATS 通过；1100×600、900×700 截图看过（几百个文件、十几个模型、一整年）；查询 < 20 ms；首扫期间帧时不超预算 |
| 3 | API 额度：`RK_QUOTA`、Q8 的预设（GLM、MiniMax、Kimi Code、Kimi、DeepSeek、OpenRouter、OpenCode Go、sub2api、new-api、one-api 通用）、自动探测、自定义映射和“测试”、状态栏和供应商卡片改读 `RK_QUOTA` | Q8、Q9、Q10 | 0 | QUOTA 通过（含 429 退避、401 不重试、形状不认识）；`fuzz_quota` 60 秒无崩溃；“查询只发到同一主机”有断言；LIMITS 场景按新资源改完仍通过 |
| 4 | CLI 报的额度：Claude `get_usage`（并进探测）、Codex 主动 `account/rateLimits/read`、agy `/usage`、omp `usage --json`；“开了对话就停用”的保险 | Q7 | 3 | mock 的四种来源都有断言；真实 CLI 各跑一次（最便宜的配置），核没有开对话、没有花钱；**跑一次全量 `tests/run.sh`** |
| 5 | 补齐：agy 和 OpenCode 的日志统计、火山的 AK/SK 和签名（base 加 SHA-256 / HMAC）、new-api 的用户余额、OpenCode 2 的额度 | Q2、Q4、Q8 | 1、3 | `fuzz_usage_agy`、`fuzz_usage_opencode` 60 秒无崩溃；HMAC 过 RFC 4231 向量；**跑一次全量**，批结束 |

```
0 ──► 1 ──► 2
 └──► 3 ──► 4
1 + 3 ──► 5
```

- 1、2（统计）和 3、4（额度）两条线互不依赖，可以交替做。
- 第 4 步要等第 3 步，因为 CLI 报的额度也写进 `RK_QUOTA`，状态栏在第 3 步才换过去。

## 每一步的流程

同第 12 批：先核对代码和外部行为，不一致的先改设计；新断言先在旧代码上失败一次；做完把实现说明写进 `docs/`（统计和额度写进 `docs/agents-session.md` 的“额度”一节，或拆出 `docs/usage.md` 并加进 CLAUDE.md 的 docs 索引），设计里的条目标“已做”。

## 落地时要改的

- CLAUDE.md 的选型表加 zstd（只用解压部分，BSD），`THIRD-PARTY-LICENSES.txt` 重新生成。
- `docs/structure.md` 加 `core/usage/` 和 zstd。
- `docs/agents-session.md` 的“额度”一节：`RK_AGENTOPTS` 的 `limits:<agent>` 换成 `RK_QUOTA`。

## 不在这一批

Q14 列的；Qwen Code、Kimi CLI、Amp 的日志；Cursor 和 Copilot 的额度；Xiaomi MiMo、Vercel、Groq 的额度预设。
