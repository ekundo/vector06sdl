/* Модель канала для проверки программ «Вектора» (tools/test_setup.py,
 * tools/test_term.py) и для эмулятора: настоящий vchan.c и modem.c, а вместо
 * ПЛИС — две очереди по 16 байт, как в hdl/vchan.v, и плата в памяти.
 * Собирается в разделяемую библиотеку и зовётся из питона. Эмулятор 8080
 * дёргает sim_in/sim_out на IN/OUT портов 28h-2Dh, а sim_esp — опрос ESP. */

#include "vchan.h"
#include "board.h"
#include "combo.h"
#include "modem.h"
#include <time.h>
#include <stdlib.h>

/* Палитра машины и регистр квазидиска 10h — для ответа на DIAG. Стенды
 * берут заглушки, эмулятор (v06x, ветка combolite) ставит свои крюки. */
static int stub_palette(uint8_t pal[SCR_PAL_BYTES])
{
    int i;
    for (i = 0; i < SCR_PAL_BYTES; i++) pal[i] = (uint8_t)(0x10 + i);
    return 0;
}
static uint8_t stub_kvaz(void) { return 0x23; }
int     (*sim_palette)(uint8_t pal[SCR_PAL_BYTES]) = stub_palette;
uint8_t (*sim_kvaz)(void) = stub_kvaz;

int     board_palette(uint8_t pal[SCR_PAL_BYTES]) { return sim_palette(pal); }
uint8_t combo_diag(uint8_t sel) { (void)sel; return sim_kvaz(); }

#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------------- плата */
static board_settings_t cur = BOARD_SETTINGS_DEFAULT;
int sim_saves;
void sim_set_boot(int v) { cur.boot = (uint8_t)v; }     /* для tools/test_setup.py: начальное состояние платы без записи */

/* Порядок загрузки, как board.c: без повторов, после первого BD_NONE одни BD_NONE. */
static int boot_order_ok(const uint8_t *o)
{
    unsigned seen = 0;
    int i, end = 0;

    for (i = 0; i < 7; i++) {
        if (o[i] == BD_NONE) { end = 1; continue; }
        if (end || o[i] >= BD_COUNT || (seen & (1u << o[i]))) return 0;
        seen |= 1u << o[i];
    }
    return 1;
}

int board_settings_valid(const board_settings_t *s)
{
    int i;

    for (i = 0; i < (int)sizeof s->keymap; i++)
        if (!BD_KEY_OK(s->keymap[i])) return 0;
    return !(s->dev_off & ~DEV_MASK) && s->fdc_rdy <= 2 && s->fdc_pc <= 0x1F
        && s->vga60 <= 2 && s->vi53_off <= 1 && s->boot <= BOOT_VVOD
        && s->fdd_cable <= 3 && s->autostart <= 1 && s->cpy_off <= 1 && s->mouse_left <= 1
        && (s->vol[0] | s->vol[1] | s->vol[2] | s->vol[3] | s->vol[4] | s->vol[5] | s->vol[6] | s->vol[7]) <= 15
        && boot_order_ok(s->boot_order);
}
void    board_get(board_settings_t *out) { *out = cur; }
int     board_set(const board_settings_t *s)
{
    if (!board_settings_valid(s)) return -1;
    cur = *s; sim_saves++;
    return 0;
}
int     board_present(void)   { return 1; }
uint8_t board_features(void)  { return 0xBF; }
uint8_t board_features2(void) { return 0x0B; }

/* ---------------------------------------------------------- проигрыватель */
/* Папка music — настоящая папка на маке (sim_music_root) и настоящий
 * music.c: текущая папка, списки, очередь «подряд» — как в pcm4.c. Сам
 * проигрыватель (порт 3Ch) — модель в питоне (tools/test_mp3.py): почту
 * платы он получает через sim_pcm_cmd, о себе сообщает sim_pcm_now и
 * счётчиком sim_pcm_serial (pcm_cmd_serial на плате). music.c включён
 * сюда, а не отдельным файлом: стенды (test_setup, test_term) и эмулятор
 * собирают канал из vchan_sim.c и vchan.c. По умолчанию папки нет. */
#define MUSIC_ROOT_MAX 512
#include "music.c"

