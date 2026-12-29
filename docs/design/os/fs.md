# os 文件系统层：路径入口和文件操作（F1–F11）

[设计总览](../README.md) · 相关：[网络层](network.md)（同样是“各处自己拼”收成一个接口）、[`docs/platform.md`](../../platform.md)（Windows 实机踩到的）、[远程](../remote/remote.md)（core 跑在远程机器上，本层不需要为远程留口子）

**状态**：2026-12-12 草稿；12-13 用户定为“照建议做”，同日在分支 `ycode/fs-layer` 做完第 0–5 步。和草稿不同的地方在末尾“实现时改的”；第 0 步量到的写在“验证结果”和 [`docs/platform.md`](../../platform.md)。

## 为什么要专门设计

2026-12-12 Windows 用户添加 Codex 账号报“无法创建文件夹 C:\Users\…\.codex-915”：`core/agent/accounts.c` 自己写的逐级 mkdir 把“`C:` 这一级建不成”当成了失败。修的时候顺着看下去，同一个文件夹输入框还有五个问题（相对路径、`~user`、分隔符混用、同名文件当成功、链接失败不说），而且每一个在别的地方都有同样的写法。

`docs/platform.md` 记下的 Windows 问题，大半是文件系统的：`rename()` 不覆盖、分隔符、绝对路径不只是 `/` 开头、程序的当前目录删不掉、权限位没有意义、目录联接要用 unlink 删，现在又加上 `C:`。每一条都是在撞到它的那个调用处修掉的，别处同样的写法没跟着改，也没有一个地方能让下一个人照着写对。

### 现状：三种写法，同一件事写好几份

文件操作有三种写法混在一起：直接调 libuv 的 `uv_fs_*`（非测试代码 312 处，25 个文件，`uv_fs_req_cleanup` 120 处），C 库的 `fopen` / `remove` / `stat`（约 100 处），`base/util.c` 里零散的 `yc_*`（`yc_mkdirs`、`yc_read_file`、`yc_write_atomic`、`yc_rename`、`yc_file_exists`、`yc_rmdir_empty` 和路径的字符串函数）。

只读的 `uv_fs_stat`、`uv_fs_scandir` 本来就跨平台，问题不在它们。问题在**写类操作和路径入口**：

| 做的事 | 写了几份 | 不一致、不对的地方 |
|---|---|---|
| 展开 `~` | 6 份：`accounts.c`、`agents.c`（12-12 收进 `yb_path_expand`）、`settings.c`、`termhost.c`、`os/env.c`、`yb_home_dir` 自己 | 原来两份直接用 `uv_os_homedir`，测试设的假 `HOME` 不生效；有的把 `~foo` 当成 `<home>foo` |
| 逐级建文件夹 | 2 份：`yc_mkdirs`（34 处调用）、`accounts.c` 的 `mkdirs` | 一个 0755、一个 0700；中间一级失败算不算失败不一样（12-12 的 bug）；`yc_mkdirs` 已存在的是文件也返回成功 |
| 先写临时文件再改名 | `yc_write_atomic` 1 份，手写 11 份（`core.c`、`roles.c` ×2、`skillinstall.c`、`skillsoff.c`、`mcpstate.c` ×2、`mcp.c`、`attach.c`、`backup.c`、`accounts.c`） | 手写的都不 fsync；临时文件名固定 `<path>.tmp`；要 0600 的是 `fopen` 建好以后再 `chmod`，**中间有一段时间按 umask 可读**（`core.token`、`agents.json` 的 key）。手写的原因：`yc_write_atomic` 新文件固定 0644 |
| 删目录树 | 2 份：`skillinstall.c` 的 `rmtree`、自测的 `test_rm_tree` | `rmtree` 对链接用 `remove()`，Windows 上删不掉目录联接（同一文件的 `unlink_link` 注释里写着）；只读文件（git 的对象文件）在 Windows 上 `remove()` 失败，没处理 |
| 建 / 读目录链接 | 4 处直接调 `uv_fs_symlink` / `uv_fs_readlink` | 失败处理各不相同，多数忽略 |
| 删文件 | `remove()` 约 50 处 | Windows 上文件被别的进程开着（agent、杀毒、编辑器）时失败，没有一处重试 |
| 报错 | 大多返回 bool | 原因丢了，界面只能说“失败”，说不出是没权限、名字不合法还是被占用 |

