# 百度翻译插件（OpenManager）

一个**解耦的** OpenManager 插件（`.omplugin`，无需修改或重新编译 APP），使用**百度翻译官方 API**
（`https://fanyi-api.baidu.com/api/trans/vip/translate`）翻译文本文件，并安装 `om-baidu`
终端命令。

- 插件 ID：`org.openmanager.baidu-translate`
- 版本：`1.1.1`（原生 Android 程序，不再依赖 Alpine / Python / curl / jq）
- 仓库：<https://github.com/Buger2008/OpenManager-BaiduTranslate>
- 发布包：<https://github.com/Buger2008/OpenManager-BaiduTranslate/releases>
- 最低 OpenManager 版本码：`259`（3.8.20+）
- 权限：`terminal.exec`、`file.read`、`network.https`、`editor.selection`
- 程序运行时：`tool.runtime: android`（Bionic 动态 ELF，由 APP 通过 `/system/bin/linker64` 直接运行）

## 功能

1. **长按文本文件 → 百度翻译**：在原文旁生成译文文件 `<原名>.<目标语言>.txt`，译文同时显示在终端。
   支持 `txt / md / srt / vtt / json / xml / html / csv / yml / properties / 代码文件` 等 40 多种扩展名。
2. **终端命令 `om-baidu`**：
   ```sh
   om-baidu 文件.txt                # 翻译文件，自动保存为 文件.zh.txt
   om-baidu -t en 说明.md           # 指定目标语言
   echo "你好，世界" | om-baidu -t en
   om-baidu -f zh -t jp 文本.txt
   om-baidu --json 文本.txt         # 以 JSON 输出
   om-baidu lang                    # 列出支持的语种代码
   om-baidu key set <APPID> <KEY>   # 写入本机配置
   om-baidu key test                # 测试当前配置
   ```
3. **编辑器选中文字 → 「在百度翻译网页打开」**：把选中文字直接带到百度翻译网页查看译文（免密钥）。

## 原生程序（1.1.0 起）

`om-baidu` 是一个用 C 写的迷你程序（约 800 KB），静态链接了 mbedTLS，自己完成 HTTPS、
URL 编码、MD5 签名、JSON 解析与转义解码，**运行时不拉起 Alpine、Python、curl 或 jq**，
由 OpenManager 的 `runtime: android` 直接以 Android 原生 ELF 运行。

- 源码：`tools/om-baidu/om_baidu.c`
- 构建：`tools/om-baidu/build_android.py`（Android NDK clang + mbedTLS 2.28.8）
- 产物：`dist/android/om-baidu-<abi>.tar.gz`（包内只有 `om-baidu` 可执行文件）
  与 `dist/android/<abi>.json`（`version` / `url` / `sha512`，供 APP 下载校验）

APP 安装该插件时会读取 manifest 里的
`tool.release = https://raw.githubusercontent.com/<owner>/<repo>/<branch>/dist/android/{abi}.json`，
按手机的 ABI 下载对应 `.tar.gz`，校验 SHA-512 后解压到应用私有目录。

## 构建原生程序

需要一台装有 Android NDK（r21+，已用 r30 测试）的电脑：

```sh
export ANDROID_NDK_HOME=/path/to/android-ndk-r30
python tools/om-baidu/build_android.py          # 编译 arm64-v8a 与 x86_64
# 或：python tools/om-baidu/build_android.py --abi arm64-v8a
```

脚本会自动在 `_toolchain/` 下查找或下载 mbedTLS 2.28.8 源码（GitHub / Gitee 镜像），
输出到 `dist/android/bin/`。若已有二进制，`python build.py` 会直接打包；缺失时会自动调用该脚本。

## 安装到手机

插件通过 GitHub 仓库分发：<https://github.com/Buger2008/OpenManager-BaiduTranslate>。

在手机上：

1. 打开 OpenManager → **Tools → Extensions & Themes**（工具 → 扩展与主题）。
2. 切到 **Repos**（仓库）标签 → **Add GitHub repo**。
3. 填 `Buger2008/OpenManager-BaiduTranslate` 或 `https://github.com/Buger2008/OpenManager-BaiduTranslate`。
4. 找到「百度翻译 · Baidu Translate」，核对权限后安装（APP 会自动下载并校验 SHA-512）。