void (*sim_pcm_cmd)(int c);
unsigned long sim_pcm_serial;
static int sim_now, sim_vol = 16, sim_root;
int sim_scans;                          /* сколько раз папку читали */

void sim_music_root(const char *p) { music_root(p); sim_root = 1; }
void sim_pcm_now(int trk, int vol) { sim_now = trk; sim_vol = vol; }
/* Модель проигрывателя открывает дорожку n: полный путь, как у pcm4.c. */
int  sim_track_path(int n, char *out, int max) { return music_track_path(n, out, max); }

static void trk_only(void *c, const char *name, int dir)
{
    void (**fn)(void *, const char *) = c;
    if (!dir) (*fn)(0, name);
}
int pcm4_tracks(void (*fn)(void *ctx, const char *name), void *ctx)
{
    int nf, nt;
    (void)ctx;
    sim_scans++;
    if (!sim_root || music_list(trk_only, &fn, &nf, &nt) < 0) return -1;
    return nt;
}
int pcm4_now(int *vol) { *vol = sim_vol; return sim_now; }

int pcm4_cd(int act, int i)
{
    if (act == 1) return music_enter(i);
    if (act == 2) return music_up();
    if (act == 3) music_home();
    return 0;
}
int pcm4_list(void (*fn)(void *ctx, const char *name, int dir), void *ctx, int *nf, int *nt,
              int *depth, char *cwd, int max)
{
    sim_scans++;
    *depth = music_depth();
    snprintf(cwd, (size_t)max, "%s", music_cwd());
    if (!sim_root) { *nf = *nt = 0; return -1; }
    return music_list(fn, ctx, nf, nt);
}
int pcm4_play(int n, int m)
{
    int c = music_play(n, m);
    if (c < 0 || !sim_pcm_cmd) return -1;
    sim_pcm_cmd(c);
    music_issued(sim_pcm_serial);
    return 0;
}
void pcm4_mode(int m) { music_mode(m); }
int pcm4_playing(int *here, unsigned *chg, int *mode, int *seq, int *vol, char *path, int max)
{
    *here = music_now_here(); *chg = music_changes(); *mode = music_get_mode();
    *seq = music_seq_on(); *vol = sim_vol;
    music_now_path(path, max);
    return sim_now;
}

/* Виток очереди, как mus_step в pcm4.c. */
static void sim_queue(void)
{
    int c = music_poll(sim_now != 0, sim_pcm_serial);
    if (c > 0 && sim_pcm_cmd) {
        sim_pcm_cmd(c);
        music_issued(sim_pcm_serial);
    }
}

/* ---------------------------------------------------------- настройка rev5 */
/* Числа, имена образов и их списки, как hdd_esp.c, — для tools/test_setup.py
 * (настройка платы с «Вектора», doc/SETUP.md). sim_rev5 = 0 — платы без rev5:
 * числа -1, STRGET/STRSET/FILE — VS_OP, как слабые заглушки vchan.c.
 * setup_enter и setup_leave только считают вызовы. */
int sim_rev5;
int sim_setup_enters, sim_setup_leaves;
static int  r5n[7] = { 0, 0, 0, 0, 0, 0, 0 };         /* kd_vvod, kd_save (маски дисков), vfd_letter, dav_on, mouse_off, lang, pcm_off */
static char r5s[4][32] = { "", "", "", "" };
static char r5l[5][1024][32];                    /* списки: 0 — .edd, 1 — .fdd, 2 — сети Wi-Fi, 3 — файлы клавиш, 4 — часовые пояса */
static int  r5c[5];
static char sim_tz[32];                          /* метка часового пояса (STRGET/STRSET 18) */
static char kfile[BD_FILES][32] = { "TEST.COM" };  /* слоты файлов клавиш: STRGET/STRSET 13.. */
static char wf_ssid[33], wf_pass[64];           /* Wi-Fi: заданное, ждёт WIFI */
static int  wf_have, wf_plen;
char sim_wifi_ssid[33], sim_wifi_pass[64];      /* что «сохранила» плата (WIFI) */
int  sim_wifi_applies;
/* WebDAV и ключ морды из настройки: что «сохранила» плата (DAV, KEY) */
static char dv_u[32], dv_p[64], ky[33];
static int  dv_plen, dv_uset, dv_pset, ky_len;
char sim_dav_user[32], sim_dav_pass[64], sim_key[33];
int  sim_dav_applies, sim_key_applies;
const char *sim_key_salt = "0123456789abcdef";

