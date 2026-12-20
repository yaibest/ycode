# 自定义语法高亮：配色细分和用户的语言文件（Y1–Y6）

[设计总览](../README.md) · 2026-12-08 · **Y1–Y6 已做（2026-12-08）**，实现说明在 `docs/editor.md` 的“按 token 配色、用户的语言文件”。和这里不同的地方：UI 的集合注册表在 `look/syncolor.c`（单元测试要链它），不在 `usersyntax.c`；文档仍存语言指针，换集合时在 UI 线程上逐个按文件名和第一行重找（效果同“存 id 到用时再取”）；代码块缓存的键带集合版本。待定的两条没做。

## 一句话

两件事分开做：

1. **配色**（Y1）：主题已经能改语法颜色，但只有 9 个槽。改成按词法器的 21 种 token 都能单独设色，没设的回落到现在的槽。
2. **规则**（Y2–Y6）：用户在数据目录的 `syntaxes/*.json` 里写语言文件，内容就是 `yb_language` 那些字段的 JSON 形式。可以只做文件关联，可以继承内置语言改几项，也可以写一种新语言。core 读文件，经资源发给 UI，两边各自在运行时建出同一张语言表。

**不做**：导入 TextMate（`.tmLanguage` / VS Code 的 grammar）和 Sublime 的语法文件，也不把 tree-sitter 加回来。原因见末尾的“没选的方案”。

## 现在

- **词法器是表驱动的。** 一种语言就是一个 `yb_language`（`third_party/ybase/src/syntax/syntax.h`），由几十个开关和列表组成：扩展名、文件名、`#!` 解释器、关键字、内置名、注释、各种字符串、插值、heredoc、装饰器、变量写法、缩进等。`lexer.c` 只读这些字段，里面没有一处按语言 id 判断（2026-12-08 核对过：`strcmp(...->id` 在 `lexer.c` 里是 0 处）。
- 内置 67 种语言在 `lang_table.c` 里，是 `tools/winc-syntax-langs.py` 生成的静态数据。`lang.c` 的 `yb_syn_find` / `yb_syn_detect` / `yb_syn_language_at` 只认这张静态表。
- **两个进程都用这张表。** core 有 `core/fs/search.c`（大纲、跳转）、`core/fs/checkers.c`、`core/git/jobs.c`，其中前两个在线程池里调用。UI 有编辑器（`editor_internal.h` 的 `lang`、`park.c` 的 highlighter）、`nav.c`、`fold.c`、`look/syncolor.c`（预览、diff、聊天代码块）和 `look/fileicons.c`。
- **语言编号进了行状态。** Markdown 代码块的状态是 `YB_LS_FENCE`，`b` 的高 8 位是语言在表里的下标（`lexer.c` 的 `fence`，0xFF 表示没有）。`yb_syn_fence_language` 只接受下标小于 256 的语言。
- **语言专属的分析按 id 判断。** `lint_code.c`、`lint_config.c`、`lint.c`、`lint_refs.c`、`symbols.c`、`scopes.c`、`editing.c`、`suggest.c` 里有二十来处 `strcmp(id, "python")` 这类判断。
- **配色有 9 个槽。** `syncolor.c` 把 21 种 `yb_tok_kind` 合并成 CUI 的 `cui_syntax_kind`（10 种，其中 `PUNCT` 只给 diff 的删除行用）。主题文件的 `"syntax"` 对应 `YC_SC_*` 的 9 个槽（`look/theme.h`）。
- 主题文件的那条通路已经有了：`core/fs/themes.c` 读数据目录的 `themes/` 并监视它，生成资源 `RK_THEMES`；UI 在 `look/userthemes.c` 里解析，失败的连同原因交给设置页显示。语言文件照抄这条通路。

## Y1 配色细分到每种 token

**要的**：property 和 variable、heading 和 decorator、tag 和 keyword 这类现在只能同色的，能分别配色。

