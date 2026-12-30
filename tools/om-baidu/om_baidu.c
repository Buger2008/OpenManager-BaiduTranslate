/*
 * om-baidu — 百度翻译命令行（官方 API，原生实现）
 *
 * 无外部依赖：TLS 使用静态链接的 mbedTLS，HTTP 请求、JSON 解析、MD5 签名、
 * URL 编码都在本程序内完成。编译为 Android Bionic 动态 ELF（runtime=android），
 * 由 OpenManager 通过 /system/bin/linker64 直接运行，不拉起 Alpine / Python。
 *
 * API 文档：https://fanyi-api.baidu.com/product/11
 * 接口：POST https://fanyi-api.baidu.com/api/trans/vip/translate
 *   q, from, to, appid, salt, sign = md5(appid + q + salt + key)
 *
 * 用法：
 *   om-baidu [选项] <文件>          翻译文件，结果保存为 原名.<目标语言>.txt
 *   cat 文本.txt | om-baidu [选项]  从标准输入读取，打印译文到屏幕
 *   om-baidu lang                   列出支持的语种代码
 *   om-baidu key set <APPID> <KEY>  写入本机配置文件
 *   om-baidu key show               查看配置（密钥打码）
 *   om-baidu key test               调用 API 测试当前配置
 *   om-baidu version                显示版本
 *
 * 选项：
 *   -f, --from <语言>    源语言（默认 auto），如 zh、en、jp
 *   -t, --to   <语言>    目标语言（默认 zh），如 zh、en、jp
 *   -a, --appid <APPID>  临时指定 APP ID
 *   -k, --key   <KEY>    临时指定密钥
 *   -c, --config <文件>  指定配置文件
 *       --json           以 JSON 输出译文
 *   -v, --version        显示版本
 *   -h, --help           显示帮助
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
#include <direct.h>
#define om_mkdir(p) _mkdir(p)
#else
#define om_mkdir(p) mkdir((p), 0700)
#endif

static int contains_ci(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == n) return 1;
    }
    return 0;
}

#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/md5.h"
#include "mbedtls/error.h"

#ifndef OM_BAIDU_VERSION
#define OM_BAIDU_VERSION "1.1.0"
#endif
#ifndef OM_BAIDU_DEFAULT_APPID
#define OM_BAIDU_DEFAULT_APPID ""
#endif
#ifndef OM_BAIDU_DEFAULT_KEY
#define OM_BAIDU_DEFAULT_KEY ""
#endif

#define API_HOST "fanyi-api.baidu.com"
#define API_PATH "/api/trans/vip/translate"
/* 百度通用翻译单次 q 上限 6000 字节，留出余量 */
#define MAX_CHUNK_BYTES 4800

/* 兜底根证书：GlobalSign Root CA - R3（Android 系统证书库不可用时使用） */
static const char CA_PEM_FALLBACK[] =
"-----BEGIN CERTIFICATE-----\n"
"MIIDXzCCAkegAwIBAgILBAAAAAABIVhTCKIwDQYJKoZIhvcNAQELBQAwTDEgMB4G\n"
"A1UECxMXR2xvYmFsU2lnbiBSb290IENBIC0gUjMxEzARBgNVBAoTCkdsb2JhbFNp\n"
"Z24xEzARBgNVBAMTCkdsb2JhbFNpZ24wHhcNMDkwMzE4MTAwMDAwWhcNMjkwMzE4\n"
"MTAwMDAwWjBMMSAwHgYDVQQLExdHbG9iYWxTaWduIFJvb3QgQ0EgLSBSMzETMBEG\n"
"A1UEChMKR2xvYmFsU2lnbjETMBEGA1UEAxMKR2xvYmFsU2lnbjCCASIwDQYJKoZI\n"
"hvcNAQEBBQADggEPADCCAQoCggEBAMwldpB5BngiFvXAg7aEyiie/QV2EcWtiHL8\n"
"RgJDx7KKnQRfJMsuS+FggkbhUqsMgUdwbN1k0ev1LKMPgj0MK66X17YUhhB5uzsT\n"
"gHeMCOFJ0mpiLx9e+pZo34knlTifBtc+ycsmWQ1z3rDI6SYOgxXG71uL0gRgykmm\n"
"KPZpO/bLyCiR5Z2KYVc3rHQU3HTgOu5yLy6c+9C7v/U9AOEGM+iCK65TpjoWc4zd\n"
"QQ4gOsC0p6Hpsk+QLjJg6VfLuQSSaGjlOCZgdbKfd/+RFO+uIEn8rUAVSNECMWEZ\n"
"XriX7613t2Saer9fwRPvm2L7DWzgVGkWqQPabumDk3F2xmmFghcCAwEAAaNCMEAw\n"
"DgYDVR0PAQH/BAQDAgEGMA8GA1UdEwEB/wQFMAMBAf8wHQYDVR0OBBYEFI/wS3+o\n"
"LkUkrk1Q+mOai97i3Ru8MA0GCSqGSIb3DQEBCwUAA4IBAQBLQNvAUKr+yAzv95ZU\n"
"RUm7lgAJQayzE4aGKAczymvmdLm6AC2upArT9fHxD4q/c2dKg8dEe3jgr25sbwMp\n"
"jjM5RcOO5LlXbKr8EpbsU8Yt5CRsuZRj+9xTaGdWPoO4zzUhw8lo/s7awlOqzJCK\n"
"6fBdRoyV3XpYKBovHd7NADdBj+1EbddTKJd+82cEHhXXipa0095MJ6RMG3NzdvQX\n"
"mcIfeg7jLQitChws/zyrVQ4PkX4268NXSb7hLi18YIvDQVETI53O9zJrlAGomecs\n"
"Mx86OyXShkDOOyyGeMlhLxS67ttVb9+E7gUJTb0o2HLO02JQZR7rkpeDMdmztcpH\n"
"WD9f\n"
"-----END CERTIFICATE-----\n";

