# 接入一种语言：语言文件

给 ycode 加一种语言的语法高亮（或者改内置语言的关键字、文件关联），不用改代码，也不用重新编译：在数据目录的 `syntaxes/` 文件夹里放一个 JSON 文件，保存后立刻生效。

- 设计和取舍：`docs/design/editor/custom-syntax.md`（Y1–Y6）
- 实现说明：`docs/editor.md` 的“按 token 配色、用户的语言文件”
- 解析器：`third_party/ybase/src/syntax/langfile.c`；字段的定义：`third_party/ybase/src/syntax/syntax.h` 的 `yb_language`

## 1. 快速开始

1. 打开 设置 → 编辑器 → “你的语言”，点 **新建语言**。ycode 会在 `~/.ycode/syntaxes/`（`YCODE_DATA_DIR` 改过的话就在那里）写一个带注释的示例并打开所在文件夹。
2. 改 `id`、`extensions`、`keywords` 等，保存。
3. 打开一个对应扩展名的文件，状态栏显示语言名，关键字着色。改了文件再保存，已经打开的文档立即重新着色，不用重启。
4. 文件有错时，设置页的“你的语言”下面列出每个文件的结果：加载了，或者出错的字段和原因。出错的文件不生效，其他文件照常生效。

最小的例子：

```jsonc
// ~/.ycode/syntaxes/mydsl.json
{
  "id": "mydsl",
  "name": "My DSL",
  "base": "lua",
  "extensions": ["mdsl"],
  "keywords": ["rule", "when", "then", "end"],
  "builtins": ["emit", "log"],
  "line_comments": ["--", "//"],
  "block_comments": [["/*", "*/"]]
}
```

## 2. 三种写法

| 想做的事 | 写法 | 说明 |
|---|---|---|
| 只是让某种文件按已有语言着色 | `{ "id": "html", "merge": true, "extensions": ["+", "tpl"] }` | `.tpl` 按 HTML 着色，HTML 原来的扩展名都还在 |
| 修改一种内置语言 | `{ "id": "python", "merge": true, "keywords": ["+", "struct"] }` | id 不变，所以文件内检查、大纲、转到定义这些按语言做的分析照常 |
| 写一种新语言 | `{ "id": "mydsl", "base": "lua", ... }` | 从 `base` 的全部规则起步，再用文件里写的字段覆盖；不写 `base` 就从纯文本起步 |

规则：

- **`id`** 必填，只能用 `a-z`、`0-9`、`_`、`-`，最多 32 个字节。和内置语言同名时必须写 `"merge": true`，否则报错（防止手误把内置语言整个换掉）。
- **`name`** 选填，显示在状态栏，默认等于 id。
- **`base`** 只能是内置语言的 id（见第 6 节），只用于新语言；`merge` 时不能写。新语言**不继承** base 的扩展名、文件名、名字前缀和解释器（那些还是 base 的），这四项要自己写。
- 一个文件一种语言。两个文件定义同一个 id 时，按文件名排在前面的生效，后面的报“重复”。
- 允许 `//`、`/* */` 注释和末尾逗号。**不认识的字段一律报错**，拼错了能马上看到。

## 3. 列表字段：替换、追加、删除

所有字符串列表（`extensions`、`keywords` 等）默认**整个替换**继承来的列表。第一项写成特殊值可以改为追加或删除：

```jsonc
"keywords": ["rule", "when"]          // 替换：只有这两个
"keywords": ["+", "struct", "union"]  // 追加到继承来的后面
"builtins": ["-", "print", "input"]   // 从继承来的里面去掉这两个
```

## 4. 字段参考

下面的“效果”指词法器（`third_party/ybase/src/syntax/lexer.c`）怎么用它。“着色”一栏是它产生的 token 种类，主题可以给每种单独配色（第 7 节）。不写的字段从 `base`（或纯文本）继承。

### 4.1 识别文件