- 主题文件加一个可选的 `"tokens"` 对象，键是 token 的名字（`keyword`、`builtin`、`type`、`string`、`escape`、`number`、`comment`、`function`、`decorator`、`property`、`variable`、`tag`、`attribute`、`heading`、`emphasis`、`strong`、`link`、`inserted`、`deleted`、`warning`），值是 `#RRGGBB`。没写的 token 用现在的映射回落到 9 个槽，所以现有的主题文件一个字都不用改，颜色也不会变。
- `kit_theme_tokens` 加 `kit_color tok[YB_TOK_COUNT]` 和一个“设过”的位图；`kit_palette_build` 把没设的从 `syntax[]` 填进来。
- CUI：`cui_syntax_kind` 在 `CUI_SYNTAX_CONSTANT` 后面**追加**槽位，现有的值不变；主题里的 `syntax[10]` 跟着加长。CUI 自带的高亮器（`cui_code.c` 的 `TK_*`）不产出新槽，它的静态断言要从“个数相等”改成“前 10 个对得上”。照规矩先读 `third_party/cui/CLAUDE.md`，并在 `README.ycode.md` 里记一笔。
- `syncolor.c` 的映射改成一对一（token → 同名的槽），合并的逻辑挪到调色板里做。**span 里只放种类，不放颜色**，所以切换主题时不用重算 span，代码块缓存的键也不用变。
- 设置页的主题说明和 `CMD_THEME_NEW` 写出的示例文件里，加上 `tokens` 的写法。

量：小。可以单独先做。

## Y2 语言文件的格式

位置是数据目录的 `syntaxes/*.json`，一个文件一种语言。三种写法用同一个格式：

```jsonc
// 1. 只做文件关联：.tpl 按 HTML 着色
{ "id": "html", "merge": true, "extensions": ["+", "tpl"] }

// 2. 继承内置语言，改几项：同 id 就是“修改内置的 Python”
{ "id": "python", "merge": true,
  "keywords": ["+", "struct", "typedef"] }

// 3. 新语言，从一种内置语言起步
{ "id": "mydsl", "name": "My DSL", "base": "lua",
  "extensions": ["mdsl"],
  "keywords": ["rule", "when", "then", "end"],
  "builtins": ["emit", "log"],
  "line_comments": ["--", "//"],
  "block_comments": [["/*", "*/"]],
  "nested_comments": false }
```

规则：

- **`id`** 必填，只能用 `[a-z0-9_-]`，不超过 32 字节。`name` 选填，默认等于 id。
- **`base`**：新语言从哪种语言起步（只能是内置语言），不写就从一种什么都关着的空语言起步。起步时复制 base 的全部字段，文件里写了的字段覆盖它。
- **`merge: true`**：文件的 id 和一种内置语言相同时，表示“修改这种内置语言”。新语言保留原来的 id，所以 lint、大纲、跳转这些按 id 判断的分析照常生效。没写 `merge` 又和内置 id 重名的，算错误，不加载。这样不会因为一时手误把内置语言整个换掉。
- **列表字段**（`extensions`、`file_names`、`name_prefixes`、`interpreters`、`keywords`、`builtins`、`line_comments`、`raw_prefixes`、`script_tags`）默认整个替换。第一个元素是 `"+"` 时改为追加，是 `"-"` 时改为从继承来的列表里删掉后面那些。
- **字段名**和 `yb_language` 的成员同名，枚举用字符串：`raw_strings`: `"none" | "rust" | "cpp" | "swift"`，`heredocs`、`markup`、`variables` 同理。字符集合（`surround`、`key_separators`、`name_chars`、`name_sigils`、`name_suffixes`、`indent_after`）写成字符串，每个字符算一个。`escape_char`、`interpolation.close` 写成单个字符的字符串。
- **不开放的字段**：`markdown`、`markup`、`stylesheet`、`script_tags`、`block_scalars`、`percent_literals`。这些在词法器里牵着嵌入语言、Markdown 代码块、HTML 里的 `<script>` / `<style>`，状态里存的是语言下标，组合起来容易出现内置语言从来没走过的路径。它们只能从 `base` 继承，文件里写了就报“这个字段不能改”。以后真有需要，等 fuzz 把这些组合跑过了再放开。
- 未知的键报错，不忽略。拼错字段名时，用户能看到是哪一个。
- 文件里允许 `//` 和 `/* */` 注释（只在这个解析器里允许，主题文件维持原样）。