void sim_r5_clear(void) { r5c[0] = r5c[1] = r5c[2] = r5c[3] = r5c[4] = 0; sim_tz[0] = 0; }
const char *sim_r5_tz(void) { return sim_tz; }
void sim_r5_settz(const char *s) { snprintf(sim_tz, sizeof sim_tz, "%s", s); }
const char *sim_kfile(int i) { return kfile[i]; }
void sim_r5_list(int kind, const char *name) { if (r5c[kind] < 1024) snprintf(r5l[kind][r5c[kind]++], 32, "%s", name); }
int  sim_r5_num(int id) { return r5n[id]; }
void sim_r5_setnum(int id, int v) { r5n[id] = v; }
const char *sim_r5_str(int id) { return r5s[id]; }
void sim_r5_setstr(int id, const char *s) { snprintf(r5s[id], 32, "%s", s); }
int rev5_dav_apply(void)
{
    if (!dv_uset || !dv_pset || !dv_u[0] || !dv_p[0]) return -1;
    memcpy(sim_dav_user, dv_u, sizeof sim_dav_user); memcpy(sim_dav_pass, dv_p, sizeof sim_dav_pass);
    dv_uset = dv_pset = 0; dv_plen = 0; sim_dav_applies++;
    return 0;
}
int rev5_key_apply(void)
{
    if (ky_len != 32) return -1;
    memcpy(sim_key, ky, sizeof sim_key); ky_len = 0; sim_key_applies++;
    return 0;
}
__attribute__((weak)) void setup_enter(void) { sim_setup_enters++; }
__attribute__((weak)) int  setup_enter_file(int slot) { (void)slot; sim_setup_enters++; return 0; }
__attribute__((weak)) void setup_leave(void) { sim_setup_leaves++; }

