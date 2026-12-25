/* Плата ComboLite rev5 в эмуляторе: см. setuphost.h. */

#include "setuphost.h"

#include "board.h"
#include "setup_img.h"
#include "vchan.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Из setup_blobs.c (sync.sh): SETUP.COM и BOOTSq.bin репозитория платы. */
extern const unsigned char bh_setup_com[];
extern const unsigned int  bh_setup_com_len;
extern const unsigned char bh_bootsq[];
extern const unsigned int  bh_bootsq_len;
extern const unsigned char bh_test_com[];     /* TEST.COM: файл слота 0 по умолчанию, пока его нет в папке rom */
extern const unsigned int  bh_test_com_len;
extern const char *sim_kfile(int slot);

/* Из vchan_sim.c. */
extern int sim_rev5;
extern void sim_r5_clear(void);
extern void sim_r5_list(int kind, const char *name);
extern int  sim_r5_num(int id);
extern const char *sim_r5_str(int id);
extern int  rev5_num_get(int id);
extern int  rev5_num_set(int id, int v);
extern int  rev5_str_set(int id, const char *name, int len);

#define BLINKS 2                /* смен PC3 до конца загрузки: hdl/fakerom.v */

static bh_host_t host;
static int      active;
static char     cfg_path[512], sd_dir[512];

/* ------------------------------------------------------------ окно загрузчика */
static uint8_t  window[BH_WINDOW];
static int      win_on, win_armed, win_blinks, pc3;
static int      pend = -1;

const uint8_t *bh_window(void) { return window; }
int  bh_window_on(void) { return win_on; }
int  bh_pending(void) { return pend; }
int  bh_active(void) { return active; }

void bh_loader_started(void)
{
    win_on = win_armed = 1;
    win_blinks = 0;
    fprintf(stderr, "combolite: substitute loader window open\n");
}

void bh_window_closed(void)
{
    win_on = win_armed = 0;
}

void bh_pc3(int level)
{
    board_settings_t s;

    level = level != 0;
    if (level == pc3) return;
    pc3 = level;
    if (!win_on || !win_armed) return;
    if (++win_blinks >= BLINKS) {
        win_armed = 0;                  /* окно погаснет с началом сброса */
        board_get(&s);
        fprintf(stderr, "combolite: loader done (RUS/LAT blink), %s\n", s.autostart ? "autostart: reset" : "waiting for BLK+SBR");
        if (s.autostart && pend < 0) pend = BH_RST_RAM;
    }
}

/* ------------------------------------------------------------ смеситель */
static uint8_t  mix_lv[8], mix_sel;
static unsigned mix_ser;

int bh_mix_in(void) { return (mix_sel << 4) | mix_lv[mix_sel]; }

void bh_mix_out(int v)
{
    int src = (v >> 4) & 7;

    mix_sel = (uint8_t)src;
    if (v & 0x80) return;
    mix_lv[src] = (uint8_t)(v & 15);
    mix_ser++;
}

void bh_mix_reset(void)
{
    board_settings_t s;
    int i;

    if (!active) return;
    board_get(&s);
    for (i = 0; i < 8; i++) mix_lv[i] = s.vol[i];
    mix_ser++;
}

float bh_mix_gain(int src)
{
    int v = mix_lv[src & 7];

    return v == 0 ? 0.f : (float)pow(10.0, -(15 - v) * 3.0 / 20.0);
}

unsigned bh_mix_serial(void) { return mix_ser; }

/* ------------------------------------------------------------ настройка с «Вектора» */
/* Как fw/hdd_esp.c: квазидиск 1 прячется, на его место встаёт образ с SETUP.COM
 * как OS.COM; выход (SETUPX) возвращает его и перезагружает машину. */
static uint8_t *setup_saved;

int bh_setup_active(void) { return setup_saved != 0; }

static void sd_scan(void);

static void setup_restore(void)
{
    if (!setup_saved) return;
    if (host.kd_fill) host.kd_fill(setup_saved);
    free(setup_saved);
    setup_saved = 0;
}

static int enter_prog(const uint8_t *com, size_t len)
{
    uint8_t *img;

    if (setup_saved) setup_restore();
    if (!host.kd_dump || !host.kd_fill) return -1;
    setup_saved = malloc(SETUP_KD_BYTES);
    img = malloc(SETUP_KD_BYTES);
    if (!setup_saved || !img
        || setup_image_build(img, com, len) != 0) {
        fprintf(stderr, "combolite: setup not entered (no memory or bad image)\n");
        free(setup_saved);
        setup_saved = 0;
        free(img);
        return -1;
    }
    host.kd_dump(setup_saved);
    host.kd_fill(img);
    free(img);
    sd_scan();
    fprintf(stderr, "combolite: setup: image in quasi-disk 1, previous content saved\n");
    return 0;
}