/* ------------------------------------------------------------------ */
/* 动态缓冲区                                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    char *p;
    size_t len, cap;
} Buf;

static void die_oom(void) {
    fputs("✗ 内存不足\n", stderr);
    exit(1);
}

static void buf_init(Buf *b) {
    b->p = NULL;
    b->len = 0;
    b->cap = 0;
}

static void buf_free(Buf *b) {
    free(b->p);
    b->p = NULL;
    b->len = b->cap = 0;
}

static void buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra + 1 > b->cap) {
        size_t n = b->cap ? b->cap * 2 : 256;
        while (n < b->len + extra + 1) n *= 2;
        char *np = (char *)realloc(b->p, n);
        if (!np) die_oom();
        b->p = np;
        b->cap = n;
    }
    b->p[b->len] = '\0';
}

static void buf_add(Buf *b, const void *d, size_t n) {
    if (!n) return;
    buf_reserve(b, n);
    memcpy(b->p + b->len, d, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static void buf_adds(Buf *b, const char *s) {
    buf_add(b, s, strlen(s));
}

static void buf_addc(Buf *b, char c) {
    buf_reserve(b, 1);
    b->p[b->len++] = c;
    b->p[b->len] = '\0';
}

static void buf_printf(Buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        buf_reserve(b, (size_t)n);
        vsnprintf(b->p + b->len, (size_t)n + 1, fmt, ap2);
        b->len += (size_t)n;
    }
    va_end(ap2);
}

static const char *buf_cstr(Buf *b) {
    if (!b->p) {
        buf_reserve(b, 0);
        b->p[0] = '\0';
    }
    return b->p;
}

/* ------------------------------------------------------------------ */
/* 小工具                                                              */
/* ------------------------------------------------------------------ */
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void utf8_encode(Buf *b, unsigned cp) {
    if (cp <= 0x7F) {
        buf_addc(b, (char)cp);
    } else if (cp <= 0x7FF) {
        buf_addc(b, (char)(0xC0 | (cp >> 6)));
        buf_addc(b, (char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        buf_addc(b, (char)(0xE0 | (cp >> 12)));
        buf_addc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        buf_addc(b, (char)(0x80 | (cp & 0x3F)));
    } else {
        buf_addc(b, (char)(0xF0 | (cp >> 18)));
        buf_addc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
        buf_addc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        buf_addc(b, (char)(0x80 | (cp & 0x3F)));
    }
}

/* 解析 JSON 字符串（*pp 指向开头的 "），解码转义后追加到 out，*pp 移到结尾 " 之后 */
static int json_parse_string(const char **pp, Buf *out) {
    const char *p = *pp;
    if (*p != '"') return -1;
    p++;
    while (*p && *p != '"') {
        unsigned char c = (unsigned char)*p++;
        if (c != '\\') {
            buf_addc(out, (char)c);
            continue;
        }
        char e = *p++;
        switch (e) {
            case '"': buf_addc(out, '"'); break;
            case '\\': buf_addc(out, '\\'); break;
            case '/': buf_addc(out, '/'); break;
            case 'b': buf_addc(out, '\b'); break;
            case 'f': buf_addc(out, '\f'); break;
            case 'n': buf_addc(out, '\n'); break;
            case 'r': buf_addc(out, '\r'); break;
            case 't': buf_addc(out, '\t'); break;
            case 'u': {
                unsigned cp = 0;
                int i, ok = 1;
                for (i = 0; i < 4; i++) {
                    int h = hexval(*p);
                    if (h < 0) { ok = 0; break; }
                    cp = (cp << 4) | (unsigned)h;
                    p++;
                }
                if (!ok) { buf_addc(out, '?'); break; }
                if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = 0;
                    int j, ok2 = 1;
                    for (j = 0; j < 4; j++) {
                        int h = hexval(p[2 + j]);
                        if (h < 0) { ok2 = 0; break; }
                        lo = (lo << 4) | (unsigned)h;
                    }
                    if (ok2 && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                }
                utf8_encode(out, cp);
                break;
            }
            case '\0':
                return -1;
            default:
                buf_addc(out, e);
                break;
        }
    }
    if (*p != '"') return -1;
    *pp = p + 1;
    return 0;
}

static const char *find_key(const char *json, const char *key) {
    size_t klen = strlen(key);
    const char *p = json;
    while ((p = strchr(p, '"')) != NULL) {
        if (strncmp(p + 1, key, klen) == 0 && p[1 + klen] == '"') {
            const char *q = p + 2 + klen;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            if (*q == ':') {
                q++;
                while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
                return q;
            }
        }
        p++;
    }
    return NULL;
}

static int get_string(const char *json, const char *key, Buf *out) {
    const char *v = find_key(json, key);
    if (!v || *v != '"') return -1;
    return json_parse_string(&v, out);
}

static int get_scalar(const char *json, const char *key, char *out, size_t cap) {
    const char *v = find_key(json, key);
    size_t i = 0;
    if (!v) return -1;
    if (*v == '"') {
        v++;
        while (*v && *v != '"' && i + 1 < cap) out[i++] = *v++;
    } else {
        while (*v && (isdigit((unsigned char)*v) || *v == '-' || *v == '.') && i + 1 < cap)
            out[i++] = *v++;
    }
    out[i] = '\0';
    return i > 0 ? 0 : -1;
}

static void json_escape(Buf *out, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': buf_adds(out, "\\\""); break;
            case '\\': buf_adds(out, "\\\\"); break;
            case '\b': buf_adds(out, "\\b"); break;
            case '\f': buf_adds(out, "\\f"); break;
            case '\n': buf_adds(out, "\\n"); break;
            case '\r': buf_adds(out, "\\r"); break;
            case '\t': buf_adds(out, "\\t"); break;
            default:
                if (c < 0x20) buf_printf(out, "\\u%04x", c);
                else buf_addc(out, (char)c);
                break;
        }
    }
}

static void url_encode(Buf *out, const char *s, size_t n) {
    static const char *hex = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            buf_addc(out, (char)c);
        } else {
            buf_addc(out, '%');
            buf_addc(out, hex[c >> 4]);
            buf_addc(out, hex[c & 15]);
        }
    }
}

static void md5_hex(const char *data, size_t len, char out[33]) {
    unsigned char d[16];
    static const char *hex = "0123456789abcdef";
    mbedtls_md5_ret((const unsigned char *)data, len, d);
    for (int i = 0; i < 16; i++) {
        out[i * 2] = hex[d[i] >> 4];
        out[i * 2 + 1] = hex[d[i] & 15];
    }
    out[32] = '\0';
}

static int read_file(const char *path, Buf *out) {
    FILE *f = fopen(path, "rb");
    char tmp[8192];
    size_t n;
    if (!f) return -1;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0) buf_add(out, tmp, n);
    fclose(f);
    return 0;
}

static int write_file(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    fclose(f);
    return w == len ? 0 : -1;
}

static void mkdir_p(const char *path) {
    char tmp[1024];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return;
    memcpy(tmp, path, len + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            om_mkdir(tmp);
            *p = '/';
        }
    }
    om_mkdir(tmp);
}

