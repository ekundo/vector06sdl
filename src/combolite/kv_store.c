#include "kv_store.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH_MAX_KV 640

int kv_name(const char *s, int len, char *out)
{
    int i, slash = 0;
    char prev = '/';                    /* край имени: точка и «/» здесь не годятся */

    if (len < 3 || len > KV_NAME) return KV_ENAME;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c == '/' || c == '.') {
            if (prev == '/' || prev == '.' || (c == '/' && slash++)) return KV_ENAME;
        }
        else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return KV_ENAME;
        out[i] = prev = c;
    }
    out[len] = 0;
    return slash && prev != '/' && prev != '.' ? 0 : KV_ENAME;
}

static int path(char *p, const char *root, const char *name, const char *ext)
{
    return snprintf(p, PATH_MAX_KV, "%s/%s%s", root, name, ext) < PATH_MAX_KV ? 0 : -1;
}

int kv_read(const char *root, const char *name, uint8_t *buf)
{
    char p[PATH_MAX_KV];
    FILE *f;
    int n, bad;

    if (path(p, root, name, "")) return KV_ENAME;
    f = fopen(p, "rb");
    if (!f && errno == ENOENT) {        /* выключили между удалением старого и переименованием нового */
        if (path(p, root, name, "~")) return KV_ENAME;
        f = fopen(p, "rb");
        if (!f && errno == ENOENT) return KV_ENONE;
    }
    if (!f) return KV_EIO;
    n = (int)fread(buf, 1, KV_MAX, f);
    bad = ferror(f);
    fclose(f);
    return bad ? KV_EIO : n;
}

int kv_write(const char *root, const char *name, const uint8_t *buf, int len)
{
    char p[PATH_MAX_KV], t[PATH_MAX_KV];
    FILE *f;
    int ok;

    if (len < 0 || len > KV_MAX || path(p, root, name, "") || path(t, root, name, "~")) return KV_ENAME;
    mkdir(root, 0777);
    *strrchr(p, '/') = 0;
    mkdir(p, 0777);
    path(p, root, name, "");
    f = fopen(t, "wb");
    if (!f) return KV_EIO;
    ok = fwrite(buf, 1, (size_t)len, f) == (size_t)len;
    if (fclose(f) != 0) ok = 0;
    if (!ok) { remove(t); return KV_EIO; }
    remove(p);                          /* FatFs поверх имеющегося не переименовывает */
    return rename(t, p) == 0 ? 0 : KV_EIO;
}

int kv_del(const char *root, const char *name)
{
    char p[PATH_MAX_KV], t[PATH_MAX_KV];
    int a, b;

    if (path(p, root, name, "") || path(t, root, name, "~")) return KV_ENAME;
    b = remove(t);                      /* сперва временный: иначе чтение нашло бы его */
    a = remove(p);
    return a == 0 || b == 0 ? 0 : errno == ENOENT ? KV_ENONE : KV_EIO;
}
