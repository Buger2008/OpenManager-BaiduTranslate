#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Build om-baidu for Android (Bionic dynamic ELF) with the NDK clang + mbedTLS.

    python tools/om-baidu/build_android.py [--ndk DIR] [--mbedtls DIR] [--out DIR] [--abi arm64-v8a,x86_64]

The result is a dynamically linked Android executable (NEEDED libc.so, PIE,
interpreter /system/bin/linker64) that OpenManager's `runtime: android` runs
through /system/bin/linker64, without Alpine, Python or any other package.

Requirements on the build machine:
  * Android NDK (r21+; tested with r30). Set ANDROID_NDK_HOME or pass --ndk.
  * mbedTLS 2.28.x sources (--mbedtls, or the script downloads them).
  * Python 3 (no extra packages).
"""
import argparse
import hashlib
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent
DEFAULT_TOOLCHAIN = REPO / "_toolchain"

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except Exception:
        pass

VERSION = "1.1.0"
# 默认凭据（可在运行时用 -a/-k、配置文件、环境变量或插件设置覆盖）
DEFAULT_APPID = "20230101001515968"
DEFAULT_KEY = "4xaPms6ok7erM5n6MuuE"
MBEDTLS_VERSION = "2.28.8"
API_LEVEL = 24
ABIS = {
    "arm64-v8a": "aarch64-linux-android",
    "x86_64": "x86_64-linux-android",
}
MBEDTLS_MIRRORS = [
    f"https://github.com/Mbed-TLS/mbedtls/archive/refs/tags/v{MBEDTLS_VERSION}.zip",
    f"https://gitee.com/mirrors/mbedtls/repository/archive/v{MBEDTLS_VERSION}.zip",
    f"https://codeload.github.com/Mbed-TLS/mbedtls/zip/refs/tags/v{MBEDTLS_VERSION}",
]


def log(msg):
    print(msg, flush=True)


def find_ndk(explicit):
    cands = [explicit, os.environ.get("ANDROID_NDK_HOME"), os.environ.get("ANDROID_NDK_ROOT"),
             str(DEFAULT_TOOLCHAIN / "android-ndk-r30"),
             r"D:\Program\AndroidSDK\sdks\23\ndk"]
    for c in cands:
        if not c:
            continue
        p = pathlib.Path(c)
        if (p / "toolchains" / "llvm" / "prebuilt").is_dir():
            return p
    raise SystemExit("找不到 Android NDK。请设置 ANDROID_NDK_HOME 或传入 --ndk <NDK目录>。")


def find_host_tag(ndk):
    prebuilt = ndk / "toolchains" / "llvm" / "prebuilt"
    for name in ("windows-x86_64", "linux-x86_64", "darwin-x86_64"):
        if (prebuilt / name).is_dir():
            return prebuilt / name
    raise SystemExit(f"NDK 里找不到 toolchain：{prebuilt}")


def find_mbedtls(explicit, toolchain_dir):
    cands = [explicit, str(DEFAULT_TOOLCHAIN / f"mbedtls-{MBEDTLS_VERSION}"),
             str(toolchain_dir / f"mbedtls-{MBEDTLS_VERSION}")]
    for c in cands:
        if c and (pathlib.Path(c) / "library" / "ssl_tls.c").is_file():
            return pathlib.Path(c)
    dest = toolchain_dir / f"mbedtls-{MBEDTLS_VERSION}"
    zip_path = toolchain_dir / f"mbedtls-{MBEDTLS_VERSION}.zip"
    toolchain_dir.mkdir(parents=True, exist_ok=True)
    last = None
    for url in MBEDTLS_MIRRORS:
        try:
            log(f"下载 mbedTLS {MBEDTLS_VERSION}: {url}")
            urllib.request.urlretrieve(url, zip_path)
            with zipfile.ZipFile(zip_path) as z:
                z.extractall(toolchain_dir)
            for d in toolchain_dir.glob(f"mbedtls-*{MBEDTLS_VERSION}*"):
                if (d / "library" / "ssl_tls.c").is_file():
                    if d != dest:
                        if dest.exists():
                            shutil.rmtree(dest)
                        d.rename(dest)
                    return dest
        except Exception as e:  # try next mirror
            last = e
            log(f"  失败：{e}")
    raise SystemExit(f"无法下载 mbedTLS：{last}")


def build_abi(ndk, mbedtls, abi, out_dir):
    host = find_host_tag(ndk)
    clang = host / "bin" / "clang.exe"
    if not clang.is_file():
        clang = host / "bin" / "clang"
    if not clang.is_file():
        raise SystemExit(f"找不到 clang：{host / 'bin'}")
    triple = ABIS[abi]
    sysroot = host / "sysroot"

    sources = [str(HERE / "om_baidu.c")] + sorted(str(p) for p in (mbedtls / "library").glob("*.c"))
    rsp = out_dir / f"sources-{abi}.rsp"
    with open(rsp, "w", encoding="utf-8") as f:
        for s in sources:
            f.write('"' + s.replace("\\", "/") + '"\n')

    out = out_dir / f"om-baidu-{abi}"
    cmd = [
        str(clang),
        f"--target={triple}{API_LEVEL}",
        f"--sysroot={sysroot}",
        "-O2", "-w",
        "-fPIE", "-pie",
        f"-I{mbedtls / 'include'}",
        f"-I{mbedtls / 'library'}",
        f'-DOM_BAIDU_VERSION="{VERSION}"',
        f'-DOM_BAIDU_DEFAULT_APPID="{DEFAULT_APPID}"',
        f'-DOM_BAIDU_DEFAULT_KEY="{DEFAULT_KEY}"',
        f"@{rsp}",
        "-o", str(out),
    ]
    log(f"编译 {abi} ...")
    r = subprocess.run(cmd)
    if r.returncode != 0:
        raise SystemExit(f"编译失败：{abi}")
    log(f"✓ {out} ({out.stat().st_size} bytes)")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ndk", default=None)
    ap.add_argument("--mbedtls", default=None)
    ap.add_argument("--out", default=str(REPO / "dist" / "android" / "bin"))
    ap.add_argument("--abi", default="arm64-v8a,x86_64")
    args = ap.parse_args()

    toolchain_dir = DEFAULT_TOOLCHAIN
    ndk = find_ndk(args.ndk)
    mbedtls = find_mbedtls(args.mbedtls, toolchain_dir)
    out_dir = pathlib.Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    log(f"NDK: {ndk}")
    log(f"mbedTLS: {mbedtls}")

    for abi in [a.strip() for a in args.abi.split(",") if a.strip()]:
        if abi not in ABIS:
            raise SystemExit(f"不支持的 ABI：{abi}（可选：{', '.join(ABIS)}）")
        build_abi(ndk, mbedtls, abi, out_dir)


if __name__ == "__main__":
    main()