### 问题

1. **知识散在调用处。** Windows 的规矩只活在修过它的那一处，新代码照别处抄就又错一遍。
2. **路径从外面进来时没有统一的入口。** `docs/platform.md` 定了“路径在 ycode 里一律用 `/`、从外面进来的在入口转”，但“入口”是约定，没有函数，也没有检查；`~`、相对路径、`~user` 每个入口各自处理。
3. **写文件的安全性不一致。** 有 key 的文件有一段时间可读；不 fsync 的在断电时可能留下空文件（`agents.json`、`mcp.json` 被清空，用户的配置就丢了）。
4. **错误没原因。** 用户报“无法创建文件夹”时，我们和用户都不知道为什么。
5. **Windows 的几类情况没人管**：长路径（清单里没有 `longPathAware`，超过 260 字符就失败）、文件被占用、保留名（`CON`、`NUL`…）和以空格或点结尾的名字。

## 目标和不做的

**目标**：写类的文件操作和“外面来的路径”只有一种写法，三个平台行为一致；出错带原因；Windows 的规矩写在一个地方，并有在 102windev 上跑的单元测试。

**不做的**：

- 不包装只读的 `uv_fs_stat`、`uv_fs_scandir`、`uv_fs_open` + read：它们没有平台差异，包一层只是换个名字。
- 不做可替换的接口（vtable）：远程模式是 core 跑在远程机器上，本机的 core 不经这一层访问远程文件。
- 不做异步接口：这些函数都在线程池的工作函数里用（core 的 loop 上本来就不许读写文件），同步就够。
- 不动项目文件的读写通路（`core/fs/files.c` 的保存已经走 `yc_write_atomic`）、不动垃圾桶（`os/trash_*` 已经分平台）。

## 设计

### F1 放在哪

- **路径的字符串函数留在 `base`**（不碰磁盘）：已有 `yb_path_fwd`、`_under`、`_same`、`_absolute`、`_resolve`、`yb_basename`，12-12 加了 `yb_path_expand`。
- **碰磁盘的放进 `third_party/ybase/src/os/fs.h`**，实现 `os/fs.c`（大部分用 libuv，三个平台共用），Windows 特有的部分放 `os/fs_win.c`、其余平台 `os/fs_posix.c`（按“能力_平台”命名）。core 和 UI 都能用（UI 写自己的东西：备份、托盘日志）。
- `base/util.c` 里现有的 `yc_mkdirs`、`yc_write_atomic`、`yc_rename`、`yc_rmdir_empty` 搬进 `os/fs`，旧名字在迁移期间留作转发，迁完删掉。`base` 照规则只依赖 libc，碰磁盘的本来就不该在那里。

### F2 路径入口

```c
/* 从外面来的路径（设置里填的、对话框选的、环境变量、agents.json）：展开 "~"、"~/"、"~\"，转成 "/"，要求是绝对路径。
 * 失败返回 NULL 并给出原因：YB_PATH_RELATIVE（相对路径、"~name"）、YB_PATH_NO_HOME、YB_PATH_EMPTY */
char *yb_path_from_user(const char *raw, int *why);
```

所有“人填的路径”都从它进来：账号文件夹、worktree 位置的设置、运行配置的工作目录、终端的起始目录、项目的文件夹。现有的 6 份 `~` 展开删掉。agent 报的路径不走它（那是 `yb_path_under` 的事）。

### F3 错误

函数返回 libuv 的负数错误码（0 成功），不再返回 bool。给人看的原因用一个函数换成文案 id：

```c
const char *yc_fs_err_id(int err);   /* UV_EACCES → "core-fs-err-access" ...；没收录的返回 NULL，由调用方用 uv_strerror 的原文 */
```

