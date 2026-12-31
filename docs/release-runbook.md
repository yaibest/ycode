# 发版操作手册（给 agent）

用户说“发版”“发 0.3.0”“发个预览版”时照这里一步步做。每一步做到它的**完成条件**才往下走。发版的机制和设计（版本号、签名、应用内更新、清单格式）在 `docs/releasing.md`，这里只写操作。

一个版本一旦 tag 推上去，CI 会**自动发布**给所有人（Release、官网下载页、已装用户的更新检查）。所以推送 tag 之前的每一步都是闸门。

## 1. 定版本号

```sh
git describe --tags --abbrev=0          # 上一个版本
git log --oneline $(git describe --tags --abbrev=0)..HEAD   # 之后的提交
```

- 只有修复：补丁版（0.2.0 → 0.2.1）。有新功能：0.x 期间升中间位（0.2.x → 0.3.0）。
- 预览版：`X.Y.Z-beta.N`，X.Y.Z 是它要成为的正式版，N 从 1 开始递增。
- 用户给了版本号就用用户的。

**完成条件**：版本号用户认可（没给就提出一个并说明理由，等用户点头）。

## 2. 写更新日志

正式版写两个文件 `changelog/X.Y.Z.en.md`、`changelog/X.Y.Z.zh.md`；预览版沿用它对应正式版的这两个文件（没有就新建），保持 `released: false`。格式见 `changelog/README.md`，照 `changelog/0.2.0.*.md` 的样子：

```markdown
---
version: "0.3.0"
date: 2026-12-20
released: false
---
一句话概括这一版。

## 分组标题
- 一条改动
```

- 内容来自第 1 步的提交，写给**用户**看：新功能、变好的地方、修掉的问题。按用户看得到的领域分组（Agent、会话、窗口、编辑器、更新、平台……），每条说用户得到了什么。
- **第一段**会原样成为应用里更新对话框的说明（`update.json` 的 `summary`，400 字以内），写成一句完整的话。
- 中英两份内容一一对应；产品名写 YCode。
- 按路径提交并推送：`git add changelog/X.Y.Z.en.md changelog/X.Y.Z.zh.md`，提交信息 `Changelog X.Y.Z`。

**完成条件**：两份日志已推送到 origin，用户看过内容（贴给用户确认）。

## 3. 确认可以发

```sh
git status --short        # 必须为空
git rev-parse --abbrev-ref HEAD   # master，或修复分支 release/X.Y
git fetch -q && git status -sb | head -1   # 和 origin 一致
```

工作区不干净时，先看是谁的改动：这个仓库同时有别的会话在改。是自己的就提交；是别人的就停下来问用户。

**完成条件**：工作区干净、分支对、和 origin 一致，并且用户明确说了“发”（推送就是公开发布）。

还要看三样（后两样是 2026-12-23 加的：0.10.0 发版前三个都坏着，推了 tag 就会发版失败）：

- **共享库都在自己的版本上**：`tools/check-lib-tags.sh && tools/sub.sh check`（`tools/release.sh` 一开始也查，不过就停）。没有 tag 的，把它打出来的命令给用户看过再执行：打 tag 和推送是公开的。头文件里的版本已经有 tag、但不是钉的这个提交时，先在库里升版本号、写 CHANGELOG、提交，再打 tag。
- **master 最新提交的 CI 是绿的**：`gh run list -R yaibest/ycode -L 4`。红的先看原因，不当成“一直这样”。
- **动过 submodule 或构建脚本时，先在本机打一遍 Windows 和 Linux 的包**：`tools/package-windows.sh`、`tools/package-linux.sh --arch arm64`（真机上的 MSVC 构建和 `check-cross.sh` 查不出 MinGW 的头文件差别）。

别的会话在主目录里有没提交的改动时，不等也不碰：在一份干净的克隆里发（`git clone ycode ycode-release`，把 origin 改成 GitHub，`git submodule update --init`），发完删掉。机器忙（`uptime` 的负载几十以上）时用 `JOBS=4`；失败的项按组号单独重跑（组号是 `tests/run.sh` 里 `#@ group` 后面的数，不是 `tmp/logs/fail-gNNN` 的数），反复失败的要查清，不能算偶发。

## 4. 跑发版脚本

```sh
echo y | tools/release.sh X.Y.Z > tmp/release-X.Y.Z.log 2>&1; echo rc=$?; tail -40 tmp/release-X.Y.Z.log
```