void setup_enter(void)
{
    if (setup_saved) return;
    enter_prog(bh_setup_com, bh_setup_com_len);
}

/* Файл клавиши: <sd>/rom/<имя слота>; TEST.COM, если файла нет, берётся из эмулятора. */
int setup_enter_file(int slot)
{
    const char *name = sim_kfile(slot);
    char path[600];
    uint8_t *buf;
    size_t n = 0;
    FILE *f;
    int rc;

    if (!name || !name[0]) return -1;
    buf = malloc(SETUP_MAX_COM + 1);
    if (!buf) return -1;
    snprintf(path, sizeof path, "%s/rom/%s", sd_dir, name);
    f = sd_dir[0] ? fopen(path, "rb") : 0;
    if (f) { n = fread(buf, 1, SETUP_MAX_COM + 1, f); fclose(f); }
    else if (!strcasecmp(name, "TEST.COM") && bh_test_com_len <= SETUP_MAX_COM) { memcpy(buf, bh_test_com, bh_test_com_len); n = bh_test_com_len; }
    rc = n && n <= SETUP_MAX_COM ? enter_prog(buf, n) : -1;
    if (rc) fprintf(stderr, "combolite: file %s not started (missing, empty or over %u bytes)\n", name, (unsigned)SETUP_MAX_COM);
    else fprintf(stderr, "combolite: file %s from the card is in quasi-disk 1\n", name);
    free(buf);
    return rc;
}

void setup_abort(void)
{
    if (setup_saved) fprintf(stderr, "combolite: setup: boot without AR2, quasi-disk restored\n");
    setup_restore();
}

void setup_leave(void)
{
    board_settings_t s;

    setup_restore();                    /* вход по АР2: квазидиск на место; иначе SETUP.COM шла с диска */
    board_get(&s);
    pend = s.boot != BOOT_ROM ? BH_RST_LOADER : BH_RST_ROM;
}

/* ------------------------------------------------------------ ВВОД */
int bh_vvod_loader(int power)
{
    board_settings_t s;
    int want;

    if (!active) return 0;
    if (!power) setup_abort();          /* ВВОД посреди настройки: квазидиск на место */
    board_get(&s);
    want = power ? s.boot != BOOT_ROM : s.boot == BOOT_VVOD;
    if (want && host.kd_reload && (power || rev5_num_get(0) > 0)) host.kd_reload();
    return want;
}

/* ------------------------------------------------------------ образы на «карте» */
static int cmp_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static int has_ext(const char *n, const char *ext)
{
    size_t l = strlen(n), e = strlen(ext);

    return l > e && n[0] != '.' && !strcasecmp(n + l - e, ext);
}

static void scan_dir(const char *dir, const char *ext, int kind)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    char *names[1024];
    int n = 0, i;

    if (!d) return;
    while ((e = readdir(d)) && n < 1024)
        if (has_ext(e->d_name, ext) && strlen(e->d_name) < 28) names[n++] = strdup(e->d_name);
    closedir(d);
    qsort(names, (size_t)n, sizeof names[0], cmp_name);
    for (i = 0; i < n; i++) {
        sim_r5_list(kind, names[i]);        /* vchan_sim.c берёт не больше восьми */
        free(names[i]);
    }
}

static void sd_scan(void)
{
    char sub[560];

    sim_r5_clear();
    if (!sd_dir[0]) { sim_r5_list(3, "TEST.COM"); return; }
    scan_dir(sd_dir, ".edd", 0);
    snprintf(sub, sizeof sub, "%s/fdd", sd_dir);
    scan_dir(sub, ".fdd", 1);
    sim_r5_list(3, "TEST.COM");
    snprintf(sub, sizeof sub, "%s/rom", sd_dir);
    scan_dir(sub, ".com", 3);
    scan_dir(sub, ".rom", 3);
}

/* NEWDISK: на плате -- новый .fdd в /sd/fdd и пересборка винта (fw/hdd_fold.c). Здесь винт -- один
 * образ: дискету дописывает эмулятор (bh_hdd_newdisk), а в fdd/ карты кладётся NNNN.fdd из E5h
 * (1640 секторов), чтобы её видел и виртуальный дисковод. */
int (*bh_hdd_newdisk)(const uint8_t *label, int len);

/* Хранилище KV - настоящий kv_store.c в папке «карты». */
#include "kv_store.h"
static const char *kv_root(void) { static char p[600]; snprintf(p, sizeof p, "%s/kv", sd_dir); return p; }
int rev5_kv_read(const char *n, uint8_t *b) { return sd_dir[0] ? kv_read(kv_root(), n, b) : -5; }
int rev5_kv_write(const char *n, const uint8_t *b, int l) { return sd_dir[0] ? kv_write(kv_root(), n, b, l) : -5; }
int rev5_kv_del(const char *n) { return sd_dir[0] ? kv_del(kv_root(), n) : -5; }