int rev5_num_get(int id) { return sim_rev5 && id >= 0 && id < 7 ? r5n[id] : -1; }
int rev5_num_set(int id, int v)
{
    if (!sim_rev5 || id < 0 || id > 6 || v < 0 || v > (id == 2 ? 2 : id < 2 ? 3 : 1)) return -1;
    r5n[id] = v;
    return 0;
}
int rev5_str_get(int id, char *out, int max)
{
    int l;
    if (sim_rev5 && id == 18) {
        l = (int)strlen(sim_tz);
        if (l > max) l = max;
        memcpy(out, sim_tz, (size_t)l);
        return l;
    }
    if (sim_rev5 && id >= 13 && id < 13 + BD_FILES) {
        l = (int)strlen(kfile[id - 13]);
        if (l > max) l = max;
        memcpy(out, kfile[id - 13], (size_t)l);
        return l;
    }
    if (sim_rev5 && id >= 7 && id <= 12) {          /* WebDAV: имя; пароль и ключ пусты; соль */
        const char *s = id == 7 ? (dv_uset ? dv_u : sim_dav_user) : id == 12 ? sim_key_salt : "";
        l = (int)strlen(s);
        if (l > max) l = max;
        memcpy(out, s, (size_t)l);
        return l;
    }
    if (sim_rev5 && id >= 4 && id <= 6) {          /* Wi-Fi: имя — заданное или сохранённое, пароль пуст */
        const char *s = id != 4 ? "" : wf_have ? wf_ssid : sim_wifi_ssid;
        l = (int)strlen(s);
        if (l > max) l = max;
        memcpy(out, s, (size_t)l);
        return l;
    }
    if (!sim_rev5 || id < 0 || id > 3) return -1;
    l = (int)strlen(r5s[id]);
    if (l > max) l = max;
    memcpy(out, r5s[id], (size_t)l);
    return l;
}
int rev5_str_set(int id, const char *name, int len)
{
    const char *ext = id < 2 ? ".edd" : ".fdd";
    int i;
    if (sim_rev5 && id == 18) {
        for (i = 0; i < r5c[4]; i++)
            if ((int)strlen(r5l[4][i]) == len && !memcmp(r5l[4][i], name, (size_t)len)) {
                memcpy(sim_tz, name, (size_t)len); sim_tz[len] = 0;
                return 0;
            }
        return -1;
    }
    if (sim_rev5 && id >= 13 && id < 13 + BD_FILES) {
        if (len < 0 || len > 30) return -1;
        memcpy(kfile[id - 13], name, (size_t)len);
        kfile[id - 13][len] = 0;
        return 0;
    }
    if (sim_rev5 && id == 7) {
        if (len < 1 || len > 31) return -1;
        memcpy(dv_u, name, (size_t)len); dv_u[len] = 0; dv_uset = 1;
        return 0;
    }
    if (sim_rev5 && (id == 8 || id == 9)) {
        if (len < 0) return -1;
        if (id == 8) dv_plen = 0;
        if (dv_plen + len > 63) return -1;
        memcpy(dv_p + dv_plen, name, (size_t)len);
        dv_plen += len; dv_p[dv_plen] = 0; dv_pset = 1;
        return 0;
    }
    if (sim_rev5 && (id == 10 || id == 11)) {
        if (len < 0) return -1;
        if (id == 10) ky_len = 0;
        if (ky_len + len > 32) return -1;
        memcpy(ky + ky_len, name, (size_t)len);
        ky_len += len; ky[ky_len] = 0;
        return 0;
    }
    if (sim_rev5 && id >= 4 && id <= 6) {
        if (len < 0 || (id == 4 && (len < 1 || len > 32))) return -1;
        if (id == 4) { memcpy(wf_ssid, name, (size_t)len); wf_ssid[len] = 0; wf_have = 1; wf_plen = 0; wf_pass[0] = 0; return 0; }
        if (id == 5) wf_plen = 0;
        if (wf_plen + len > 63) return -1;
        memcpy(wf_pass + wf_plen, name, (size_t)len);
        wf_plen += len;
        wf_pass[wf_plen] = 0;
        return 0;
    }
    if (!sim_rev5 || id < 0 || id > 3 || len < 0 || len >= 29) return -1;
    for (i = 0; i < len; i++) if (name[i] == '/') return -1;
    if (len && (len < 5 || strncmp(name + len - 4, ext, 4))) return -1;
    memcpy(r5s[id], name, (size_t)len);
    r5s[id][len] = 0;
    return 0;
}
void rev5_file_rescan(int kind) { (void)kind; }
int rev5_wifi_apply(void)
{
    if (!wf_have) return -1;
    memcpy(sim_wifi_ssid, wf_ssid, sizeof sim_wifi_ssid);
    memcpy(sim_wifi_pass, wf_pass, sizeof sim_wifi_pass);
    wf_have = 0; wf_plen = 0; wf_pass[0] = 0;
    sim_wifi_applies++;
    return 0;
}
/* VDISK: дискеты винта — образы fdd/ по алфавиту, как у платы (rev5_file_name kind 1) */
int rev5_vdisk_set(int n)
{
    if (n < 1 || n > r5c[1]) return -1;
    return rev5_str_set(3, r5l[1][n - 1], (int)strlen(r5l[1][n - 1]));
}
int rev5_vdisk_get(void)
{
    int i;
    for (i = 0; i < r5c[1]; i++) if (r5s[3][0] && !strcmp(r5s[3], r5l[1][i])) return i + 1;
    return 0;
}
int rev5_file_count(int kind) { return sim_rev5 ? r5c[kind] : -1; }
int rev5_file_name(int kind, int i, char *out, int max)
{
    int l;
    if (!sim_rev5 || i < 0 || i >= r5c[kind]) return -1;
    l = (int)strlen(r5l[kind][i]);
    if (l > max) l = max;
    memcpy(out, r5l[kind][i], (size_t)l);
    return l;
}