static const char *dirname_of(const char *path) {
    static char buf[1024];
    const char *slash = strrchr(path, '/');
    if (!slash) {
        strcpy(buf, ".");
    } else if (slash == path) {
        strcpy(buf, "/");
    } else {
        size_t n = (size_t)(slash - path);
        if (n >= sizeof(buf)) n = sizeof(buf) - 1;
        memcpy(buf, path, n);
        buf[n] = '\0';
    }
    return buf;
}

static const char *basename_of(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* ------------------------------------------------------------------ */
/* 百度翻译错误码                                                      */
/* ------------------------------------------------------------------ */
static const char *error_hint(const char *code) {
    if (!strcmp(code, "52001")) return "请求超时，请重试";
    if (!strcmp(code, "52002")) return "系统错误，请重试";
    if (!strcmp(code, "52003")) return "未授权用户：请检查 APP ID 与密钥是否正确、翻译服务是否已开通";
    if (!strcmp(code, "54000")) return "必填参数为空";
    if (!strcmp(code, "54001")) return "签名错误：请检查密钥是否正确";
    if (!strcmp(code, "54003")) return "访问频率受限，请稍后重试";
    if (!strcmp(code, "54004")) return "账户余额不足";
    if (!strcmp(code, "54005")) return "长 query 请求频繁，请稍后重试";
    if (!strcmp(code, "58000")) return "客户端 IP 非法（请检查开放平台的白名单设置）";
    if (!strcmp(code, "58001")) return "译文语言方向不支持";
    if (!strcmp(code, "58002")) return "服务当前已关闭";
    if (!strcmp(code, "90107")) return "认证未通过或未生效";
    return "未知错误";
}

static int error_retryable(const char *code) {
    return !strcmp(code, "52001") || !strcmp(code, "52002") || !strcmp(code, "54003");
}

/* ------------------------------------------------------------------ */
/* HTTPS 请求（mbedTLS）                                               */
/* ------------------------------------------------------------------ */
static int decode_chunked(const char *p, const char *end, Buf *out) {
    while (p < end) {
        char *ep = NULL;
        unsigned long sz = strtoul(p, &ep, 16);
        if (ep == p) return -1;
        const char *crlf = strstr(ep, "\r\n");
        if (!crlf || crlf > end) return -1;
        p = crlf + 2;
        if (sz == 0) break;
        if (p + sz > end) return -1;
        buf_add(out, p, sz);
        p += sz;
        if (p + 1 < end && p[0] == '\r' && p[1] == '\n') p += 2;
    }
    return 0;
}

static int https_post(const char *body, Buf *resp, char *err, size_t errcap) {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt cacert;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_net_context server_fd;
    int ret = 0;
    char io_buf[4096];
    const char *pers = "om-baidu";

    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_x509_crt_init(&cacert);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&ctr_drbg);
    mbedtls_net_init(&server_fd);

    ret = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy,
                                (const unsigned char *)pers, strlen(pers));
    if (ret != 0) goto fail;

    /* 优先使用 Android 系统根证书；不可用时用内置的 GlobalSign R3 兜底 */
    if (mbedtls_x509_crt_parse_path(&cacert, "/system/etc/security/cacerts") <= 0) {
        ret = mbedtls_x509_crt_parse(&cacert, (const unsigned char *)CA_PEM_FALLBACK,
                                     sizeof(CA_PEM_FALLBACK));
        if (ret < 0) goto fail;
    }

    ret = mbedtls_net_connect(&server_fd, API_HOST, "443", MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) goto fail;

    ret = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                      MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) goto fail;
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf, &cacert, NULL);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctr_drbg);
    mbedtls_ssl_conf_read_timeout(&conf, 20000);

    ret = mbedtls_ssl_setup(&ssl, &conf);
    if (ret != 0) goto fail;
    ret = mbedtls_ssl_set_hostname(&ssl, API_HOST);
    if (ret != 0) goto fail;
    mbedtls_ssl_set_bio(&ssl, &server_fd, mbedtls_net_send, mbedtls_net_recv,
                        mbedtls_net_recv_timeout);

    while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) goto fail;
    }

    {
        Buf req;
        buf_init(&req);
        buf_printf(&req,
                   "POST %s HTTP/1.1\r\n"
                   "Host: %s\r\n"
                   "User-Agent: om-baidu/%s\r\n"
                   "Accept: */*\r\n"
                   "Content-Type: application/x-www-form-urlencoded\r\n"
                   "Content-Length: %zu\r\n"
                   "Connection: close\r\n\r\n",
                   API_PATH, API_HOST, OM_BAIDU_VERSION, strlen(body));
        buf_adds(&req, body);
        size_t sent = 0;
        while (sent < req.len) {
            ret = mbedtls_ssl_write(&ssl, (const unsigned char *)req.p + sent, req.len - sent);
            if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (ret <= 0) { buf_free(&req); goto fail; }
            sent += (size_t)ret;
        }
        buf_free(&req);
    }

    {
        Buf raw;
        buf_init(&raw);
        for (;;) {
            ret = mbedtls_ssl_read(&ssl, (unsigned char *)io_buf, sizeof(io_buf));
            if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (ret == 0 || ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ||
                ret == MBEDTLS_ERR_SSL_CONN_EOF) {
                ret = 0;
                break;
            }
            if (ret < 0) { buf_free(&raw); goto fail; }
            buf_add(&raw, io_buf, (size_t)ret);
        }

        const char *hdr_end = strstr(buf_cstr(&raw), "\r\n\r\n");
        if (!hdr_end) { buf_free(&raw); ret = -1; goto fail; }

        int status = 0;
        sscanf(raw.p, "HTTP/%*d.%*d %d", &status);

        int chunked = 0;
        {
            const char *line = strstr(raw.p, "\r\n");
            while (line && line < hdr_end) {
                const char *nl = strstr(line + 2, "\r\n");
                if (!nl) break;
                if (nl - (line + 2) >= 18 && strncasecmp(line + 2, "Transfer-Encoding:", 18) == 0 &&
                    contains_ci(line + 2, "chunked")) {
                    chunked = 1;
                }
                line = nl;
            }
        }

        const char *bodyp = hdr_end + 4;
        if (status != 200) {
            buf_free(&raw);
            ret = -1;
            snprintf(err, errcap, "HTTP %d", status);
            goto fail;
        }
        if (chunked) {
            int cr = decode_chunked(bodyp, raw.p + raw.len, resp);
            if (cr != 0) { buf_free(&raw); ret = -1; snprintf(err, errcap, "分块响应解析失败"); goto fail; }
        } else {
            buf_add(resp, bodyp, (size_t)(raw.p + raw.len - bodyp));
        }
        buf_free(&raw);
        ret = 0;
    }