**单词规则**：关键字和内置名只认 ASCII、不超过 24 个字符的词。这是词法器 `ascii_word` 现有的限制，超出的条目在加载时就报出来，不要留到着色时才悄悄不生效。

## Y3 语言表：一份不可变的快照

现在的静态表 `YB_SYN_LANGUAGES[]` 换成“语言集”：

```c
typedef struct yb_syn_set yb_syn_set;     /* 内置的加上用户的；建好后只读 */
const yb_syn_set *yb_syn_builtin(void);   /* 只有内置语言，进程内常驻 */
yb_syn_set *yb_syn_set_build(const char *const *files, const size_t *lens, int n,
                             yb_syn_report *report);   /* 纯函数：解析、校验、建表 */
void yb_syn_set_free(yb_syn_set *s);
uint64_t yb_syn_set_version(const yb_syn_set *s);

const yb_language *yb_syn_set_find(const yb_syn_set *s, const char *key);
const yb_language *yb_syn_set_detect(const yb_syn_set *s, const char *file_name, const char *first_line);
const yb_language *yb_syn_set_at(const yb_syn_set *s, int i);
int yb_syn_set_fence_language(const yb_syn_set *s, const uint32_t *info, size_t n);
```

- 一个集合用一块 arena：语言结构体、全部字符串、列表、字符集合都在里面，一次释放。`yb_language` 的字段都是 `const` 指针，指向 arena 里的数据就行，结构体本身不改。
- **识别顺序**：用户的语言先查，内置的后查。查文件名、名字前缀、扩展名都是这个顺序，所以 `.tpl` 可以改指向别的语言。被 `merge` 修改的内置语言替换在原来的下标上，其他内置语言的下标不变。
- **下标**：内置 67 种占 0–66，用户的新语言从 67 往后排。总数上限 `YB_SYN_LANG_MAX = 255`（0xFF 是“没有”），给用户的新语言留 `YB_SYN_USER_MAX = 64` 个（见“上限”）。
- **嵌入语言**：词法器里的 `yb_syn_state_language`、`fence`、`yb_syn_embedded` 现在调全局的 `yb_syn_language_at` / `yb_syn_find`。改成从 lexer 收到的集合里取：`yb_syn_line` / `yb_syn_scan` 加一个 `const yb_syn_set *` 参数（`yb_highlighter` 建的时候带上它）。原来的函数保留，用内置集合。所以 `tests/unit/test_syntax.c` 的差分测试走的还是内置集合，“和 Winc 零差异”的要求不受影响。
- 层次不变：`syntax/` 只解析调用方交来的字节，不读文件，不碰线程。

## Y4 两个进程怎么拿到同一份

照主题的做法：**core 读文件，两边各自解析。** 解析是纯函数，同样的字节建出同样的表。

| 环节 | 做法 |
|---|---|
| 读 | 新资源 `RK_SYNTAXES`（`core/fs/syntaxes.c`，IO 车道）。格式和 `RK_THEMES` 相同：每个文件一段“名字 \t 长度 \n 字节”，超过上限的长度记 -1，多出来的记一行 `more \t N`。启动时建好文件夹并用 `uv_fs_event` 监视，文件一变就让资源出新版本 |
| core 侧 | core 自己也订阅这份数据：内容变了，就在 BULK 车道上 `yb_syn_set_build`，回到 loop 的 after 回调里换成新集合（`CORE.syn`）。在那之前用旧的 |
| UI 侧 | `ui/look/usersyntax.c` 一直订阅 `RK_SYNTAXES`（后台优先级）。新版本到了，在 UI 的工作线程上建集合，建好后回 UI 线程，在 drain 里换上去 |
| 版本 | 两边的集合都带资源的版本号。core 的结果（大纲、检查、搜索）里带上它是用哪个版本算的，和 UI 的对不上就丢掉，或者标为过期重算 |
| 出错 | `yb_syn_report` 列出每个文件的结果：加载了、哪一行哪个字段错了、和谁冲突。设置的“编辑器”页加一个“语言文件”小节，照主题页的样子显示这些原因，加一个“打开文件夹”和“新建示例”（`CMD_SYNTAX_NEW` 写一个带注释的示例文件） |
| 第一帧 | 不用等它。语言文件还没到时用内置集合着色，到了以后重新着色，差别只在用户改过的语言上。这和主题不一样：主题不对是整屏闪一下，语言不对只是几行颜色晚一点出来 |