也可以直接从 [Releases](https://github.com/Buger2008/OpenManager-BaiduTranslate/releases)
下载 `baidu-translate-1.1.1.omplugin`，用 OpenManager 打开安装。

安装后不再需要 Alpine；若之前装过 1.0.0（Linux 版），更新到 1.1.x 后 `om-baidu` 会切换到原生程序。

## 使用

- **翻译文件**：在文件列表长按任意文本文件 → 菜单里选 **百度翻译**。终端会显示进度与译文，
  并在同目录生成 `<原名>.<目标语言>.txt`。
- **终端**：Tools → Terminal 里运行 `om-baidu`（工具已加入 PATH）。
- **编辑器**：选中一段文字 → 菜单 → **在百度翻译网页打开**。

## 设置项

| 键 | 说明 | 默认值 |
| --- | --- | --- |
| `appid` | 百度翻译开放平台 APP ID | `20230101001515968`（已预填测试值） |
| `secret` | 密钥 | `4xaPms6ok7erM5n6MuuE`（已预填测试值） |
| `target_lang` | 目标语言 | `zh` |
| `source_lang` | 源语言 | `auto`（自动检测） |

> 你提供的第二个密钥 `hoN7_dcplebh5u499a674cke0` 对该 APP ID 无效（接口返回
> `54001 Invalid Sign`），插件未使用它。上方两个测试值已写入设置默认值与程序默认值，
> 安装后即可直接使用；如需换成正式账号，在设置里修改并保存，或在终端执行
> `om-baidu key set <APPID> <KEY>`。
> 注意：插件设置里的密钥以普通设置项保存，不是 APP 内置服务的加密存储，请自行保管。

## 实现要点

- **签名**：`sign = md5(appid + q + salt + secret)`（小写十六进制），`salt` 为随机数。
- **HTTPS**：mbedTLS 2.28 客户端，优先读取 Android 系统根证书（`/system/etc/security/cacerts`），
  失败时使用内置的 GlobalSign Root CA - R3 兜底；`VerifyRequired` 校验证书链。
- **分块**：单次请求 `q` 上限约 6000 字节，按行边界切成 ≤4800 字节的块依次翻译后拼接；
  超长单行按 UTF-8 字符边界切分。
- **限流**：块间等待 0.25s；遇 `54003` / `52001` / `52002` 自动重试最多 3 次（间隔 1s）。
- **错误**：失败时打印 `error_code`、`error_msg` 与中文提示，并以非零状态退出。
- **配置优先级**：命令行 `-a/-k/-f/-t` > 环境变量 `BAIDU_APPID/BAIDU_KEY` >
  配置文件（`$HOME/.config/om-baidu/config.json`，也兼容旧的 shell 配置格式）> 程序内置默认值。
- **设置项如何生效**：`runtime: android` 没有安装脚本，因此文件动作的命令模板把设置项直接作为参数传给程序：
  `om-baidu -a {setting.appid} -k {setting.secret} -f {setting.source_lang} -t {setting.target_lang} {path}`。
  终端里直接输入 `om-baidu` 时使用配置文件或内置默认值。
- **`--version`**：不依赖配置即可返回版本，供 APP 探测已安装版本。
- **旧版 Linux 脚本**：`tools/om-baidu/om-baidu.sh` 仅作参考保留，当前 manifest 不再使用它。

## 重新打包

```sh
python build.py                      # 生成 manifest、打包 dist/*.omplugin、tar.gz、release JSON、registry.json
python build.py Buger2008/OpenManager-BaiduTranslate main  # 同时填好 registry.json 与 release JSON 的下载地址
```

`build.py` 仅使用 Python 标准库，内置了对官方 schema 的校验（ID/版本/权限/动作/runner/tool/icon 等）。

## 目录结构

```
baidu-translator/
├── README.md
├── build.py                      # 生成 + 校验 + 打包
├── icon.png
├── registry.json                 # 插件仓库索引（推送到 GitHub 后即可在 APP 内添加）
├── dist/
│   ├── baidu-translate-1.1.1.omplugin
│   └── android/
│       ├── arm64-v8a.json        # release JSON（version/url/sha512）
│       ├── x86_64.json
│       ├── om-baidu-arm64-v8a.tar.gz
│       └── om-baidu-x86_64.tar.gz
├── plugins/baidu-translate/      # 仓库约定的源码位置
│   ├── manifest.json
│   └── icon.png
├── src/
│   └── manifest.json             # 生成的 manifest
└── tools/om-baidu/
    ├── om_baidu.c                # 原生程序源码（C + mbedTLS）
    ├── build_android.py          # NDK 交叉编译脚本
    └── om-baidu.sh               # 旧版 Linux 脚本（仅供参考）
_reference/                       # 调研用参考资料（APK、官方插件库等），不要提交
_toolchain/                       # 本地 NDK / mbedTLS（.gitignore 已忽略）
```

## 已知限制

- 编辑区无法直接调用带密钥的翻译（编辑区翻译只允许内置服务），因此提供网页打开。
- 大文件按块逐个请求，受 QPS 限制会有耗时。
- 仅支持文本型文件；二进制文件不会被列出。
- 需要 OpenManager 3.8.20+（`menuOnly`；`runtime: android` 自 3.8.0 起支持）。
- x86_64 二进制与 arm64-v8a 由同一份源码、同一套 NDK 编译，但仅在 arm64 真机上实测过。