放后台跑（`run_in_background`，超时给 3600000）：全量自测约 10 分钟。`echo y` 回答脚本最后的“推送吗”。脚本依次：检查版本和日志 → Debug+ASan 构建、单测、分层检查、许可证、fuzz 种子 → 全量 `tests/run.sh` → 改版本号、日志标成已发布 → 提交 “Release X.Y.Z”、打 tag → 推送。

- 预览版可以加 `--quick`（不跑全量自测）；正式版始终跑全量。
- 应用内更新的端到端不在全量里：改过更新的代码（`core/update/`、`os/selfupdate_*`）时，先 `YCODE_PACKAGE_SELFTEST=1 tools/package-macos.sh` 打一个这次代码、带自测的包（`build-release-test/`；给人用的包 2026-12-23 起不带自测），再跑 `tools/test-update.sh`。它用 Developer ID 重签名，`codesign` 可能停下来等钥匙串的授权，要有人在场；几分钟还没结束就去看有没有弹窗。
- 失败时脚本在推送之前就停了，什么都没公开：读日志里的 `FAIL` 行，`docs/testing.md` 有已知的失败。修好、提交、推送后从第 3 步重来；修不了就把失败原样报告给用户。

**完成条件**：日志最后是 `release: pushed`，`rc=0`。

## 5. 看 CI 发布

```sh
id=$(gh run list -R yaibest/ycode -w release -L1 --json databaseId --jq '.[0].databaseId')
gh run watch $id -R yaibest/ycode --exit-status > /dev/null; echo rc=$?
gh run view $id -R yaibest/ycode --json jobs --jq '.jobs[]|"\(.name): \(.conclusion)"'
```

同样放后台，约 10–15 分钟。六个 job（check、macos、windows、两个 linux、release）都要 success。失败时 `gh run view $id --log-failed` 看原因，再查本文末尾的“出过的问题”。

**完成条件**：六个 job 全部 success。

## 6. 验证发布结果

逐项核对，每一项都要过：

```sh
D=$(mktemp -d) && cd $D && gh release download vX.Y.Z -R yaibest/ycode
P=$(grep -o 'RW[A-Za-z0-9+/]*' /Volumes/WorkSpace/Projects/Idea/ycode/src/core/update/manifest.h)   # YC_UPD_PUBKEY
minisign -Vq -P $P -m update.json && minisign -Vq -P $P -m SHA256SUMS && shasum -a 256 -c SHA256SUMS
gh release view vX.Y.Z -R yaibest/ycode --json isDraft,isPrerelease,assets --jq '{isDraft,isPrerelease,assets:[.assets[].name]}'
curl -s https://code.yai.best/update/stable.json | head -c 120      # 预览版看 preview.json
curl -s https://code.yai.best/download/ | grep -c "X.Y.Z"
```

- 两个签名都 verified，所有文件 `OK`。
- 文件正好是这 18 个：`SHA256SUMS`、`SHA256SUMS.minisig`、`update.json`、`update.json.minisig`，macOS 的 `.dmg` 和 `.zip`，Windows 的 `-setup.exe` 和 `.zip`，Linux x64 和 arm64 各一个 `.deb`、`.rpm`、`.tar.gz`，Android 的 `ycode-X.Y.Z-android.apk`（上传密钥签的，2026-12-18 起；密钥在 secrets `ANDROID_*`，本机备份见 `docs/releasing.md` 的“签名”），以及 `ycoded-linux-x64.xz`、`ycoded-linux-arm64.xz`、`ycoded-macos-arm64.xz`（远程的 SSH 主机用的无界面 core，xz -9e 压过，每个 2–3 MB：安装包不带它们，窗口连到没有这个构建的主机时从这个 Release 下载、按签名的 `SHA256SUMS` 核对后经 ssh 传上去，`docs/remote.md` 的“主机的构建”；也可以 `xz -d` 后手动装。所以这三个文件缺了，SSH 连新主机就会失败）。多出别的文件（比如裸的 `ycode`、`ycode_unit`）就是打包规则漏了。Linux 的 `.deb`、`.rpm`、`.tar.gz` 里 `ycoded` 和 `ycode` 装在一起。
- `isDraft` 是 false；正式版 `isPrerelease` false，预览版 true。
- 官网的清单和下载页在发布后几分钟内换成新版本。没换就手动触发：`gh workflow run publish.yml -R yaibest/ycode`，仍不行再 `gh workflow run site.yml -R yaibest/ycode-site`。

**完成条件**：以上每一项都核对过并且对。

## 7. 汇报

告诉用户：版本号、Release 链接、跑了哪些测试（全量多少项通过）、CI 结果、第 6 步每项核对的结论、有没有手动补过的步骤。

## 撤回一个版本

发出去的版本有严重问题时，经用户同意后：