收录常见的几种：没有权限、不存在、已是文件 / 已是文件夹、名字不合法、路径太长、被别的程序占用、磁盘满、只读的盘。文案在 `core.ftl`（`core-fs-err-*`），报错时拼成“无法创建文件夹 {路径}：{原因}”。

### F4 函数清单

```c
int yb_fs_mkdirs(const char *path, int mode);          /* 只看最后一级的结果；已在的必须是文件夹，否则 UV_ENOTDIR */
int yb_fs_write_atomic(const char *path, const void *data, size_t n, int new_mode);
                                                       /* 临时文件随机名、建时就是 new_mode（已有的文件保留它的权限）、fsync、改名；链接写到它指向的文件 */
int yb_fs_set_mtime(const char *path, int64_t sec);    /* 改“最后修改时间”，到秒；给靠时间判断的复制品用（git 的 index），2026-12-28 加 */
int yb_fs_rename(const char *from, const char *to);    /* 覆盖已有的；Windows 上被占用时短暂重试（F8） */
int yb_fs_remove(const char *path);                    /* 文件或空文件夹或链接（不跟着链接走）；Windows 上去掉只读属性、被占用时重试 */
int yb_fs_rmtree(const char *path, int max_depth);     /* 链接只删链接本身；只读文件也删；深度上限，超过就停并返回 UV_ELOOP */
int yb_fs_link_dir(const char *target, const char *at);/* POSIX 符号链接，Windows 目录联接（不要权限） */
typedef enum { YB_FS_NONE, YB_FS_FILE, YB_FS_DIR, YB_FS_LINK, YB_FS_OTHER } yb_fs_kind;
yb_fs_kind yb_fs_kind_of(const char *path, bool follow);
char *yb_fs_read(const char *path, size_t max, size_t *len, int *err);   /* 即 yc_read_file，加上错误 */
```

只这些。每个函数开头的注释写清它在 Windows 上和 POSIX 上做了什么不同的事。

### F5 原子写

替换 11 处手写的。和现在的 `yc_write_atomic` 比，多两件事：`new_mode` 在建临时文件时就给（`uv_fs_open` 的 mode，不再事后 `chmod`）；返回错误码。写失败时删掉临时文件。启动时清理上次留下的 `*.ycode-xxxxxxxx`（数据目录里的；项目里的由保存的人清理，不扫项目）。

fsync 的代价：这些文件都很小、写得不频繁（配置、记录），fsync 一次在 SSD 上是毫秒级，可以接受。编辑器保存本来就 fsync。

### F6 建文件夹

就是 12-12 修好的 `accounts.c` 版本：逐级建、只看最后一级、最后再确认是文件夹。`yc_mkdirs` 的 34 处调用改过来时，各自按需要给 mode（ycode 自己的数据 0700，项目里的 0755）。

### F7 链接

`yb_fs_link_dir`：POSIX 用符号链接；Windows 用目录联接（不需要管理员或开发者模式，但目标必须是本机的绝对路径，网络盘上建不了）。删除用 `yb_fs_remove`，它认得链接。读链接（`skills.c`、`skillinstall.c` 判断“是不是我们建的”）照旧用 `uv_fs_readlink`，比较用 `yb_path_same`。

### F8 被占用时重试（Windows）

Windows 上文件被别的进程以不共享删除的方式开着时，改名和删除报 `EBUSY` / `EPERM` / `EACCES`。agent 正在读写、杀毒软件在扫、编辑器开着都会这样，持续时间通常很短。

`yb_fs_rename`、`yb_fs_remove`：在 Windows 上遇到这三种错误时，按 10、20、40、80、160 ms 退避重试，最多约 300 ms，还不行就返回错误。只在线程池里调（不会卡 loop）。POSIX 上不重试。

### F9 长路径（Windows）

`MAX_PATH` 是 260。worktree 嵌套深一点、`node_modules` 里的文件、Codex 的会话文件夹（按日期分层）都可能超过。

做法：在 `packaging/windows/ycode.manifest` 里加 `longPathAware`。它还需要系统打开 `LongPathsEnabled`（Windows 10 1607 起，默认关，要管理员改注册表），我们不替用户改。没开时路径太长的操作返回 `ENAMETOOLONG`，F3 的文案说清楚，并指向帮助（怎么打开）。