fail:
    if (ret != 0) {
        char detail[128] = "";
        if (ret < 0 && ret != -1) mbedtls_strerror(ret, detail, sizeof(detail));
        if (!err[0]) {
            if (ret == MBEDTLS_ERR_NET_UNKNOWN_HOST || ret == MBEDTLS_ERR_NET_CONNECT_FAILED)
                snprintf(err, errcap, "无法连接 %s：%s", API_HOST, detail[0] ? detail : "网络不可用");
            else if (ret == -1)
                snprintf(err, errcap, "响应无效");
            else
                snprintf(err, errcap, "TLS/网络错误：%s (%d)", detail[0] ? detail : "unknown", ret);
        }
    }
    mbedtls_ssl_close_notify(&ssl);
    mbedtls_net_free(&server_fd);
    mbedtls_x509_crt_free(&cacert);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    return ret;
}

/* ------------------------------------------------------------------ */
/* 翻译接口                                                            */
/* ------------------------------------------------------------------ */
typedef struct {
    Buf dsts;      /* 译文，多个结果用 \n 连接 */
    Buf srcs;      /* 原文，多个结果用 \n 连接 */
    char from[32];
    char to[32];
} TransResult;

static void trans_result_init(TransResult *r) {
    buf_init(&r->dsts);
    buf_init(&r->srcs);
    r->from[0] = r->to[0] = '\0';
}

static void trans_result_free(TransResult *r) {
    buf_free(&r->dsts);
    buf_free(&r->srcs);
}

static int parse_trans_result(const char *json, TransResult *r) {
    const char *v = find_key(json, "trans_result");
    int count = 0;
    if (!v || *v != '[') return -1;
    v++;
    while (*v) {
        while (*v == ' ' || *v == '\t' || *v == '\n' || *v == '\r' || *v == ',') v++;
        if (*v == ']') break;
        if (*v != '{') return -1;
        v++;
        {
            const char *q = v;
            int depth = 1;
            while (*q && depth > 0) {
                if (*q == '"') {
                    q++;
                    while (*q && *q != '"') {
                        if (*q == '\\' && q[1]) q += 2;
                        else q++;
                    }
                    if (*q == '"') q++;
                    continue;
                }
                if (*q == '{') depth++;
                else if (*q == '}') {
                    depth--;
                    if (depth == 0) break;
                }
                q++;
            }
            if (depth != 0) return -1;
            {
                size_t olen = (size_t)(q - v);
                char *ob = (char *)malloc(olen + 1);
                Buf src, dst;
                if (!ob) die_oom();
                memcpy(ob, v, olen);
                ob[olen] = '\0';
                buf_init(&src);
                buf_init(&dst);
                if (get_string(ob, "src", &src) != 0) buf_adds(&src, "");
                if (get_string(ob, "dst", &dst) != 0) buf_adds(&dst, "");
                if (count > 0) {
                    buf_addc(&r->dsts, '\n');
                    buf_addc(&r->srcs, '\n');
                }
                buf_add(&r->dsts, buf_cstr(&dst), dst.len);
                buf_add(&r->srcs, buf_cstr(&src), src.len);
                buf_free(&src);
                buf_free(&dst);
                free(ob);
            }
            count++;
            v = q + 1;
        }
    }
    return count > 0 ? 0 : -1;
}

/* 调用一次 API（自动重试可重试错误） */
static int api_translate(const char *text, size_t textlen, const char *from, const char *to,
                         const char *appid, const char *key, TransResult *res,
                         char *err, size_t errcap) {
    char salt[64];
    char sign[33];
    Buf signbuf, body, resp;
    int tries = 0;

    snprintf(salt, sizeof(salt), "%ld%ld", (long)time(NULL), (long)(rand() % 1000000));

    buf_init(&signbuf);
    buf_adds(&signbuf, appid);
    buf_add(&signbuf, text, textlen);
    buf_adds(&signbuf, salt);
    buf_adds(&signbuf, key);
    md5_hex(buf_cstr(&signbuf), signbuf.len, sign);
    buf_free(&signbuf);

    buf_init(&body);
    buf_adds(&body, "q=");
    url_encode(&body, text, textlen);
    buf_adds(&body, "&from=");
    url_encode(&body, from, strlen(from));
    buf_adds(&body, "&to=");
    url_encode(&body, to, strlen(to));
    buf_adds(&body, "&appid=");
    url_encode(&body, appid, strlen(appid));
    buf_adds(&body, "&salt=");
    url_encode(&body, salt, strlen(salt));
    buf_adds(&body, "&sign=");
    buf_adds(&body, sign);

    for (;;) {
        char code[32] = "";
        buf_init(&resp);
        err[0] = '\0';
        if (https_post(buf_cstr(&body), &resp, err, errcap) != 0) {
            buf_free(&resp);
            buf_free(&body);
            return 3;
        }
        if (get_scalar(buf_cstr(&resp), "error_code", code, sizeof(code)) == 0 && code[0]) {
            Buf emsg;
            buf_init(&emsg);
            get_string(buf_cstr(&resp), "error_msg", &emsg);
            buf_free(&resp);
            if (error_retryable(code) && tries < 3) {
                buf_free(&emsg);
                tries++;
                sleep(1);
                continue;
            }
            snprintf(err, errcap, "百度翻译错误 %s：%s（%s）", code, error_hint(code),
                     emsg.len ? buf_cstr(&emsg) : "-");
            buf_free(&emsg);
            buf_free(&body);
            return 2;
        }
        if (parse_trans_result(buf_cstr(&resp), res) != 0) {
            snprintf(err, errcap, "无法解析翻译响应");
            buf_free(&resp);
            buf_free(&body);
            return 2;
        }
        {
            Buf f, t;
            buf_init(&f);
            buf_init(&t);
            if (get_string(buf_cstr(&resp), "from", &f) == 0)
                snprintf(res->from, sizeof(res->from), "%s", buf_cstr(&f));
            if (get_string(buf_cstr(&resp), "to", &t) == 0)
                snprintf(res->to, sizeof(res->to), "%s", buf_cstr(&t));
            buf_free(&f);
            buf_free(&t);
        }
        buf_free(&resp);
        break;
    }
    buf_free(&body);
    return 0;
}