R1：UI 不读数据目录，只拿资源；远程时 core 在主机上，用的是主机上的语言文件，和主机上的主题一样。

## Y5 换集合：借来的指针

12-03 的状态栏闪退规则在这里最容易犯。`const yb_language *` 被很多地方存着：编辑器的文档、highlighter、`nav.c`、折叠、代码块缓存，core 的任务也会存。

**core**：

- 线程池的任务在提交时记下当时的集合，并在集合上记一次引用。计数只在 loop 上加减（提交和 after 回调都在 loop 上），所以不用锁，也不用原子操作。
- 换集合时，旧的挂进“退役”列表，引用归零时在 loop 上释放。退役列表有上限（4 个）；到了上限还没释放，说明有任务卡住了。这时不再接新集合，记日志，计数加一，等旧任务结束（任务本身有截止时间，卡不了太久）。

**UI**：

- 文档只存语言的 **id**（定长字符串），每帧用到时从当前集合里取指针，取到的指针只在那一段代码里用（这一条本来就是 CLAUDE.md 的要求）。
- 换集合在 drain 里做，按顺序处理三件事：1）每个打开的文档按 id 重新取语言，取不到就重新识别（用户删了自己的语言，文档回到按文件名识别的结果）；2）每个 highlighter 换成新语言，并从第 0 行起作废（`yb_highlighter_invalidate_from(h, 0)`），可视区按现有的每帧预算重新算；3）代码块缓存的键加上集合版本，旧版本的条目自然淘汰。之后才释放旧集合。
- UI 的工作线程如果正拿着旧集合（建新集合的那一个除外），照 core 的办法计数，计数只在 UI 线程上加减。

**行状态**：`YB_LS_FENCE` 里存的是下标。换集合时 highlighter 整个作废，所以不会出现“用新表去解释旧下标”的情况。修改内置语言时下标不变，用户的新语言按文件名排序后分配下标，排序稳定，同一组文件得到同样的下标。

## Y6 词法器对任意组合的健壮性

现在 `fuzz_syntax` 只拿 67 种真实存在的配置去跑任意文本。开放语言文件以后，词法器会遇到从来没有过的开关组合（例如 `heredocs: "php"` 配 `raw_strings: "swift"`，或者空的注释符、和字符串引号相同的注释符）。

- 新 fuzz target `fuzz_synlang`：前一段字节当语言文件，后一段当文本。先过解析器，再拿建出的语言去 `yb_syn_line` 每一行，检查 token 有序、不重叠、不越界，状态能 `compact` / `expand` 往返。
- 解析器拒绝明显会出问题的组合，不要指望词法器去扛：空字符串当注释符或引号、注释开头和关闭相同、`escape_char` 是字母或数字、开头前缀是空串。
- 照旧跑 `tools/fuzz.sh 60`，崩溃输入放进 `tests/fuzz/corpus/fuzz_synlang/`。fuzz 发现词法器本身的问题时，修在 `lexer.c` 里。修之后内置语言的差分测试必须仍是零差异；如果做不到（Winc 原版也有同样的行为），就改由解析器拒绝那种组合。

## 上限

| 常量 | 值 | 到上限时 |
|---|---|---|
| `YC_SYNTAX_FILES` 语言文件数 | 64 | 按文件名排序，多的不读；设置页写明“还有 N 个没有加载” |
| `YC_SYNTAX_BYTES` 单个文件 | 64 KB | 跳过，设置页标出“文件太大” |
| `YB_SYN_USER_MAX` 用户的新语言 | 64（加上内置的 67 种，远低于 255） | 同文件数（修改内置语言的不占名额） |
| 单个列表的条数 | 512 | 文件报错，不加载。关键字查找是线性的 `in_list`，每个词都要查一遍；512 条以内的开销和内置最大的那几张表同一个量级。要更多再改成排序后二分，但内置表必须保持原有顺序 |
| 单个字符串 | 64 字节（关键字 24 个字符） | 文件报错 |
| 退役集合（core、UI 各自） | 4 | 不再接新集合，记日志和计数，等旧的释放 |