不做的：自己在路径前加 `\\?\`。libuv 内部转宽字符时不加，我们的包装里加了也只覆盖一部分，行为反而更难说清。

### F10 名字检查

`yc_fs_name_ok(const char *name)`（`base`，纯字符串）：在 Windows 上不合法的名字（`< > : " | ? *`、控制字符、以空格或点结尾、`CON`、`PRN`、`AUX`、`NUL`、`COM1`–`COM9`、`LPT1`–`LPT9`，带不带扩展名都算）。**所有平台都检查**：同一个仓库会在 Windows 上被打开，在 macOS 上建了 `aux.c`，Windows 用户就检出不了。

只用在 ycode 帮用户起名或用户在 ycode 里起名的地方：新建文件 / 文件夹、改名、账号文件夹、bot 的文件夹、worktree 的名字。不用在读已有文件上。

### F11 规则检查

`tools/check-deps.sh` 加一条，照禁止裸 `snprintf` 的做法：在 `third_party/ybase/src/os/fs*.c` 和测试之外，禁止 `uv_fs_mkdir`、`uv_fs_rename`、`uv_fs_unlink`、`uv_fs_rmdir`、`uv_fs_symlink`、`remove(`、`rename(`（已有）、`mkdir(` / `_mkdir(`，以及以写方式 `fopen`（`"w`、`"a`）。确实要例外的（`os/trash_*`、`os/selfupdate_*`、读写 SQLite 的）登记在脚本里并写明原因，同 R1 的例外清单。

## 步骤

| 步 | 内容 | 做到什么算完 |
|---|---|---|
| 0 | 在 102windev 上验证“没验证的”每一条，写一个最小程序 | 每条有结论，写回本文 |
| 1 | `os/fs.h`、`fs.c`、`fs_win.c`、`fs_posix.c`；`yb_path_from_user`、`yc_fs_name_ok`；`core-fs-err-*` 文案；单元测试 | `ycode_unit` 在 Mac 和 102windev 都过，Windows 的情况都有用例（见下） |
| 2 | 迁移写了好几份的：`~` 展开 6 处、建文件夹 2 份 + 34 处调用、原子写 11 处、删目录树、链接 4 处 | 相关自测在 Mac 和 102windev 通过；`base/util.c` 的旧函数删掉 |
| 3 | 报错带原因：用到 F3 的地方（账号、bot 文件夹、新建文件、worktree 位置、技能安装） | 自测里断言至少一种原因的文字 |
| 4 | F11 的规则，剩下的写类调用迁完（`remove()` 那 50 处里该迁的） | `check-deps.sh` 通过；全量 `tests/run.sh` 在 Mac 通过，102windev 跑一次全量 |
| 5 | F9 的清单和文案、F10 用到各入口 | 102windev 上一个超过 260 的路径：没开系统设置时给出说明，开了以后能用 |

第 1 步完成后，第 2、3 步可以按文件分批做，每批单独提交。

### 单元测试里要有的 Windows 情况