| 字段 | 类型 | 效果 |
|---|---|---|
| `extensions` | 字符串列表 | 扩展名，不带点（写了前导 `.` 会去掉），加载时转小写，按小写比较。`app.log.1` 这类轮转日志另有规则 |
| `file_names` | 字符串列表 | 整个文件名完全相同，例如 `"Justfile"` |
| `name_prefixes` | 字符串列表 | 文件名以它开头，例如 `"Dockerfile."` 匹配 `Dockerfile.dev` |
| `interpreters` | 字符串列表 | 第一行 `#!` 的解释器（`#!/usr/bin/env python3` 里的 `python`，末尾的数字和点会去掉）。文件名认不出时才看 |

**查找顺序**：先查文件名，再查名字前缀，最后查扩展名；每一步都**先查你的语言**（新的和改过的，按文件名顺序），再查内置的。所以你的语言可以抢走内置语言的扩展名。

**Markdown 代码块**：```` ```mydsl ```` 先按 id 或 `name` 找（不分大小写），再查几个别名（`golang`、`pwsh`……），最后当成扩展名 `x.mydsl` 找。

### 4.2 名字和关键字

| 字段 | 类型 | 效果 | 着色 |
|---|---|---|---|
| `keywords` | 词列表 | 关键字 | keyword |
| `builtins` | 词列表 | 内置的名字（类型、常量、常用函数） | builtin |
| `ignore_case` | 布尔 | 关键字不分大小写（SQL）；加载时把列表转小写 | |
| `capitalized_types` | 布尔 | 大写字母开头、并且含小写字母的词当类型（`String`，不含 `MAX`） | type |
| `macros` | 布尔 | `name!(`、`name![`、`name!{` 当函数调用（Rust 的宏） | function |
| `decorators` | 布尔 | `@name` 当装饰器 | decorator |
| `colon_symbols` | 布尔 | `:name` 当符号（Ruby、Elixir） | variable |
| `backslash_commands` | 布尔 | `\command` 当命令（LaTeX） | keyword |
| `code_tokens` | 布尔 | 认数字、`name(` 当函数调用等代码里的通用 token。纯文本起步时是关的；写代码语言一般要打开 | number、function |

**词的限制**：`keywords` 和 `builtins` 里的每一项必须是 ASCII、没有空白、最多 24 个字符（词法器只按这样的词查表）。不符合的直接报错，不会悄悄不生效。每个列表最多 512 项。

下面三项不影响着色，只影响**名字的边界**（双击选词、转到定义、查找用法、块内重命名）：

| 字段 | 类型 | 效果 |
|---|---|---|
| `name_chars` | 字符集 | 名字里除字母、数字、`_` 以外还能有的字符，例如 Lisp 和 CSS 的 `"-"` |
| `name_sigils` | 字符集 | 名字前面属于名字的符号，例如 PHP 的 `"$"`、Perl 的 `"$@%"` |
| `name_suffixes` | 字符集 | 名字后面属于名字的一个符号，例如 Ruby 的 `"?!"` |

### 4.3 注释

| 字段 | 类型 | 效果 |
|---|---|---|
| `line_comments` | 分隔符列表 | 行注释的开头，到行尾都是注释，例如 `["//", "#"]` |
| `comment_needs_space` | 布尔 | 行注释只在行首或空白后面才算（shell 的 `a#b` 不是注释） |
| `line_start_comments` | 布尔 | 行注释只在一行的开头（可以有缩进）才算（INI 的 `;`） |
| `block_comments` | `[[开头, 结尾], ...]` | 块注释，可以跨行；最多 8 对 |
| `nested_comments` | 布尔 | 块注释可以嵌套（Haskell 的 `{- {- -} -}`、Rust 的 `/* /* */ */`） |
| `long_brackets` | 字符串或 null | Lua 式长括号：值是注释前缀（Lua 是 `"--"`）。`[[...]]`、`[==[...]==]` 是字符串，前缀加长括号（`--[[ ]]`）是块注释 |

着色：comment。

### 4.4 字符串

纯文本起步时只有转义字符 `\`，**三种引号的字符串都是关的**，需要自己打开。

| 字段 | 类型 | 效果 |
|---|---|---|
| `double_quote_string` | 布尔 | `"..."` |
| `single_quote_string` | 布尔 | `'...'` |
| `backtick_string` | 布尔 | `` `...` `` |
| `triple_quotes` | 布尔 | `"""..."""` 和 `'''...'''`，可以跨行（Python） |
| `multiline_strings` | 布尔 | 普通的 `"..."`、`'...'` 可以跨行（不打开时行尾就结束） |
| `escape_char` | 一个字符或 null | 转义字符，只能是 ASCII 标点，默认 `"\\"`；null 表示没有 |
| `single_quote_escapes` | 布尔 | `'...'` 里也处理转义（shell 是关的） |
| `backtick_escapes` | 布尔 | `` `...` `` 里处理转义 |
| `doubled_quotes` | 布尔 | 连写两个引号表示引号本身（SQL 的 `'it''s'`） |
| `code_escapes` | 布尔 | 字符串外面，转义字符也吃掉后一个字符（shell 的 `\$`） |
| `apostrophes` | 布尔 | 字母或 `_` 后面的 `'` 不是字符串开头（Rust 的生命周期 `'a` 前面是 `&`，英文的 `don't`） |
| `prose_quotes` | 布尔 | 词后面的引号不是字符串开头（偏散文的格式） |
| `raw_prefixes` | 分隔符列表 | 字符串前面出现这些前缀时不处理转义，例如 Python 的 `["r", "R", "rb"]` |
| `raw_strings` | `"none"`、`"rust"`、`"cpp"`、`"swift"` | 原始字符串的写法：Rust 的 `r#"..."#`、C++ 的 `R"tag(...)tag"`、Swift 的 `#"..."#` |
| `block_strings` | `[{ "open", "close", "interpolate" }, ...]` | 自定义的块字符串，可以跨行，例如 C# 的 `{"open": "@\"", "close": "\"", "interpolate": false}`；最多 15 个 |
| `line_string` | 字符串或 null | 以它开头直到行尾都是字符串（Zig 的 `\\`） |
| `regex_literals` | 布尔 | 运算符或 `return`、`if` 这类关键字后面的 `/.../` 是正则字面量 |
| `quoted_identifiers` | 布尔 | `` `name` `` 和 `"name"` 是带引号的标识符，不是字符串（SQL） |
| `quoted_keys` | 布尔 | 后面跟冒号的 `"key":` 当键（JSON） |
| `heredocs` | `"none"`、`"shell"`、`"compact"`、`"php"` | here 文档：shell 的 `<<EOF` / `<<-EOF`，Ruby 和 Perl 风格的 `<<~EOF` / `<<-EOF`，PHP 的 `<<<EOF` |

着色：字符串是 string，转义是 escape，`quoted_identifiers` 和 `quoted_keys` 是 property。

### 4.5 插值和变量

| 字段 | 类型 | 效果 |
|---|---|---|
| `interpolation` | 对象或 null | 字符串里的插值，里面按代码着色。`{"open": "${", "close": "}"}`；`open` 最多 8 字节，`close` 是一个 ASCII 标点 |
| `interpolation.prefixes` | 列表 | 只有带这些前缀的字符串才插值（Python 的 `["f", "F"]`）；不写或空：所有不是原始字符串的都插值 |
| `interpolation.single_quotes` | 布尔 | 单引号字符串也插值 |
| `template_interpolation` | 布尔 | 反引号字符串里的 `${...}`（JavaScript 模板字符串） |
| `variables` | 见下 | 变量的写法 |

`variables` 的取值：

| 值 | 认什么 | 例子 |
|---|---|---|
| `"none"` | 不认 | |
| `"shell"` | `$name`、`${...}`、`$1`、`$@` 等 | shell |
| `"make"` | `$(name)`、`${name}`、`$@`、`$<`；`$(func args)` 当函数 | Makefile |
| `"dollar"` | `$name`、`${...}` | Perl、PowerShell |
| `"in_strings"` | 只在字符串里的 `$name` | |
| `"ruby"` | `@name`、`@@name`、`$name`、`$1` | Ruby |
| `"batch"` | `%name%`、`!name!`、`%1`、`%~dp0` | Windows 批处理 |

着色：variable。

### 4.6 按行的结构

| 字段 | 类型 | 效果 | 着色 |
|---|---|---|---|
| `section_headers` | 布尔 | 行首的 `[section]`（INI、TOML） | heading |
| `key_separators` | 字符集 | 行首的 `键<分隔符>`，键当属性（YAML 的 `":"`，INI 的 `"=:"`） | property |
| `hash_lines` | 布尔 | 行首的 `#include`、`#define` 这类预处理行 | decorator |
| `hash_attributes` | 布尔 | `#[...]`、`#![...]` 属性（Rust） | decorator |
| `diff_lines` | 布尔 | 整行按 diff 着色（`+`、`-`、`@@`、文件头） | inserted、deleted、function、keyword、comment |
| `log_lines` | 布尔 | 整行按日志着色：时间、级别（`WARN` 是 warning，`ERROR` 是 deleted，`NOTICE` 是 inserted）、URL、引号里的文字 | decorator、keyword、warning、deleted、inserted、link、string |

### 4.7 编辑

| 字段 | 类型 | 效果 |
|---|---|---|
| `indent_unit` | 字符串或 null | 编辑器缩进一级插入什么，只能是空格或 Tab，例如 `"  "`、`"\t"`；null 是 4 个空格 |
| `surround`、`indent_after`、`tag_indent` | | 能写、会检查格式，但 ycode 现在不读（从 Winc 带过来的字段），写了也没有效果 |

### 4.8 只能继承的字段

`markdown`、`markup`、`script_tags`、`stylesheet`、`block_scalars`、`percent_literals` 牵涉嵌入的语言（Markdown 代码块、HTML 里的 `<script>` / `<style>`、YAML 的块标量），文件里写了会报“只能从起步的语言继承”。要这些行为就用对应的 `base`：类 HTML 用 `"html"` 或 `"xml"`，类 Markdown 用 `"markdown"`，类 YAML 用 `"yaml"`。

## 5. 字段的值

| 类型 | 写法 | 限制 |
|---|---|---|
| 布尔 | `true` / `false` | |
| 词列表 | `["if", "else"]` | 见 4.2 |
| 字符串列表、分隔符列表 | `["//", "#"]` | 不能为空串，最多 64 字节；分隔符不能含空白；最多 512 项 |
| 字符集 | 一个字符串，每个字符算一项：`"$@"` | 最多 32 个字符 |
| 一个字符 | `"\\"` | 只能是 ASCII 标点 |
| 字符串或 null | `"--"` / `null` | 不能为空串，最多 16 字节 |

**会被直接拒绝的组合**（不让词法器碰到）：空的注释符或引号、开头为空的前缀、字母或数字做转义字符、带空格的关键字、缺 `open` 或 `close` 的插值和块字符串。

## 6. 选 `base`

从最像的内置语言起步，只改不同的地方，比从纯文本写起省事得多，也不容易漏开关。内置语言的 id：

```
python rust typescript javascript arkts wxs go c cpp objective-c objective-cpp java kotlin swift scala
groovy csharp php ruby lua perl r dart zig haskell elixir erlang julia clojure ocaml fsharp shell fish
powershell batch dockerfile makefile cmake hcl protobuf graphql nix toml yaml ini properties dotenv
ignore json html xml svg vue svelte wxml css scss sass less wxss sql markdown latex diff log csv tsv text
```

想知道某种内置语言打开了哪些开关，看 `third_party/ybase/src/syntax/lang_table.c` 里它的那一段（字段名和 JSON 里的相同）。

几个常见的起步：

| 你的语言像 | base | 通常还要写 |
|---|---|---|
| C 系（花括号、`//`、`/* */`） | `c` 或 `java` | `keywords`、`builtins` |
| 脚本，`#` 注释 | `python`、`ruby` 或 `shell` | `keywords`，按需 `variables` |
| `--` 注释 | `lua` 或 `sql` | `keywords`、`line_comments` |
| 配置文件 | `ini`、`toml` 或 `yaml` | `key_separators`、`line_comments` |
| 标记 | `xml` 或 `html` | 一般只要扩展名 |

## 7. 配色

语言文件只决定一段文字是哪种 token，颜色由主题决定。主题文件（数据目录的 `themes/*.json`）可以给每种 token 单独配色：

```jsonc
{ "id": "my-night", "base": "night", "dark": true,
  "tokens": { "variable": "#E0AF68", "tag": "#F7768E", "heading": "#7AA2F7" } }
```

token 的名字：`text keyword builtin type string escape number comment function decorator property variable tag attribute heading emphasis strong link inserted deleted warning`。没写的沿用主题 `syntax` 里的 9 种颜色（例如 `variable`、`attribute` 和 `property` 同色）。

## 8. 完整例子

一种用 `#` 注释、`$name` 变量、`"${...}"` 插值、`[section]` 分段的配置脚本语言，从纯文本写起：

```jsonc
{
  "id": "acme-conf",
  "name": "Acme Config",
  "extensions": ["acme"],
  "file_names": ["Acmefile"],
  "keywords": ["include", "if", "else", "end", "set"],
  "builtins": ["true", "false", "null", "env"],
  "code_tokens": true,
  "line_comments": ["#"],
  "comment_needs_space": true,
  "double_quote_string": true,
  "single_quote_string": true,
  "single_quote_escapes": false,
  "interpolation": { "open": "${", "close": "}" },
  "variables": "dollar",
  "section_headers": true,
  "key_separators": "=",
  "indent_unit": "  "
}
```

改一种内置语言：给 Go 加关键字、让 `.tmpl` 按 Go 着色、去掉一个内置名：

```jsonc
{ "id": "go", "merge": true,
  "extensions": ["+", "tmpl"],
  "keywords": ["+", "iota"],
  "builtins": ["-", "print"] }
```

## 9. 上限

| 项 | 上限 | 超过时 |
|---|---|---|
| 语言文件 | 64 个（按文件名排序） | 多的不读，设置页写“还有 N 个没有加载” |
| 单个文件 | 64 KB | 这个文件报“文件超过 64 KB” |
| 新语言 | 64 种（修改内置语言不占） | 报“语言太多了” |
| 一个列表 | 512 项 | 报“条目太多” |
| 块注释 / 块字符串 | 8 对 / 15 个 | 报“条目太多” |

## 10. 排查

| 现象 | 原因 |
|---|---|
| 设置页显示“不认识的字段” | 字段名拼错，或者用了不存在的字段（对照第 4 节） |
| 加载了但文件没着色 | 扩展名没写或被别的语言先占了（你的语言之间按文件名顺序）；新语言不继承 base 的扩展名 |
| 关键字没着色 | 关键字含空格或超过 24 个字符（会报错）；或者 `ignore_case` 的语言里文件写的是大写（加载时会转小写，不影响） |
| 字符串没着色 | 纯文本起步时三种引号都是关的，打开 `double_quote_string` 等 |
| 数字、函数调用没着色 | 打开 `code_tokens` |
| 和内置语言同名报错 | 加 `"merge": true`，或者换一个 id |
| 想要 HTML 那样的 `<script>` 内嵌着色 | 只能用 `base: "html"` 继承（4.8） |

## 11. 给 ycode 开发者

- 解析在 `third_party/ybase/src/syntax/langfile.c`，纯函数：字节进、语言集出（`yb_syn_set_build`），core 和 UI 各建一份。加字段时：`yb_language` 加成员 → `langfile.c` 的 `FIELDS` 表加一行（新的组合可能让词法器出问题的，先放进 `F_LOCKED`）→ `tests/fuzz/fuzz_synlang.c` 的拼装表加上它 → 跑 `tools/fuzz.sh 60 fuzz_synlang` → 更新本文第 4 节。
- 错误码是 `YC_SYNF_*`（`syntax.h`），文案在 `src/ui/lang/locales/*/settings.ftl` 的 `syntax-*`，由 UI 翻译；core 不发英文。
- 内置语言来自 Winc（`lang_table.c` 由 `tools/winc-syntax-langs.py` 生成，不手改，要和 Winc 零差异），新语言不进内置表，一律走语言文件。以后插件系统的数据型插件也会提供同样格式的语言文件（`contributes.syntaxes`）。