/* 将文本按行边界切块后翻译，结果合并到 out */
static int translate_text(const char *cfg_appid, const char *cfg_key, const char *text, size_t len,
                          const char *from, const char *to, TransResult *out,
                          char *err, size_t errcap) {
    size_t pos = 0;
    int chunks = 0;

    while (pos < len) {
        size_t limit = pos + MAX_CHUNK_BYTES;
        size_t end, last_nl = (size_t)-1;
        if (limit > len) limit = len;
        for (size_t p = pos; p < limit; p++) {
            if (text[p] == '\n') last_nl = p;
        }
        if (limit == len) {
            end = len;
        } else if (last_nl != (size_t)-1) {
            end = last_nl;
        } else {
            end = limit;
            while (end > pos && ((unsigned char)text[end] & 0xC0) == 0x80) end--;
            if (end == pos) end = limit;
        }
        /* 去掉块尾换行 */
        while (end > pos && (text[end - 1] == '\n' || text[end - 1] == '\r')) end--;

        if (end > pos) {
            TransResult one;
            trans_result_init(&one);
            int rc = api_translate(text + pos, end - pos, from, to, cfg_appid, cfg_key, &one, err, errcap);
            if (rc != 0) {
                trans_result_free(&one);
                return rc;
            }
            if (chunks > 0) {
                buf_addc(&out->dsts, '\n');
                buf_addc(&out->srcs, '\n');
            }
            buf_add(&out->dsts, buf_cstr(&one.dsts), one.dsts.len);
            buf_add(&out->srcs, buf_cstr(&one.srcs), one.srcs.len);
            if (one.from[0]) snprintf(out->from, sizeof(out->from), "%s", one.from);
            if (one.to[0]) snprintf(out->to, sizeof(out->to), "%s", one.to);
            trans_result_free(&one);
            chunks++;
            if (end < len) usleep(250 * 1000);
        }
        pos = end;
        while (pos < len && (text[pos] == '\n' || text[pos] == '\r')) pos++;
    }
    if (chunks == 0) {
        buf_adds(&out->dsts, "");
        buf_adds(&out->srcs, "");
    }
    if (!out->from[0]) snprintf(out->from, sizeof(out->from), "%s", from);
    if (!out->to[0]) snprintf(out->to, sizeof(out->to), "%s", to);
    return 0;
}

/* ------------------------------------------------------------------ */
/* 配置                                                                */
/* ------------------------------------------------------------------ */
typedef struct {
    char appid[256];
    char key[256];
    char target[32];
    char source[32];
    char path[1024];
} Config;

static void config_default_path(char *out, size_t cap) {
    const char *env = getenv("OM_BAIDU_CONF");
    if (env && *env) {
        snprintf(out, cap, "%s", env);
        return;
    }
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(out, cap, "%s/.config/om-baidu/config.json", home);
        return;
    }
    snprintf(out, cap, "%s", "/root/.om-baidu/config");
}

static void config_init(Config *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->appid, sizeof(c->appid), "%s", OM_BAIDU_DEFAULT_APPID);
    snprintf(c->key, sizeof(c->key), "%s", OM_BAIDU_DEFAULT_KEY);
    snprintf(c->target, sizeof(c->target), "zh");
    snprintf(c->source, sizeof(c->source), "auto");
    config_default_path(c->path, sizeof(c->path));
}

static void strip_quotes(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
    if (n >= 2 && ((s[0] == '\'' && s[n - 1] == '\'') || (s[0] == '"' && s[n - 1] == '"'))) {
        memmove(s, s + 1, n - 2);
        s[n - 2] = '\0';
    }
}

static void config_load(Config *c) {
    Buf raw;
    buf_init(&raw);
    if (read_file(c->path, &raw) != 0 || raw.len == 0) {
        buf_free(&raw);
        return;
    }
    {
        const char *s = buf_cstr(&raw);
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        if (*s == '{') {
            Buf v;
            buf_init(&v);
            if (get_string(s, "appid", &v) == 0 && v.len) snprintf(c->appid, sizeof(c->appid), "%s", buf_cstr(&v));
            v.len = 0;
            if (get_string(s, "key", &v) == 0 && v.len) snprintf(c->key, sizeof(c->key), "%s", buf_cstr(&v));
            v.len = 0;
            if (get_string(s, "secret", &v) == 0 && v.len) snprintf(c->key, sizeof(c->key), "%s", buf_cstr(&v));
            v.len = 0;
            if (get_string(s, "target", &v) == 0 && v.len) snprintf(c->target, sizeof(c->target), "%s", buf_cstr(&v));
            v.len = 0;
            if (get_string(s, "source", &v) == 0 && v.len) snprintf(c->source, sizeof(c->source), "%s", buf_cstr(&v));
            buf_free(&v);
        } else {
            /* 兼容旧的 shell 配置文件：APPID='...' */
            char *copy = strdup(s);
            char *line = strtok(copy, "\n");
            while (line) {
                char *eq = strchr(line, '=');
                if (eq) {
                    *eq = '\0';
                    char *k = line;
                    char *v = eq + 1;
                    while (*k == ' ' || *k == '\t') k++;
                    char *ke = k + strlen(k);
                    while (ke > k && (ke[-1] == ' ' || ke[-1] == '\t' || ke[-1] == '\r')) *--ke = '\0';
                    while (*v == ' ' || *v == '\t') v++;
                    strip_quotes(v);
                    if (!strcmp(k, "APPID")) snprintf(c->appid, sizeof(c->appid), "%s", v);
                    else if (!strcmp(k, "SECRET") || !strcmp(k, "KEY")) snprintf(c->key, sizeof(c->key), "%s", v);
                    else if (!strcmp(k, "TARGET")) snprintf(c->target, sizeof(c->target), "%s", v);
                    else if (!strcmp(k, "SOURCE")) snprintf(c->source, sizeof(c->source), "%s", v);
                }
                line = strtok(NULL, "\n");
            }
            free(copy);
        }
    }
    buf_free(&raw);
}

static int config_save(const Config *c) {
    Buf out;
    buf_init(&out);
    buf_adds(&out, "{\n  \"appid\": \"");
    json_escape(&out, c->appid, strlen(c->appid));
    buf_adds(&out, "\",\n  \"key\": \"");
    json_escape(&out, c->key, strlen(c->key));
    buf_adds(&out, "\",\n  \"target\": \"");
    json_escape(&out, c->target, strlen(c->target));
    buf_adds(&out, "\",\n  \"source\": \"");
    json_escape(&out, c->source, strlen(c->source));
    buf_adds(&out, "\"\n}\n");
    mkdir_p(dirname_of(c->path));
    int rc = write_file(c->path, buf_cstr(&out), out.len);
    buf_free(&out);
    if (rc == 0) chmod(c->path, 0600);
    return rc;
}

