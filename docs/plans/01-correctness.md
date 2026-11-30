# 第 1 批：现在就错的

[计划总览](README.md)

## 目标

已确认会出错、会丢东西、或挡着发 Linux 包的问题全部修掉；自测不再空过。

## 范围

| 条目 | 内容 | 设计 |
|---|---|---|
| T1、T2 | 等待超时即失败；场景开始清零测试计数；登记 REVERT 并加登记检查 | [testing](../design/stability/testing.md) |
| A1 | Git 视图显示工作区的改动 | [defects](../design/stability/defects.md) |
| A2、T7 | Linux 的 `cwd`；打包镜像里跑 `ycode_unit` | 同上、[testing](../design/stability/testing.md) |
| A3 | 停放区不丢未保存的改动 | [defects](../design/stability/defects.md) |
| C1 | 新建工作树离开 loop：**按工作树第 1 步做**，不做过渡版本 | [loop-deadlines](../design/stability/loop-deadlines.md)、[worktree 创建](../design/worktree/model-create.md) |
| C2 | 终端输入排队写 | [loop-deadlines](../design/stability/loop-deadlines.md) |
| G4 | `drv_codex.c` 放错位置的 free | [driver-turn](../design/agent/driver-turn.md) |
| G1、G2 | 轮次代号；迟到的停止不杀下一轮 | 同上 |
| G3 | 续接失败的统一兜底 | 同上 |
| G7（G60） | 生效设置落盘 | 同上 |

## 顺序

1. **T1、T2**，跑一次全量。冒出来的失败场景并入这一批。
2. 一行的和小的：G4、A1、A3、A2 + T7。
3. mock 补情形（中断、续接失败），然后 G1、G2、G3、G7。
4. C2。
5. C1（工作树第 1 步），删掉 `LOOP_RUN_SECONDS`。

## 完成标准

- 全量 `tests/run.sh` 通过，且里面没有“等不到也继续”的等待。
- `ycode_unit` 在 AlmaLinux 8 的打包镜像里通过。
- loop 线程上没有 `yc_run`（调试构建 assert）。
- `tools/fuzz.sh replay` 通过；G7 用真实的 Codex 验证一次“休眠后权限模式不变宽”。

## 不做

- 工作树的删除、起点选择、界面（第 2、4 批）。
- 交接文本的改进（G3 只用现有的全量交接）。
- 任何性能改动。