计数（进指标，自测能断言）：当前集合版本、用户语言数、加载失败的文件数、退役列表长度、因退役满而推迟的次数。

## 对照项目约束

| 约束 | 这里怎么满足 |
|---|---|
| 分层 | 解析和建表在 `syntax/`（纯库，只收字节）；读文件在 `core/fs/`；UI 只拿资源 |
| 资源 | `RK_SYNTAXES` 是资源，不加请求和回复；修改类只有 `CMD_SYNTAX_NEW` |
| 不阻塞 | 读在 IO 车道，建表在 BULK 车道和 UI 的工作线程上；loop 和 UI 线程上只做换指针和作废 |
| 一切有上限 | 见上表 |
| 借来的指针 | 文档存 id；集合按引用计数退役，计数只在拥有它的线程上加减 |
| 解析外部输入 | `fuzz_synlang`；非 UTF-8、截断、超长、内嵌 NUL 都要扛住 |
| core 不发英文 | 设置页的错误原因用 `YC_T("core-syntax-…")`，字段名和文件名照原样带出 |
| 远程就绪 | 文件在 core 那一边；消息里只有字节 |
| 差分测试 | 内置集合走原来的路径，`test_syntax.c` 不变，仍然零差异 |

## 分步

| 步 | 内容 | 做完的标志 |
|---|---|---|
| 1 | Y1：CUI 追加槽位、主题的 `tokens`、`syncolor.c` 一对一 | 旧主题颜色逐像素不变（截图比对）；新主题能把 property 和 variable 设成不同的颜色；`fuzz_theme` 跑过 |
| 2 | Y3 的集合和 API；词法器拿集合参数；全部调用处改成从集合取 | 只有内置集合时行为不变：`test_syntax` 零差异，现有自测全过 |
| 3 | Y2 的解析器和 Y6 的 fuzz（先只开放“文件关联”和 `merge` 修改内置语言） | 单元测试覆盖 `+` / `-` 列表、重名报错、未知字段报错；`fuzz_synlang` 跑 60 s 无崩溃 |
| 4 | Y4、Y5：`RK_SYNTAXES`、两边换集合、设置页的“语言文件”小节 | 自测：写一个语言文件，打开的编辑器在下一次资源推送后变色；改坏文件，设置页显示原因，旧的继续用；删掉文件，文档回到原来的语言；ASan 下没有释放后使用 |
| 5 | 开放新语言（`base` 和空起步） | 自测里一种新语言的文件能被识别、着色，Markdown 代码块里写它的名字也能着色 |

实现完成后，说明写进 `docs/editor.md`（新的一节“自定义语言”），这份设计里对应的条目划掉。

## 没选的方案

- **导入 TextMate grammar**：规则是 Oniguruma 正则，要回溯、lookbehind、反向引用；`third_party/ybase/src/text/rx.c` 是不回溯的 Pike VM，这几样正好都没有。它的行状态是一个不限深度的 scope 栈，和现在 4 字节的行首状态对不上，增量高亮和“每帧按预算算到可见行”都要重做。一行的耗时没有上界，违反 UI 线程 1 ms 的预算。要支持，等于再引入一个正则引擎和一个新的高亮器，代价接近重写一遍。
- **tree-sitter**：2026-11-24 为了体积（22 MB → 3.9 MB）和纯 C 移除了，不回头。
- **语言文件写成插件里的代码**：插件不进进程（插件设计第 1 节）。词法是每一帧每一行都要跑的热路径，不能隔着一个进程。语言文件以后可以由数据型插件提供（`contributes.syntaxes`，和主题、图标走同一条 `RK_PLUGIN_ASSET`），但格式还是这里的 JSON。
- **要更准的高亮**：走插件设计第 12 节的语言插件（LSP 的 semantic tokens），叠在词法高亮上面，不在这里做。

## 待定

- 修改了内置语言的用户，设置页要不要显示“这个语言被你的文件改过”，并在文件里出错时提示回到内置的版本。倾向于要。
- 文件关联要不要也能在设置页里直接加（不写文件）。倾向于先不加：写文件就够了，设置页只负责显示结果和打开文件夹。