/* ------------------------------------------------------------------ */
/* 语种表                                                              */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *code;
    const char *zh;
} Lang;

static const Lang LANGS[] = {
    {"auto", "自动检测"}, {"zh", "简体中文"}, {"cht", "繁体中文"}, {"yue", "粤语"},
    {"wyw", "文言文"}, {"en", "英语"}, {"jp", "日语"}, {"kor", "韩语"},
    {"fra", "法语"}, {"spa", "西班牙语"}, {"th", "泰语"}, {"ara", "阿拉伯语"},
    {"ru", "俄语"}, {"pt", "葡萄牙语"}, {"de", "德语"}, {"it", "意大利语"},
    {"el", "希腊语"}, {"nl", "荷兰语"}, {"pl", "波兰语"}, {"bul", "保加利亚语"},
    {"est", "爱沙尼亚语"}, {"dan", "丹麦语"}, {"fin", "芬兰语"}, {"cs", "捷克语"},
    {"rom", "罗马尼亚语"}, {"slo", "斯洛文尼亚语"}, {"swe", "瑞典语"}, {"hu", "匈牙利语"},
    {"vie", "越南语"}, {"sr", "塞尔维亚语"}, {"hr", "克罗地亚语"}, {"may", "马来语"},
    {"mon", "蒙古语"}, {"bur", "缅甸语"}, {"nor", "挪威语"}, {"tr", "土耳其语"},
    {"ukr", "乌克兰语"}, {"heb", "希伯来语"}, {"tam", "泰米尔语"}, {"urd", "乌尔都语"},
    {"per", "波斯语"}, {"hi", "印地语"}, {"id", "印尼语"}, {"hkm", "高棉语"},
    {"lao", "老挝语"}, {"swa", "斯瓦希里语"}, {"fil", "菲律宾语"}, {"ben", "孟加拉语"},
    {"tel", "泰卢固语"}, {"mar", "马拉地语"}, {"kan", "卡纳达语"}, {"guj", "古吉拉特语"},
    {"pan", "旁遮普语"}, {"mal", "马拉雅拉姆语"}, {"aze", "阿塞拜疆语"}, {"amh", "阿姆哈拉语"},
    {"bel", "白俄罗斯语"}, {"bos", "波斯尼亚语"}, {"cat", "加泰罗尼亚语"}, {"epo", "世界语"},
    {"baq", "巴斯克语"}, {"geo", "格鲁吉亚语"}, {"glg", "加利西亚语"}, {"hau", "豪萨语"},
    {"ice", "冰岛语"}, {"gle", "爱尔兰语"}, {"kaz", "哈萨克语"}, {"kur", "库尔德语"},
    {"lat", "拉丁语"}, {"lav", "拉脱维亚语"}, {"lit", "立陶宛语"}, {"ltz", "卢森堡语"},
    {"mac", "马其顿语"}, {"mlt", "马耳他语"}, {"mao", "毛利语"}, {"nep", "尼泊尔语"},
    {"oci", "奥克语"}, {"pus", "普什图语"}, {"sin", "僧伽罗语"}, {"som", "索马里语"},
    {"alb", "阿尔巴尼亚语"}, {"uzb", "乌兹别克语"}, {"wel", "威尔士语"}, {"yor", "约鲁巴语"},
    {"zul", "祖鲁语"}, {"afr", "南非荷兰语"}, {"arm", "亚美尼亚语"}, {"asm", "阿萨姆语"},
    {"bak", "巴什基尔语"}, {"bre", "布列塔尼语"}, {"fij", "斐济语"}, {"fry", "弗里西语"},
    {"gla", "苏格兰盖尔语"}, {"hat", "海地克里奥尔语"}, {"haw", "夏威夷语"}, {"hmn", "苗语"},
    {"iku", "因纽特语"}, {"jav", "爪哇语"}, {"kok", "孔卡尼语"}, {"kir", "柯尔克孜语"},
    {"lin", "林加拉语"}, {"mg", "马拉加斯语"}, {"mah", "马绍尔语"}, {"ori", "奥里亚语"},
    {"que", "克丘亚语"}, {"roh", "罗曼什语"}, {"smo", "萨摩亚语"}, {"sna", "修纳语"},
    {"snd", "信德语"}, {"tgk", "塔吉克语"}, {"tat", "鞑靼语"}, {"tib", "藏语"},
    {"tir", "提格利尼亚语"}, {"ton", "汤加语"}, {"tso", "聪加语"}, {"tuk", "土库曼语"},
    {"twi", "契维语"}, {"uig", "维吾尔语"}, {"wol", "沃洛夫语"}, {"xho", "科萨语"},
    {"yid", "意第绪语"},
};

/* ------------------------------------------------------------------ */
/* 命令行                                                              */
/* ------------------------------------------------------------------ */
static void usage(FILE *fp) {
    fputs(
        "om-baidu — 百度翻译命令行（官方 API，原生版）\n"
        "\n"
        "用法：\n"
        "  om-baidu [选项] <文件>          翻译文件，结果保存为 原名.<目标语言>.txt\n"
        "  cat 文本.txt | om-baidu [选项]  从标准输入读取，打印译文到屏幕\n"
        "  om-baidu lang [--json]          列出支持的语种代码\n"
        "  om-baidu key set <APPID> <KEY>  写入本机配置文件\n"
        "  om-baidu key show               查看配置（密钥打码）\n"
        "  om-baidu key test               调用 API 测试当前配置\n"
        "  om-baidu config                 显示配置文件路径\n"
        "  om-baidu version                显示版本\n"
        "\n"
        "选项：\n"
        "  -f, --from <语言>    源语言（默认 auto），如 zh、en、jp\n"
        "  -t, --to   <语言>    目标语言（默认 zh），如 zh、en、jp\n"
        "  -a, --appid <APPID>  临时指定 APP ID\n"
        "  -k, --key   <KEY>    临时指定密钥\n"
        "  -c, --config <文件>  指定配置文件\n"
        "      --json           以 JSON 输出译文\n"
        "  -v, --version        显示版本\n"
        "  -h, --help           显示帮助\n"
        "\n"
        "示例：\n"
        "  om-baidu hello.txt\n"
        "  om-baidu -t en 说明.md\n"
        "  echo \"你好，世界\" | om-baidu -f zh -t en\n",
        fp);
}