int rev5_newdisk(const uint8_t *label, int len)
{
    char path[600];
    static uint8_t e5[512];
    FILE *f;
    int n, k;

    if (!bh_hdd_newdisk) return -5;
    n = bh_hdd_newdisk(label, len);
    if (n <= 0 || !sd_dir[0]) return n;
    snprintf(path, sizeof path, "%s/fdd/%04X.fdd", sd_dir, n);
    memset(e5, 0xe5, sizeof e5);
    if ((f = fopen(path, "wb")) != NULL) {
        for (k = 0; k < 1640; k++) fwrite(e5, 1, sizeof e5, f);
        fclose(f);
    }
    sd_scan();
    return n;
}

/* ------------------------------------------------------------ настройки */
static char   saved_text[4096];
static int    boot_ovr = -1, file_boot;      /* boot с командной строки: в файл не пишется, пока хозяин не сменил */
static unsigned seen_saves;
extern int sim_saves;

static void put_list(char **p, const uint8_t *v, int n)
{
    int i;

    for (i = 0; i < n; i++) *p += sprintf(*p, "%s%d", i ? "," : "", v[i]);
}

static void format(char *out)
{
    board_settings_t s;
    char *p = out;
    int i;

    board_get(&s);
    p += sprintf(p, "# ComboLite rev5: настройки платы в эмуляторе\n");
    p += sprintf(p, "dev_off=%d\nfdc_rdy=%d\nfdc_pc=%d\nvga60=%d\nvi53_off=%d\nboot=%d\n",
                 s.dev_off, s.fdc_rdy, s.fdc_pc, s.vga60, s.vi53_off, boot_ovr >= 0 ? file_boot : s.boot);
    p += sprintf(p, "fdd_cable=%d\nautostart=%d\ncpy_off=%d\nmouse_left=%d\n",
                 s.fdd_cable, s.autostart, s.cpy_off, s.mouse_left);
    p += sprintf(p, "vol=");
    put_list(&p, s.vol, 8);
    p += sprintf(p, "\nboot_order=");
    put_list(&p, s.boot_order, 6);
    p += sprintf(p, "\nkeymap=");
    put_list(&p, s.keymap, 31);
    p += sprintf(p, "\nkd_vvod=%d\nkd_save=%d\nvfd_letter=%d\ndav_on=%d\n",
                 sim_r5_num(0), sim_r5_num(1), sim_r5_num(2), sim_r5_num(3));
    for (i = 0; i < 4; i++)
        p += sprintf(p, "%s=%s\n", i == 0 ? "kd1" : i == 1 ? "kd2" : i == 2 ? "sys" : "vfd", sim_r5_str(i));
}

static int parse_list(const char *v, uint8_t *out, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        char *e;
        long x = strtol(v, &e, 10);

        if (e == v) return -1;
        out[i] = (uint8_t)x;
        v = *e == ',' ? e + 1 : e;
    }
    return 0;
}