/* Настройки платы целиком, для проверок из питона. */
int sim_mixvol(int i) { return cur.vol[i]; }
int sim_border(int i) { return cur.boot_order[i]; }
int sim_keymap(int i) { return cur.keymap[i]; }
/* TIME (vchan.h): время компьютера в его поясе, как у платы с отработавшим SNTP */
int clock_time_bytes(uint8_t out[7])
{
    time_t now = time(NULL);
    struct tm t;
    const char *fx = getenv("COMBOLITE_TIME");   /* «ЧЧ:ММ:СС» — постоянное время для стендов, «none» — времени нет */
    int hh, mm, ss;

    if (fx && !strcmp(fx, "none")) return 0;
    if (!localtime_r(&now, &t)) return 0;
    if (fx && sscanf(fx, "%d:%d:%d", &hh, &mm, &ss) == 3 && hh >= 0 && hh < 24 && mm >= 0 && mm < 60 && ss >= 0 && ss < 60) {
        t.tm_year = 2026 - 1900; t.tm_mon = 11; t.tm_mday = 22; t.tm_wday = 2;   /* 22.12.2026, вторник */
        t.tm_hour = hh; t.tm_min = mm; t.tm_sec = ss;
    }
    out[0] = (uint8_t)((t.tm_year + 1900 - 2000) % 100);
    out[1] = (uint8_t)(t.tm_mon + 1);
    out[2] = (uint8_t)t.tm_mday;
    out[3] = (uint8_t)t.tm_hour;
    out[4] = (uint8_t)t.tm_min;
    out[5] = (uint8_t)t.tm_sec;
    out[6] = (uint8_t)(t.tm_wday == 0 ? 7 : t.tm_wday);
    return 1;
}
int sim_mouse_left(void) { return cur.mouse_left; }

/* Поле настроек по номеру vchan.h, для проверок из питона. */
int sim_field(int id)
{
    switch (id) {
    case VF_DEV_OFF:   return cur.dev_off;
    case VF_FDC_RDY:   return cur.fdc_rdy;
    case VF_FDC_PC:    return cur.fdc_pc;
    case VF_VGA60:     return cur.vga60;
    case VF_VI53_OFF:  return cur.vi53_off;
    case VF_BOOT:      return cur.boot;
    case VF_FDD_CABLE: return cur.fdd_cable;
    case VF_AUTOSTART: return cur.autostart;
    case VF_CPY_OFF:   return cur.cpy_off;
    default:           return -1;
    }
}

/* ---------------------------------------------------------- ПЛИС */
/* Как hdl/vchan.v: подмножество UART 16550 с базой 28h, очереди по CHAN_DEPTH
 * байт, ESP видит только «пусто». */
#define Q CHAN_DEPTH
static uint8_t v2e[16], e2v[16];
static int v2e_r, v2e_n, e2v_r, e2v_n, flushed, polled, dlab;
int sim_esp_on = 1;                 /* 0 — ESP молчит, LSR = 00h */

static void flush(void) { v2e_r = v2e_n = e2v_r = e2v_n = 0; flushed = 1; }

int sim_in(int port)
{
    uint8_t b;
    if (port == 0x2D)               /* LSR: DR, THRE, TEMT */
        return polled ? ((v2e_n == 0 ? 0x40 : 0) | (v2e_n < Q ? 0x20 : 0) | (e2v_n ? 1 : 0)) : 0x00;
    if (port == 0x28 && !dlab) {
        if (!e2v_n) return 0;
        b = e2v[e2v_r]; e2v_r = (e2v_r + 1) & 15; e2v_n--;
        return b;
    }
    return 0xFF;                    /* прочее не отвечает: пустая шина */
}

void sim_out(int port, int val)
{
    if (port == 0x28 && !dlab && v2e_n < Q) { v2e[(v2e_r + v2e_n) & 15] = (uint8_t)val; v2e_n++; }
    if (port == 0x2A && (val & 6)) flush();
    if (port == 0x2B) dlab = (val >> 7) & 1;
}

int combo_chan_read(uint8_t *buf, int max, int *free, int *fl)
{
    int n = v2e_n, i;
    if (n > max) n = max;
    for (i = 0; i < n; i++) { buf[i] = v2e[v2e_r]; v2e_r = (v2e_r + 1) & 15; v2e_n--; }
    *free = e2v_n ? 0 : Q; *fl = flushed; flushed = 0;
    return n;
}

void combo_chan_write(const uint8_t *buf, int n)
{
    int i;
    for (i = 0; i < n && e2v_n < Q; i++) { e2v[(e2v_r + e2v_n) & 15] = buf[i]; e2v_n++; }
}

void sim_esp(unsigned now_ms)
{
    if (!sim_esp_on) return;
    polled = 1;
    modem_poll(now_ms);
    vchan_poll(now_ms);
    sim_queue();
}

/* Модем — до первого опроса. */
void sim_init(void) { modem_init(); }