static void print_version(void) {
    printf("om-baidu %s\n", OM_BAIDU_VERSION);
}

static int cmd_lang(int argc, char **argv) {
    int json = 0;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--json")) json = 1;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            fputs("用法：om-baidu lang [--json]\n列出百度翻译支持的语种代码。\n", stdout);
            return 0;
        }
    }
    size_t n = sizeof(LANGS) / sizeof(LANGS[0]);
    if (json) {
        Buf out;
        buf_init(&out);
        buf_adds(&out, "[");
        for (size_t i = 0; i < n; i++) {
            if (i) buf_adds(&out, ",");
            buf_adds(&out, "{\"code\":\"");
            buf_adds(&out, LANGS[i].code);
            buf_adds(&out, "\",\"name\":\"");
            json_escape(&out, LANGS[i].zh, strlen(LANGS[i].zh));
            buf_adds(&out, "\"}");
        }
        buf_adds(&out, "]\n");
        fputs(buf_cstr(&out), stdout);
        buf_free(&out);
    } else {
        for (size_t i = 0; i < n; i++) printf("%-6s %s\n", LANGS[i].code, LANGS[i].zh);
    }
    return 0;
}

static int cmd_key(int argc, char **argv, Config *cfg) {
    if (argc < 2) {
        fputs("用法：om-baidu key set <APPID> <KEY> | key show | key test\n", stderr);
        return 1;
    }
    if (!strcmp(argv[1], "set")) {
        if (argc < 4) {
            fputs("用法：om-baidu key set <APPID> <KEY>\n", stderr);
            return 1;
        }
        config_load(cfg);
        snprintf(cfg->appid, sizeof(cfg->appid), "%s", argv[2]);
        snprintf(cfg->key, sizeof(cfg->key), "%s", argv[3]);
        if (config_save(cfg) != 0) {
            fprintf(stderr, "✗ 无法写入配置文件：%s（%s）\n", cfg->path, strerror(errno));
            return 1;
        }
        printf("✓ 已保存到 %s\n", cfg->path);
        return 0;
    }
    if (!strcmp(argv[1], "show")) {
        config_load(cfg);
        size_t kl = strlen(cfg->key);
        char masked[64];
        if (kl <= 8) {
            snprintf(masked, sizeof(masked), "%s", kl ? "********" : "(空)");
        } else {
            snprintf(masked, sizeof(masked), "%.4s…%.4s", cfg->key, cfg->key + kl - 4);
        }
        printf("配置文件：%s\n", cfg->path);
        printf("APP ID  ：%s\n", cfg->appid[0] ? cfg->appid : "(空)");
        printf("密钥    ：%s\n", masked);
        printf("默认目标：%s\n", cfg->target);
        printf("默认源  ：%s\n", cfg->source);
        return 0;
    }
    if (!strcmp(argv[1], "test")) {
        TransResult res;
        char err[512] = "";
        config_load(cfg);
        if (!cfg->appid[0] || !cfg->key[0]) {
            fputs("✗ 未配置 APP ID 或密钥。请先运行：om-baidu key set <APPID> <KEY>\n", stderr);
            return 1;
        }
        trans_result_init(&res);
        int rc = translate_text(cfg->appid, cfg->key, "hello", 5, "auto", "zh", &res, err, sizeof(err));
        if (rc != 0) {
            fprintf(stderr, "✗ %s\n", err);
            trans_result_free(&res);
            return rc;
        }
        printf("✓ 连接成功：hello → %s（%s → %s）\n", buf_cstr(&res.dsts), res.from, res.to);
        trans_result_free(&res);
        return 0;
    }
    fprintf(stderr, "未知子命令：key %s\n", argv[1]);
    return 1;
}

