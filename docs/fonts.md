# 系统字体

从 CLAUDE.md 拆出（2026-11-30）的实现说明，不是规则；规则在根目录的 CLAUDE.md。文中的“上表”“架构约定”指 structure.md 和 core.md。改了这里描述的东西就同步更新这里。

## 系统字体

- 系统字体（`ui/look/fonts.c`），做法和成熟 GUI 一样：逐字符动态回退。CUI 内置字体只有拉丁字母。
  - **启动时**装一个中文字体，作为所有文字角色的 fallback：常规字重给 Body 和 Mono，中等字重给 Medium 和 Display。按系统语言选简体、繁体或香港字形。候选：macOS 是 PingFang → Hiragino Sans GB → STHeiti；Windows 是微软雅黑/正黑 → 宋体/细明体；Linux 用 `fc-match -s` 的排序，没有 fontconfig 时找 Noto Sans CJK 和文泉驿。`YCODE_CJK_FONT` / `YCODE_CJK_FACE` 可以手动指定。
  - **其他文字按字符加载**：CUI 用 `cui_missing_glyphs` 报告缺字，`ui_fonts_frame` 在每帧构建之前问系统哪个字体有这个字并加载。macOS 先用 `CTFontCreateForString`，再查 cascade list；Windows 用按文字排好的自带字体表（DirectWrite 的头文件只有 C++ 版）；Linux 用 `fc-match -s :charset=<cp>`。最后都用 `ui/look/fontface.c` 读 cmap 确认真有这个字。CUI 找字时会试所有已加载字体，所以这些字体不用挂 fallback；它们只有常规字重。
  - 限制：最多 32 个 face；每帧最多查 32 个字、30 ms，查不完的下一帧继续。第一次遇到新文字的那一帧会慢 10–20 ms（ASan 调试构建）。
  - 字体文件用 mmap 映射，不读进内存，系统字体集有 20–80 MB。
  - **编辑器和终端的字体可选**（2026-11-29，设置里编辑器、终端两页的“字体”，`editor.fontFamily` / `terminal.fontFamily`）：从本机安装的字体里搜索选中，不输入文件路径。列表是 `look/fontlist.c` 在窗口自己的线程里扫系统和用户的字体文件夹（macOS `/System/Library/Fonts`、`/Library/Fonts`、`~/Library/Fonts`；Windows `%WINDIR%\Fonts` 和用户的；Linux `/usr/share/fonts` 等），用 `fontface.c` 的 `yc_font_face_info` 读每个 face 的家族名（name 16，否则 1，英文优先）、粗细、斜体、是否等宽（post 表的标记，或 i / M / 0 一样宽），每个家族留最接近常规正体的 face；三个平台同一套，所以列出的都是 CUI 画得了的。菜单（`settingsview.c` 的 `font_menu`）：搜索框、默认、等宽字体、其他字体，只构建看得见的行；扫描过一分钟后再打开会重扫。设置里存着上次找到的文件和 face，启动时直接加载并核对家族名，不对就等扫描结果按名字重新找到并更新路径；找不到时显示“（未安装）”，用默认。编辑器的字体换掉代码角色（编辑器、diff、代码块都用它），终端的是单独的字体（`ui_term_face`，默认跟编辑器），都挂上中文 fallback。CUI 不卸载字体，所以一次运行最多加载 `FONTS_MAX_CHOSEN`（8）个选过的字体，再多显示“（重启后生效）”。自测 FONTS（两次运行：选、搜、恢复默认；重启后还在）。
  - `ui/look/fontface.c` 按 PostScript 名在 `.ttc` 里找 face，跳过 stb_truetype 画不了的格式：CFF2、彩色位图（sbix、CBDT），以及**苹果私有的 `hvgl` 轮廓：macOS 的 PingFang UI 字体集（CoreText 常常返回它）就是这种格式**，只有可下载的 `PingFang.ttc`（CFF）能用，没有它时退到 Hiragino Sans GB。
  - CUI 默认不做文字整形：希伯来文、阿拉伯文从左往右排，泰文、天城文等的组合符号不定位（会画成带虚线圈的占位符）。CUI 有实验性的 `CUI_TEXT_SHAPING`，只支持静态的 RTL 行。