static void load(void)
{
    board_settings_t s;
    char line[256];
    FILE *f;
    int num[4] = { -1, -1, -1, -1 };
    char str[4][64] = { "", "", "", "" };
    int have_str[4] = { 0, 0, 0, 0 }, i;

    if (!cfg_path[0] || !(f = fopen(cfg_path, "r"))) return;
    board_get(&s);
    while (fgets(line, sizeof line, f)) {
        char *k = line, *v = strchr(line, '='), *nl;

        if (line[0] == '#' || !v) continue;
        *v++ = 0;
        if ((nl = strpbrk(v, "\r\n"))) *nl = 0;
        if (!strcmp(k, "dev_off")) s.dev_off = (uint8_t)atoi(v);
        else if (!strcmp(k, "fdc_rdy")) s.fdc_rdy = (uint8_t)atoi(v);
        else if (!strcmp(k, "fdc_pc")) s.fdc_pc = (uint8_t)atoi(v);
        else if (!strcmp(k, "vga60")) s.vga60 = (uint8_t)atoi(v);
        else if (!strcmp(k, "vi53_off")) s.vi53_off = (uint8_t)atoi(v);
        else if (!strcmp(k, "boot")) s.boot = (uint8_t)atoi(v);
        else if (!strcmp(k, "fdd_cable")) s.fdd_cable = (uint8_t)atoi(v);
        else if (!strcmp(k, "autostart")) s.autostart = (uint8_t)atoi(v);
        else if (!strcmp(k, "cpy_off")) s.cpy_off = (uint8_t)atoi(v);
        else if (!strcmp(k, "mouse_left")) s.mouse_left = (uint8_t)atoi(v);
        else if (!strcmp(k, "vol")) parse_list(v, s.vol, 8);
        else if (!strcmp(k, "boot_order")) parse_list(v, s.boot_order, 6);
        else if (!strcmp(k, "keymap")) parse_list(v, s.keymap, 31);
        else if (!strcmp(k, "kd_vvod")) num[0] = atoi(v);
        else if (!strcmp(k, "kd_save")) num[1] = atoi(v);
        else if (!strcmp(k, "vfd_letter")) num[2] = atoi(v);
        else if (!strcmp(k, "dav_on")) num[3] = atoi(v);
        else if (!strcmp(k, "kd1")) { snprintf(str[0], sizeof str[0], "%s", v); have_str[0] = 1; }
        else if (!strcmp(k, "kd2")) { snprintf(str[1], sizeof str[1], "%s", v); have_str[1] = 1; }
        else if (!strcmp(k, "sys")) { snprintf(str[2], sizeof str[2], "%s", v); have_str[2] = 1; }
        else if (!strcmp(k, "vfd")) { snprintf(str[3], sizeof str[3], "%s", v); have_str[3] = 1; }
    }
    fclose(f);
    if (board_set(&s) != 0) fprintf(stderr, "combolite: %s: settings out of range, ignored\n", cfg_path);
    for (i = 0; i < 4; i++) {
        if (num[i] >= 0) rev5_num_set(i, num[i]);
        if (have_str[i]) rev5_str_set(i, str[i], (int)strlen(str[i]));
    }
}

static void save_if_changed(void)
{
    char text[4096];
    FILE *f;

    if (!cfg_path[0]) return;
    format(text);
    if (!strcmp(text, saved_text)) return;
    if ((f = fopen(cfg_path, "w"))) {
        fputs(text, f);
        fclose(f);
    } else
        fprintf(stderr, "combolite: cannot write %s\n", cfg_path);
    strcpy(saved_text, text);
}

const char *bh_sd_dir(void) { return sd_dir; }

const char *bh_default_settings_path(void)
{
    static char p[512];
    const char *e = getenv("COMBOLITE_SETTINGS"), *h = getenv("HOME"), *x;

    if (e && *e) { snprintf(p, sizeof p, "%s", e); return p; }
    if (!h) h = ".";
#if defined(__APPLE__)
    snprintf(p, sizeof p, "%s/Library/Application Support/Godot/app_userdata/v06x/combolite.settings", h);
#else
    x = getenv("XDG_DATA_HOME");
    if (x && *x) snprintf(p, sizeof p, "%s/godot/app_userdata/v06x/combolite.settings", x);
    else snprintf(p, sizeof p, "%s/.local/share/godot/app_userdata/v06x/combolite.settings", h);
#endif
    return p;
}

void bh_init(const bh_host_t *h, const char *settings, const char *sd, int boot_override)
{
    board_settings_t s;
    int i;

    host = *h;
    snprintf(cfg_path, sizeof cfg_path, "%s", settings ? settings : "");
    snprintf(sd_dir, sizeof sd_dir, "%s", sd ? sd : "");
    for (i = 0; i < (int)BH_WINDOW; i++) window[i] = bh_bootsq[i % bh_bootsq_len];
    sim_rev5 = 1;
    active = 1;
    load();
    board_get(&s);
    file_boot = s.boot;
    if (boot_override >= 0 && boot_override != s.boot) {
        s.boot = (uint8_t)boot_override;
        board_set(&s);
        boot_ovr = boot_override;
    }
    sd_scan();
    bh_mix_reset();
    seen_saves = (unsigned)sim_saves;
    format(saved_text);                 /* прочитанное не пишется обратно без изменений */
    if (cfg_path[0]) {                  /* файла нет -- первая запись создаст его */
        FILE *f = fopen(cfg_path, "r");

        if (f) fclose(f);
        else saved_text[0] = 0;
    }
    pc3 = 0;
}

/* ------------------------------------------------------------ кадр */
void bh_frame(void)
{
    if (!active) return;
    if ((unsigned)sim_saves != seen_saves) {        /* SET с «Вектора»: уровни -- в смеситель */
        seen_saves = (unsigned)sim_saves;
        bh_mix_reset();
    }
    if (boot_ovr >= 0) {
        board_settings_t s;

        board_get(&s);
        if (s.boot != boot_ovr) boot_ovr = -1;     /* хозяин сменил загрузчик в настройке: теперь это его выбор */
    }
    save_if_changed();
    if (pend >= 0) {
        int how = pend;

        pend = -1;
        if (host.reset) host.reset(how);
    }
}
