#!/bin/sh
# om-baidu — 百度翻译命令行（官方 API）
# 依据 /root/.om-baidu/config 中的 APPID/密钥 调用百度翻译开放平台
#   https://fanyi-api.baidu.com/api/trans/vip/translate
# 依赖：curl、jq、md5sum(busybox)
VERSION=1.0.0
CONF="${OM_BAIDU_CONF:-/root/.om-baidu/config}"
ENDPOINT="https://fanyi-api.baidu.com/api/trans/vip/translate"
CHUNK=1500   # 每次请求的最大字符数（百度单次 q 上限 6000 字节，这里保守分块）

die() { echo "✗ $*" >&2; exit 1; }

usage() {
  cat >&2 <<'EOF'
om-baidu — 百度翻译命令行（官方 API）

用法：
  om-baidu [选项] <文件>          翻译文件，结果保存为 原名.<目标语言>.txt
  cat 文本.txt | om-baidu [选项]  从标准输入读取，打印译文到屏幕

选项：
  -f, --from <语言>   源语言（默认 auto 自动检测），如 zh、en、ja
  -t, --to   <语言>   目标语言（默认取插件设置），如 zh、en、ja
  -v, --version       显示版本
  -h, --help          显示本帮助

示例：
  om-baidu hello.txt
  om-baidu -t en 说明.md
  echo "你好，世界" | om-baidu -f zh -t en
EOF
}

# 先处理 -h / -v，使它们在尚未配置时也能用（APP 会用 `om-baidu --version` 读取版本号）
for _a in "$@"; do
  case "$_a" in
    -h|--help) usage; exit 0 ;;
    -v|--version) echo "om-baidu $VERSION"; exit 0 ;;
  esac
done

[ -r "$CONF" ] || die "百度翻译未配置：请在插件设置里填写 APP ID 与密钥（缺少 $CONF）。"
# shellcheck disable=SC1090
. "$CONF"
APPID=${APPID:-}
SECRET=${SECRET:-}
TARGET=${TARGET:-zh}
SOURCE=${SOURCE:-auto}
[ -n "$APPID" ]  || die "百度翻译未配置：APP ID 为空，请在插件设置里填写并保存。"
[ -n "$SECRET" ] || die "百度翻译未配置：密钥为空，请在插件设置里填写并保存。"

FILE=""
while [ $# -gt 0 ]; do
  case "$1" in
    -f|--from) [ $# -ge 2 ] || die "选项 $1 需要一个参数。"; SOURCE=$2; shift 2 ;;
    -t|--to)   [ $# -ge 2 ] || die "选项 $1 需要一个参数。"; TARGET=$2; shift 2 ;;
    -v|--version) echo "om-baidu $VERSION"; exit 0 ;;
    -h|--help) usage; exit 0 ;;
    --) shift; [ $# -gt 0 ] && { FILE=$1; shift; } ;;
    -*) die "未知选项：$1（用 -h 查看用法）" ;;
    *)  FILE=$1; shift ;;
  esac
done

if [ -n "$FILE" ]; then
  [ -e "$FILE" ] || die "找不到文件：$FILE"
  [ -f "$FILE" ] || die "不是普通文件：$FILE"
  [ -r "$FILE" ] || die "无法读取文件：$FILE"
fi

TMP=$(mktemp -d 2>/dev/null) || TMP="/tmp/om-baidu.$$"
mkdir -p "$TMP" || die "无法创建临时目录。"
trap 'rm -rf "$TMP"' EXIT INT TERM HUP

if [ -n "$FILE" ]; then cat "$FILE" > "$TMP/in.txt"; else cat > "$TMP/in.txt"; fi
[ -s "$TMP/in.txt" ] || die "没有可翻译的文本。"

# 按行边界切分为不超过 CHUNK 字符的块，每块写入 $TMP/c.NNNNNN
awk -v N="$CHUNK" -v D="$TMP" '
function emit(){ if (buf != "") { n++; f = sprintf("%s/c.%06d", D, n); printf "%s", buf > f; close(f); buf = "" } }
{
  L = $0
  if (length(L) > N) {
    emit()
    s = L
    while (length(s) > N) { n++; f = sprintf("%s/c.%06d", D, n); printf "%s", substr(s, 1, N) > f; close(f); s = substr(s, N + 1) }
    buf = s; next
  }
  if (buf == "") { buf = L }
  else if (length(buf) + 1 + length(L) > N) { emit(); buf = L }
  else { buf = buf "\n" L }
}
END { emit() }
' "$TMP/in.txt"

TOTAL=$(ls "$TMP"/c.* 2>/dev/null | wc -l)
[ "$TOTAL" -gt 0 ] || die "文本切分失败。"

tr_one() {
  # $1 = 文本；打印百度返回的 JSON
  _q=$1
  _salt=$(awk 'BEGIN{ srand(); printf "%d", int(rand()*900000000)+100000000 }')
  _sign=$(printf '%s' "$APPID$_q$_salt$SECRET" | md5sum | cut -d' ' -f1)
  curl -sS --max-time 25 -A "om-baidu/$VERSION" \
    --data-urlencode "q=$_q" \
    --data-urlencode "from=$SOURCE" \
    --data-urlencode "to=$TARGET" \
    --data-urlencode "appid=$APPID" \
    --data-urlencode "salt=$_salt" \
    --data-urlencode "sign=$_sign" \
    "$ENDPOINT" 2>"$TMP/err"
}

OUT=""
FIRST=1
IDX=0
for cf in "$TMP"/c.*; do
  [ -e "$cf" ] || continue
  IDX=$((IDX + 1))
  q=$(cat "$cf")
  tries=0
  while :; do
    resp=$(tr_one "$q") || { echo "网络请求失败：$(cat "$TMP/err" 2>/dev/null)" >&2; exit 3; }
    code=$(printf '%s' "$resp" | jq -r '.error_code // empty' 2>/dev/null)
    if [ -z "$code" ]; then break; fi
    if [ "$code" = "54003" ] && [ "$tries" -lt 3 ]; then tries=$((tries + 1)); sleep 1; continue; fi
    msg=$(printf '%s' "$resp" | jq -r '.error_msg // empty' 2>/dev/null)
    die "百度翻译错误 $code：$msg"
  done
  piece=$(printf '%s' "$resp" | jq -r '[.trans_result[]?.dst] | join("\n")')
  if [ "$FIRST" -eq 1 ]; then OUT=$piece; FIRST=0; else OUT="$OUT
$piece"; fi
  if [ "$IDX" -lt "$TOTAL" ]; then sleep 0.3; fi
done

if [ -n "$FILE" ]; then
  dir=$(dirname "$FILE")
  base=$(basename "$FILE")
  stem=${base%.*}
  [ -n "$stem" ] || stem=$base
  out="$dir/$stem.$TARGET.txt"
  i=2
  while [ -e "$out" ]; do out="$dir/$stem.$TARGET ($i).txt"; i=$((i + 1)); done
  printf '%s\n' "$OUT" > "$out" || die "无法写入：$out"
  echo "✓ 已保存：$out"
  printf '%s\n' "$OUT"
else
  printf '%s\n' "$OUT"
fi