`C:/x` 和 `C:\x`、`\\server\share\x` 的逐级建；已在的是文件；建在只读文件夹下（原因是没有权限）；删只读文件；删目录联接不删到它指向的东西；删树里有联接；改名覆盖已有的；改名时目标被另一个线程开着（不共享删除），在重试时间内关掉能成功，超时返回 `EBUSY`；`~`、`~/`、`~\`、`~bob`、空串、相对路径；`yc_fs_name_ok` 的每一类。

## 验证结果（第 0 步，2026-12-13，102windev 和 macOS）

`tests/unit/test_fs.c` 在两边都跑，量到的打在日志里：

- **libuv 的 `uv_fs_lstat` 把目录联接报成 `S_IFLNK`**（Windows 上 `0120000`），删树不会钻进联接。为保险，`yb_fs_kind_of` 在 Windows 上对报成文件夹、但能 `readlink` 的也当链接。
- **`uv_fs_unlink` 能删目录联接，也能删只读文件**（先去掉只读属性），C 库的 `remove()` 两样都不行。
- **`C:` 的 mkdir** 不成功也不报“已存在”；只看最后一级的做法在 `C:\…`、`C:/…` 两种写法下都建得成。
- **被别的程序开着、不共享删除的文件**：改名和删除报 `EBUSY`；按 10–160 ms 退避重试，持有 80 ms 的能改名成功，一直持有的约 360 ms 后放弃。
- **长路径**：102windev 的 `LongPathsEnabled` 是 0（系统默认），超过 260 字符的路径报 `ENOENT`；现在说成 `ENAMETOOLONG`（“路径太长”，提示去打开系统设置）。打开以后的效果没有在那台机器上试（没去改它的系统设置）。
- **目录联接的目标用 `/` 写**也能建（libuv 自己换成 `\`）。

## 定下来的（2026-12-13，用户：照建议做）

| 问题 | 定的 |
|---|---|
| 碰磁盘的函数放哪 | `os/fs`，`base` 里的旧函数迁走（`yc_read_file`、`yc_file_exists`、`yc_mkdirs`、`yc_rename`、`yc_write_atomic`、`yc_rmdir_empty` 已删） |
| 错误怎么表示 | libuv 的负数错误码 + `yb_fs_err_text` 换文案 |
| fsync | 原子写一律 fsync |
| 被占用重试 | 只在 Windows、只对改名和删除、约 300 ms |
| 长路径 | 清单加 `longPathAware`，不改注册表，太长时说明 |
| 名字检查 | 所有平台都按 Windows 的规矩查 ycode 起的名字 |
| 迁移的范围 | 只管写类和路径入口；只读的 `uv_fs_*` 不动 |

## 实现时改的（和上面 F1–F11 不同的地方）

- **返回 bool，错误经可选的 `int *err` 带回**，不是直接返回错误码。几十处调用原来都是 `if (!yc_mkdirs(x))` 这种写法，返回值的真假一旦反过来很容易漏改；现在“真 = 做成了”不变，要原因的地方传 `&err`。
- **没有 `fs_win.c` / `fs_posix.c`**：验证下来 libuv 在 Windows 上已经处理了联接和只读，剩下的只有重试和长路径两处，用 `#ifdef _WIN32` 写在 `fs.c` 里。
- **多了三个函数**：`yb_fs_mkdir`（一级、不覆盖已有的：新建文件夹）、`yb_fs_write_atomic_parts`（几段拼起来写，编辑器的备份是“头 + 正文”，不为它把正文复制一遍）、`yb_fs_write_file`（交给别的程序读、用完就删的临时输入：格式化器的输入、git 的 stdin，不 fsync、不改名）。
- **私有文件一律私有**：`new_mode` 是 0600 时，已有的文件也去掉组和其他人的权限位（`agents.json` 原来若是 0644，下次写就收紧）。
- **原因的文案能嵌在另一条里**：`yb_fs_err_text` 返回 `YB_T_REF`（`\x0e`）+ 文案 id，UI 的 `yc_tr_core` 把参数里这样的 id 也翻译（“无法创建文件夹 X：没有权限”）。
- **启动时清理**：core 启动后在 IO 车道上扫数据目录和它下面 ycode 自己写的几个文件夹（`run`、`mcp`、`backups`、`attachments`、`roles`、`themes`、`syntaxes`、`update`），删掉一分钟以前留下的 `*.ycode-xxxxxxxx`。项目里的不扫。
- **路径入口**用在：账号文件夹、worktree 位置的设置、添加和移动项目（原来相对路径会当成 core 的工作目录下的）。终端的 shell 设置只展开 `~`（它也可以是 PATH 上的名字）。
- **名字检查**用在：文件树里的新建文件 / 文件夹（每一级）和改名（新的最后一级）。bot 和 worktree 的文件夹名是 ycode 按规则生成的，没再查。
- **报错带原因**的：账号、`agents.json` 写不进、bot 的家建不成、文件树的新建 / 改名 / 移到废纸篓、git 暂存时的临时文件。