int main(int argc, char **argv) {
    Config cfg;
    int json = 0;
    int have_file = 0;
    const char *file = NULL;
    int text_mode = 0;
    Buf cli_appid, cli_key, cli_from, cli_to;
    int i;

    config_init(&cfg);
    buf_init(&cli_appid);
    buf_init(&cli_key);
    buf_init(&cli_from);
    buf_init(&cli_to);

    srand((unsigned)time(NULL) ^ (unsigned)getpid());

    /* 子命令：只在不是现有文件时识别 */
    if (argc >= 2) {
        const char *a = argv[1];
        int is_file = access(a, F_OK) == 0;
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(stdout); return 0; }
        if (!strcmp(a, "-v") || !strcmp(a, "--version")) { print_version(); return 0; }
        if (!is_file && !strcmp(a, "version")) { print_version(); return 0; }
        if (!is_file && !strcmp(a, "lang")) return cmd_lang(argc - 2, argv + 2);
        if (!is_file && !strcmp(a, "key")) return cmd_key(argc - 1, argv + 1, &cfg);
        if (!is_file && !strcmp(a, "config")) {
            config_default_path(cfg.path, sizeof(cfg.path));
            printf("%s\n", cfg.path);
            return 0;
        }
    }

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-f") || !strcmp(a, "--from")) {
            if (i + 1 >= argc) { fputs("✗ 选项 -f 需要一个参数\n", stderr); return 1; }
            cli_from.len = 0; buf_adds(&cli_from, argv[++i]);
        } else if (!strcmp(a, "-t") || !strcmp(a, "--to")) {
            if (i + 1 >= argc) { fputs("✗ 选项 -t 需要一个参数\n", stderr); return 1; }
            cli_to.len = 0; buf_adds(&cli_to, argv[++i]);
        } else if (!strcmp(a, "-a") || !strcmp(a, "--appid")) {
            if (i + 1 >= argc) { fputs("✗ 选项 -a 需要一个参数\n", stderr); return 1; }
            cli_appid.len = 0; buf_adds(&cli_appid, argv[++i]);
        } else if (!strcmp(a, "-k") || !strcmp(a, "--key")) {
            if (i + 1 >= argc) { fputs("✗ 选项 -k 需要一个参数\n", stderr); return 1; }
            cli_key.len = 0; buf_adds(&cli_key, argv[++i]);
        } else if (!strcmp(a, "-c") || !strcmp(a, "--config")) {
            if (i + 1 >= argc) { fputs("✗ 选项 -c 需要一个参数\n", stderr); return 1; }
            snprintf(cfg.path, sizeof(cfg.path), "%s", argv[++i]);
        } else if (!strcmp(a, "--json")) {
            json = 1;
        } else if (!strcmp(a, "-v") || !strcmp(a, "--version")) {
            print_version(); return 0;
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout); return 0;
        } else if (!strcmp(a, "--")) {
            if (i + 1 < argc) { file = argv[++i]; have_file = 1; }
        } else if (!strcmp(a, "-")) {
            text_mode = 1;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "✗ 未知选项：%s（用 -h 查看用法）\n", a);
            return 1;
        } else {
            if (!have_file) { file = a; have_file = 1; }
        }
    }
    (void)text_mode;

    /* 读配置，再叠加环境变量与命令行参数 */
    config_load(&cfg);
    {
        const char *e;
        if ((e = getenv("BAIDU_APPID")) && *e) snprintf(cfg.appid, sizeof(cfg.appid), "%s", e);
        if ((e = getenv("BAIDU_KEY")) && *e) snprintf(cfg.key, sizeof(cfg.key), "%s", e);
        if ((e = getenv("BAIDU_TARGET")) && *e) snprintf(cfg.target, sizeof(cfg.target), "%s", e);
        if ((e = getenv("BAIDU_SOURCE")) && *e) snprintf(cfg.source, sizeof(cfg.source), "%s", e);
    }
    if (cli_appid.len) snprintf(cfg.appid, sizeof(cfg.appid), "%s", buf_cstr(&cli_appid));
    if (cli_key.len) snprintf(cfg.key, sizeof(cfg.key), "%s", buf_cstr(&cli_key));
    if (cli_from.len) snprintf(cfg.source, sizeof(cfg.source), "%s", buf_cstr(&cli_from));
    if (cli_to.len) snprintf(cfg.target, sizeof(cfg.target), "%s", buf_cstr(&cli_to));
    buf_free(&cli_appid); buf_free(&cli_key); buf_free(&cli_from); buf_free(&cli_to);

    if (!cfg.appid[0] || !cfg.key[0]) {
        fputs("✗ 百度翻译未配置：请先运行 om-baidu key set <APPID> <KEY>，"
              "或在插件设置中填写 APP ID 与密钥。\n", stderr);
        return 1;
    }

    Buf input;
    buf_init(&input);
    if (have_file) {
        if (access(file, F_OK) != 0) {
            fprintf(stderr, "✗ 找不到文件：%s\n", file);
            return 1;
        }
        if (read_file(file, &input) != 0) {
            fprintf(stderr, "✗ 无法读取文件：%s（%s）\n", file, strerror(errno));
            return 1;
        }
    } else {
        char tmp[8192];
        size_t n;
        while ((n = fread(tmp, 1, sizeof(tmp), stdin)) > 0) buf_add(&input, tmp, n);
    }
    if (input.len == 0) {
        fputs("✗ 没有可翻译的文本。\n", stderr);
        buf_free(&input);
        return 1;
    }

    TransResult res;
    char err[512] = "";
    trans_result_init(&res);
    int rc = translate_text(cfg.appid, cfg.key, buf_cstr(&input), input.len,
                            cfg.source, cfg.target, &res, err, sizeof(err));
    if (rc != 0) {
        fprintf(stderr, "✗ %s\n", err);
        trans_result_free(&res);
        buf_free(&input);
        return rc;
    }
    buf_free(&input);

    if (json) {
        Buf out;
        buf_init(&out);
        buf_adds(&out, "{\"from\":\"");
        json_escape(&out, res.from, strlen(res.from));
        buf_adds(&out, "\",\"to\":\"");
        json_escape(&out, res.to, strlen(res.to));
        buf_adds(&out, "\",\"trans_result\":[");
        {
            /* 逐条输出 src/dst */
            size_t i2 = 0, idx = 0;
            for (;;) {
                size_t j = i2;
                while (j < res.dsts.len && res.dsts.p[j] != '\n') j++;
                if (idx) buf_adds(&out, ",");
                buf_adds(&out, "{\"src\":\"");
                {
                    size_t s2 = 0, si = 0;
                    /* 取对应的 src 行 */
                    while (si < idx) {
                        while (s2 < res.srcs.len && res.srcs.p[s2] != '\n') s2++;
                        if (s2 < res.srcs.len) s2++;
                        si++;
                    }
                    size_t sj = s2;
                    while (sj < res.srcs.len && res.srcs.p[sj] != '\n') sj++;
                    json_escape(&out, res.srcs.p ? res.srcs.p + s2 : "", sj - s2);
                }
                buf_adds(&out, "\",\"dst\":\"");
                json_escape(&out, res.dsts.p + i2, j - i2);
                buf_adds(&out, "\"}");
                idx++;
                if (j >= res.dsts.len) break;
                i2 = j + 1;
            }
        }
        buf_adds(&out, "]}\n");
        fputs(buf_cstr(&out), stdout);
        buf_free(&out);
        trans_result_free(&res);
        return 0;
    }

    if (have_file) {
        const char *base = basename_of(file);
        char stem[512];
        const char *dot = strrchr(base, '.');
        size_t sl = dot ? (size_t)(dot - base) : strlen(base);
        if (sl >= sizeof(stem)) sl = sizeof(stem) - 1;
        memcpy(stem, base, sl);
        stem[sl] = '\0';
        if (!stem[0]) snprintf(stem, sizeof(stem), "%s", base);
        {
            char outpath[1536];
            int n = 2;
            snprintf(outpath, sizeof(outpath), "%s/%s.%s.txt", dirname_of(file), stem, cfg.target);
            while (access(outpath, F_OK) == 0 && n < 1000) {
                snprintf(outpath, sizeof(outpath), "%s/%s.%s (%d).txt", dirname_of(file), stem, cfg.target, n);
                n++;
            }
            {
                Buf w;
                buf_init(&w);
                buf_add(&w, res.dsts.p ? res.dsts.p : "", res.dsts.len);
                buf_addc(&w, '\n');
                if (write_file(outpath, buf_cstr(&w), w.len) != 0) {
                    fprintf(stderr, "✗ 无法写入：%s（%s）\n", outpath, strerror(errno));
                    buf_free(&w);
                    trans_result_free(&res);
                    return 1;
                }
                buf_free(&w);
            }
            printf("✓ 已保存：%s\n", outpath);
            fputs(res.dsts.p ? res.dsts.p : "", stdout);
            fputc('\n', stdout);
        }
    } else {
        fputs(res.dsts.p ? res.dsts.p : "", stdout);
        fputc('\n', stdout);
    }
    trans_result_free(&res);
    return 0;
}
