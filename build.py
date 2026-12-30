#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Build the Baidu Translate .omplugin for OpenManager, and validate it against the
official schema rules (mirrors OmPackageSecurity / OmManifest in the app).

    python build.py [owner/repo] [branch]

Outputs:
    src/manifest.json
    plugins/baidu-translate/{manifest.json,icon.png}
    dist/baidu-translate-1.1.0.omplugin
    dist/android/om-baidu-<abi>.tar.gz
    dist/android/<abi>.json
    registry.json

The plugin uses `tool.runtime: android`: a native Bionic binary (C + mbedTLS,
no Alpine, no Python, no curl/jq). Binaries are built by
tools/om-baidu/build_android.py (Android NDK); if they are missing, build.py
runs it automatically.
"""
import hashlib
import json
import pathlib
import re
import subprocess
import sys
import tarfile
import zipfile

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except Exception:
        pass

ROOT = pathlib.Path(__file__).resolve().parent
SRC = ROOT / "src"
DIST = ROOT / "dist"
ANDROID_DIST = DIST / "android"
ANDROID_BIN = ANDROID_DIST / "bin"
PLUGIN_DIR = ROOT / "plugins" / "baidu-translate"

SLUG = "baidu-translate"
ID = "org.openmanager.baidu-translate"
VERSION = "1.1.1"
MIN_VERSION_CODE = 259
APPID = "20230101001515968"
SECRET = "4xaPms6ok7erM5n6MuuE"
ABIS = ["arm64-v8a", "x86_64"]

# ---- language options (Baidu language codes) --------------------------------
# (value, english label, chinese label)
LANGS = [
    ("zh", "Chinese (Simplified)", "简体中文"),
    ("cht", "Chinese (Traditional)", "繁体中文"),
    ("en", "English", "英语"),
    ("jp", "Japanese", "日语"),
    ("kor", "Korean", "韩语"),
    ("fra", "French", "法语"),
    ("de", "German", "德语"),
    ("spa", "Spanish", "西班牙语"),
    ("ru", "Russian", "俄语"),
    ("pt", "Portuguese", "葡萄牙语"),
    ("it", "Italian", "意大利语"),
    ("vie", "Vietnamese", "越南语"),
    ("th", "Thai", "泰语"),
    ("ara", "Arabic", "阿拉伯语"),
]

TEXT_EXTS = [
    "txt", "md", "markdown", "srt", "vtt", "ass", "json", "xml", "html", "htm",
    "csv", "tsv", "log", "ini", "conf", "cfg", "yml", "yaml", "properties",
    "strings", "po", "pot", "ts", "js", "jsx", "kt", "java", "py", "sh", "c",
    "cpp", "h", "hpp", "css", "sql", "php", "rb", "go", "rs", "vue", "tex",
]


def build_manifest(raw: str) -> dict:
    def option_map(key):
        out_en, out_zh = {}, {}
        for value, en, zh in LANGS:
            out_en[f"option.{key}.{value}"] = en
            out_zh[f"option.{key}.{value}"] = zh
        return out_en, out_zh

    target_en, target_zh = option_map("target_lang")
    source_en, source_zh = option_map("source_lang")
    source_en["option.source_lang.auto"] = "Auto detect"
    source_zh["option.source_lang.auto"] = "自动检测"

    translations = {
        "en": {
            "description": (
                "Translates any text file with the official Baidu Translate API. "
                "Long-press a text, subtitle, Markdown or code file and choose "
                "'Baidu Translate': it saves a copy in the target language next to it. "
                "It installs a native om-baidu program (no Alpine, no Python), so you can "
                "run `om-baidu file.txt` or `echo text | om-baidu` in the terminal. "
                "You can also open the selected text in Baidu's web translator from the editor."
            ),
            "setting.appid": "APP ID",
            "setting.appid.description": "Your Baidu Translate app id (fanyi-api.baidu.com).",
            "setting.secret": "Secret key",
            "setting.secret.description": "Your Baidu Translate secret key.",
            "setting.target_lang": "Target language",
            "setting.target_lang.description": "The language files are translated into.",
            "setting.source_lang": "Source language",
            "setting.source_lang.description": "The language of your files. Auto detect works for most.",
            "action.translate": "Baidu Translate",
            "action.web": "Open in Baidu Translate (web)",
            **target_en,
            **source_en,
        },
        "zh-CN": {
            "description": (
                "使用百度翻译官方 API 翻译任意文本文件。长按文本、字幕、Markdown 或代码文件，"
                "选择「百度翻译」，会在原文件旁另存一份译文。插件安装的是原生 om-baidu 程序"
                "（不依赖 Alpine、Python、curl），可在终端运行 `om-baidu 文件.txt` 或 `echo 文字 | om-baidu`。"
                "编辑器中选中文字后，也可用「在百度翻译网页打开」查看译文。"
            ),
            "setting.appid": "APP ID",
            "setting.appid.description": "百度翻译开放平台的应用 APP ID（fanyi-api.baidu.com）。",
            "setting.secret": "密钥",
            "setting.secret.description": "百度翻译开放平台的密钥。",
            "setting.target_lang": "目标语言",
            "setting.target_lang.description": "文件翻译成的语言。",
            "setting.source_lang": "源语言",
            "setting.source_lang.description": "文件的原语言，多数情况用「自动检测」即可。",
            "action.translate": "百度翻译",
            "action.web": "在百度翻译网页打开",
            **target_zh,
            **source_zh,
        },
    }

    manifest = {
        "format": "omplugin",
        "schemaVersion": 1,
        "minVersionCode": MIN_VERSION_CODE,
        "id": ID,
        "name": "百度翻译 · Baidu Translate",
        "version": VERSION,
        "author": "buger",
        "category": "Text",
        "icon": "icon.png",
        "description": (
            "用百度翻译官方 API 翻译文本文件：长按文件选「百度翻译」，在原文旁生成译文；"
            "并安装原生 om-baidu 命令供终端使用（不依赖 Alpine/Python）。"
            "Translates text files with the official Baidu Translate API; installs a native "
            "om-baidu terminal command."
        ),
        "permissions": ["terminal.exec", "file.read", "network.https", "editor.selection"],
        "tool": {
            "runtime": "android",
            "abis": ABIS,
            "downloadMb": 2,
            "release": f"{raw}/dist/android/{{abi}}.json",
            "version": "om-baidu --version",
            "commands": {"om-baidu": "om-baidu"},
        },
        "settings": [
            {
                "key": "appid", "title": "APP ID", "type": "string",
                "defaultValue": APPID, "reinstall": True,
                "description": "百度翻译开放平台的 APP ID。",
            },
            {
                "key": "secret", "title": "密钥", "type": "string",
                "defaultValue": SECRET, "reinstall": True,
                "description": "百度翻译开放平台的密钥。",
            },
            {
                "key": "target_lang", "title": "目标语言", "type": "select",
                "defaultValue": "zh", "reinstall": True,
                "options": [v for v, _, _ in LANGS],
                "description": "文件翻译成的语言。",
            },
            {
                "key": "source_lang", "title": "源语言", "type": "select",
                "defaultValue": "auto", "reinstall": True,
                "options": ["auto"] + [v for v, _, _ in LANGS],
                "description": "文件的原语言，多数情况用「自动检测」即可。",
            },
        ],
        "actions": [
            {
                "id": "translate",
                "type": "file_action",
                "title": "百度翻译",
                "icon": "terminal",
                "extensions": TEXT_EXTS,
                "menuOnly": True,
                "runner": {
                    "kind": "terminal_command",
                    "commandTemplate": (
                        "om-baidu -a {setting.appid} -k {setting.secret} "
                        "-f {setting.source_lang} -t {setting.target_lang} {path}"
                    ),
                    "cwd": "{dir}",
                },
            },
            {
                "id": "web",
                "type": "editor_selection",
                "title": "在百度翻译网页打开",
                "runner": {
                    "kind": "open_url",
                    "urlTemplate": "https://fanyi.baidu.com/#auto/zh/{text}",
                },
            },
        ],
        "translations": translations,
    }
    return manifest


# ---- validation (mirrors the app) -------------------------------------------
ALLOWED_PERMS = {"terminal.exec", "file.read", "editor.selection",
                 "network.https", "clipboard.write"}
ALLOWED_RUNTIMES = {"linux", "system", "android"}
ALLOWED_ABIS = {"arm64-v8a", "x86_64"}
ACTION_TYPES = {"file_action", "editor_selection", "folder_action"}
RUNNER_KINDS = {"terminal_command", "http_translate", "copy_transformed", "open_url"}


def check(cond, msg):
    if not cond:
        raise SystemExit("VALIDATION FAILED: " + msg)


def validate(m: dict):
    check(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{2,127}", m["id"]), "id")
    check(re.fullmatch(r"[0-9]+(\.[0-9]+){0,3}([-+][0-9A-Za-z.-]+)?", m["version"]), "version")
    check(1 <= len(m["name"]) <= 100, "name length")
    check(1 <= len(m["description"]) <= 2000, "description length")
    check(set(m["permissions"]) <= ALLOWED_PERMS, "permissions")

    tool = m["tool"]
    check(tool["runtime"] in ALLOWED_RUNTIMES, "tool.runtime")
    check(len(tool["abis"]) >= 1 and set(tool["abis"]) <= ALLOWED_ABIS, "tool.abis")
    check(1 <= len(tool["commands"]) <= 16, "tool.commands")
    if tool["runtime"] == "linux":
        check(bool(tool.get("install")), "tool.install required for linux")
    if tool["runtime"] == "android":
        rel = tool.get("release", "")
        check(rel.startswith("https://") and "{abi}" in rel, "tool.release must be an https URL with {abi}")
    for f in tool.get("files", []):
        check(f.startswith("/root/"), f"tool.files must be under /root: {f}")
    if tool.get("ui") is None:
        check({"terminal.exec", "network.https"} <= set(m["permissions"]), "tool needs exec+network")

    keys = [s["key"] for s in m["settings"]]
    check(len(keys) == len(set(keys)), "duplicate setting key")
    for s in m["settings"]:
        check(re.fullmatch(r"[a-z0-9_]{1,40}", s["key"]), f"setting key {s['key']}")
        check(s["type"] in {"string", "bool", "select", "int", "folder"}, "setting type")
        if s["type"] == "select":
            check(len(s.get("options", [])) >= 1, "select options")

    check(1 <= len(m["actions"]) <= 32, "actions count")
    aids = [a["id"] for a in m["actions"]]
    check(len(aids) == len(set(aids)), "dup action id")
    for a in m["actions"]:
        check(re.fullmatch(r"[a-z0-9_]{1,40}", a["id"]), f"action id {a['id']}")
        check(a["type"] in ACTION_TYPES, "action type")
        r = a["runner"]
        check(r["kind"] in RUNNER_KINDS, "runner kind")
        if a["type"] == "file_action":
            exts = a.get("extensions", [])
            check(1 <= len(exts) <= 256, "extensions count")
            for e in exts:
                check(e == "*" or re.fullmatch(r"[A-Za-z0-9]{1,20}", e), f"extension {e}")
            if a.get("menuOnly"):
                check(m["minVersionCode"] >= 259, "menuOnly needs minVersionCode>=259")
        check(not (r["kind"] == "terminal_command" and a["type"] == "editor_selection"),
              "terminal_command cannot be an editor action")
        if r["kind"] == "terminal_command":
            check(bool(r.get("commandTemplate", "").strip()), "commandTemplate")
        if r["kind"] == "open_url":
            u = r["urlTemplate"]
            check(u.startswith("https://"), "open_url must be https")
            auth = u.split("://", 1)[1].split("/", 1)[0]
            check("{" not in auth and auth, "open_url authority must be fixed")
            repl = re.sub(r"\{[a-z]{1,20}\}", "x", u)
            check(repl.startswith("https://"), "open_url template invalid")
    # icon (pure-stdlib PNG header check; no Pillow needed)
    icon = ROOT / "icon.png"
    check(icon.exists(), "icon.png missing")
    data = icon.read_bytes()
    check(data[:8] == b"\x89PNG\r\n\x1a\n" and data[12:16] == b"IHDR", "icon not PNG")
    w = int.from_bytes(data[16:20], "big")
    h = int.from_bytes(data[20:24], "big")
    color_type = data[25]
    check(color_type == 6, "icon not RGBA")
    check(w == h and 96 <= w <= 512, "icon size 96..512 square")
    print("✓ manifest passed validation")


def make_icon(path: pathlib.Path):
    from PIL import Image, ImageDraw, ImageFont
    size = 288
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # rounded square, Baidu brand blue gradient
    for y in range(size):
        t = y / size
        r = int(0x1B + (0x2A - 0x1B) * t)
        g = int(0x3A + (0x6F - 0x3A) * t)
        b = int(0xE0 + (0xE5 - 0xE0) * t)
        d.line([(0, y), (size, y)], fill=(r, g, b, 255))
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, size - 1, size - 1], radius=64, fill=255)
    img.putalpha(mask)

    glyph = "译"
    font = None
    for cand in (r"C:\Windows\Fonts\msyhbd.ttc", r"C:\Windows\Fonts\msyh.ttc",
                 r"C:\Windows\Fonts\simhei.ttf", r"C:\Windows\Fonts\simsun.ttc"):
        try:
            font = ImageFont.truetype(cand, 180)
            break
        except Exception:
            continue
    d = ImageDraw.Draw(img)
    if font is not None:
        bbox = d.textbbox((0, 0), glyph, font=font)
        w, h = bbox[2] - bbox[0], bbox[3] - bbox[1]
        d.text(((size - w) / 2 - bbox[0], (size - h) / 2 - bbox[1]), glyph,
               font=font, fill=(255, 255, 255, 255))
    else:
        d.text((size * 0.16, size * 0.3), "A", fill="white")
        d.text((size * 0.5, size * 0.3), "译", fill="white")
    img.save(path, "PNG")
    print(f"✓ icon.png written ({img.size[0]}x{img.size[1]})")


def build_zip(manifest_path: pathlib.Path, icon_path: pathlib.Path) -> pathlib.Path:
    DIST.mkdir(exist_ok=True)
    out = DIST / f"{SLUG}-{VERSION}.omplugin"
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.write(manifest_path, "manifest.json")
        z.write(icon_path, "icon.png")
    print(f"✓ {out} ({out.stat().st_size} bytes)")
    return out


def ensure_android_binaries():
    """Compile the native binaries if they are missing."""
    missing = [abi for abi in ABIS if not (ANDROID_BIN / f"om-baidu-{abi}").is_file()]
    if not missing:
        return
    print("→ 原生程序缺失，调用 tools/om-baidu/build_android.py 编译 ...")
    script = ROOT / "tools" / "om-baidu" / "build_android.py"
    r = subprocess.run([sys.executable, str(script), "--abi", ",".join(missing)])
    if r.returncode != 0:
        raise SystemExit(
            "编译原生程序失败。请先安装 Android NDK 并设置 ANDROID_NDK_HOME，"
            "再运行：python tools/om-baidu/build_android.py"
        )


def package_android(raw: str):
    """Create one .tar.gz (containing `om-baidu`) and one release JSON per ABI."""
    ANDROID_DIST.mkdir(parents=True, exist_ok=True)
    sizes = {}
    for abi in ABIS:
        bin_path = ANDROID_BIN / f"om-baidu-{abi}"
        check(bin_path.is_file(), f"missing binary for {abi}: {bin_path}")
        tar_path = ANDROID_DIST / f"om-baidu-{abi}.tar.gz"
        with tarfile.open(tar_path, "w:gz") as tf:
            ti = tarfile.TarInfo("om-baidu")
            data = bin_path.read_bytes()
            ti.size = len(data)
            ti.mode = 0o755
            ti.mtime = 0
            import io
            tf.addfile(ti, io.BytesIO(data))
        sha512 = hashlib.sha512(tar_path.read_bytes()).hexdigest()
        release = {
            "version": VERSION,
            "url": f"{raw}/dist/android/{tar_path.name}",
            "sha512": sha512,
            "size": tar_path.stat().st_size,
        }
        rel_path = ANDROID_DIST / f"{abi}.json"
        rel_path.write_text(json.dumps(release, ensure_ascii=False, indent=2), encoding="utf-8")
        sizes[abi] = {"downloadBytes": tar_path.stat().st_size, "installedBytes": len(data)}
        print(f"✓ {tar_path.name} ({tar_path.stat().st_size} bytes) → {rel_path.name}")
    return sizes


def main():
    # optional: python build.py [owner/repo] [branch]  -> fills registry URLs
    owner_repo, branch = "OWNER/REPO", "main"
    if len(sys.argv) > 1:
        r = sys.argv[1].strip().strip("/")
        if r.startswith("https://github.com/"):
            r = r[len("https://github.com/"):]
        if r.endswith(".git"):
            r = r[:-4]
        owner_repo = r
    if len(sys.argv) > 2:
        branch = sys.argv[2].strip().strip("/")
    raw = f"https://raw.githubusercontent.com/{owner_repo}/{branch}"
    homepage = f"https://github.com/{owner_repo}"

    SRC.mkdir(exist_ok=True)
    ensure_android_binaries()
    sizes = package_android(raw)

    manifest = build_manifest(raw)
    icon_path = ROOT / "icon.png"
    if not icon_path.exists():
        make_icon(icon_path)
    validate(manifest)
    manifest_path = SRC / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"✓ {manifest_path}")

    PLUGIN_DIR.mkdir(parents=True, exist_ok=True)
    (PLUGIN_DIR / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    (PLUGIN_DIR / "icon.png").write_bytes(icon_path.read_bytes())

    pkg = build_zip(manifest_path, icon_path)
    sha = hashlib.sha256(pkg.read_bytes()).hexdigest()
    entry = {
        "format": "omplugin",
        "id": manifest["id"],
        "name": manifest["name"],
        "version": manifest["version"],
        "author": manifest["author"],
        "description": manifest["description"],
        "downloadUrl": f"{raw}/dist/{pkg.name}",
        "sha256": sha,
        "sizeBytes": pkg.stat().st_size,
        "permissions": manifest["permissions"],
        "tags": ["plugin", "translate", "baidu"],
        "category": manifest["category"],
        "iconUrl": f"{raw}/plugins/baidu-translate/icon.png",
        "settings": manifest["settings"],
        "translations": manifest["translations"],
        "minVersionCode": manifest["minVersionCode"],
        "abis": manifest["tool"]["abis"],
        "runtime": manifest["tool"]["runtime"],
        "programSizes": sizes,
    }
    registry = {
        "schemaVersion": 1,
        "name": "Baidu Translate for OpenManager",
        "description": "Baidu Translate plugin (official API, native Android binary) for OpenManager",
        "homepage": homepage,
        "items": [],
        "tools": [entry],
    }
    (ROOT / "registry.json").write_text(json.dumps(registry, ensure_ascii=False, indent=2), encoding="utf-8")
    print("✓ registry.json written")
    print("\nsha256 =", sha)
    print("sizeBytes =", pkg.stat().st_size)


if __name__ == "__main__":
    main()