```sh
echo y | tools/release.sh --pull X.Y.Z
```

它把 Release 改回草稿并让官网重建，两个清单回到上一个版本；已经装上的人保持原样。然后照常发修复版（补丁版号 +1）。已经发布的 tag 保持原样，修复一律用新版本号。

## 修复旧版本

master 已经有了下一版的未完成功能时，从 tag 拉分支 `release/X.Y`，cherry-pick 修复，在这个分支上从第 1 步走一遍（版本号 X.Y.Z+1）。

## 规矩

- 每次推送 tag 前都要有用户这一次明确的“发”。
- 签名只在 CI 里做；私钥和口令只在 GitHub secrets 里，不读、不打印、不写进文件。
- 测试只用 mock agent（`tests/run.sh`、`tools/test-update.sh` 已经这样配好）；自己临时起应用时数据目录放临时目录，带 `agents.json` 只列 mock agent，`YCODE_AGENT=mock`。
- 只提交自己改的文件，按路径 `git add`。

## 出过的问题

| 现象 | 原因和处理 |
|---|---|
| 发布后官网没更新，`publish` 或 `release` 的 “Tell the website” 报 `invalid header field value for "Authorization"` | `SITE_DISPATCH_TOKEN` 里粘进了多余的字符。请用户重设：`gh secret set SITE_DISPATCH_TOKEN -R yaibest/ycode`（对 `yaibest/ycode-site` 有 Contents 读写权限的 `github_pat_…`）。临时：`gh workflow run site.yml -R yaibest/ycode-site` |
| Release 里多了裸的 `ycode`、`ycode_unit` | 上传的文件匹配规则太宽（2026-12-10 已在 `release.yml` 改成只传安装包）。还没公开时：删掉草稿和 tag，在修好的提交上重打同一个 tag；已经公开就发补丁版 |
| macOS job 没跑任何步骤就 cancelled | 先看原因：`gh api repos/yaibest/ycode/check-runs/<job id>/annotations --jq '.[].message'`。两种情况：<br>· “not acquired by Runner… capacity constraints”（排队约 15 分钟后取消，2026-12-15 的 0.6.0 连续 3 次）：GitHub 的 macOS arm64 runner 一时没有容量。不改代码、不动 tag，隔 30 分钟左右 `gh run rerun <run id> -R yaibest/ycode --failed`，直到拿到机器（那次隔了几个小时）。<br>· 镜像下线（2026-12 的 `macos-14`）：在 `ci.yml` 和 `release.yml` 里换成当前支持的 `macos-N`<br>· 0.7.0（2026-12-16）的 `macos-15` 一分钟多还没分到机器：还没发布，就取消这次运行，换成 `macos-26`（2026-02 起正式可用），删掉 tag 在新提交上重打 |
| Linux 的 job 在打包前停下，日志里没有 `FAIL` 行 | `tools/package-linux.sh` 先跑单测，失败的输出没打印出来。在本地 Docker 里复现：`docker run --rm --platform linux/arm64 -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$PWD:/src" -w /src ycode-linux-build:arm64 sh -c 'cmake -S . -B build-linux-arm64 -DCMAKE_BUILD_TYPE=Release >/dev/null && cmake --build build-linux-arm64 -j8 --target ycode_unit && build-linux-arm64/ycode_unit \| grep FAIL'`（镜像先 `docker build --platform linux/arm64 -t ycode-linux-build:arm64 packaging/linux`）。修好后，tag 还没公开就照“Release 里多了裸的”那一行，删掉 tag 在修好的提交上重打 |
| “Signatures” 步骤失败或应用说签名不对 | 钥匙必须是 Ed25519（公钥 `RW` 开头，`minisign -G -E` 生成）；minisign 2.0 默认的 SLH-DSA（`U0x` 开头）程序不认 |
| Windows job 编译失败，提示 ConPTY 的类型未定义 | Ubuntu 的 MinGW 头文件旧；`third_party/ybase/src/os/pty_win.c` 已自己补声明，新出现的同类缺失照样补 |
| `android` job 报 `Dependency verification failed`（2026-12-18） | `apps/android/gradle/verification-metadata.xml` 缺了 GitHub 的空缓存、Linux 机器才会取的文件（父 POM / BOM 的 `.module`，`aapt2-…-linux.jar`）。本机复现：`GRADLE_USER_HOME` 指向一个空目录再构建；`--write-verification-metadata` 记不下的，从那次下载的缓存里算 sha256、对过仓库公布的 `.sha1` 后手动加。也会因为手机的 `strings.json` 没重新生成而在 `android.yml` 失败：`python3 -I tools/gen-mobile-strings.py` |
