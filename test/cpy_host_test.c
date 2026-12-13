/* Стенд копировщика (порт 3Eh) в модели платы v06x: pcm_host.c + настоящие pcm_play.c и cpy.c,
 * винт -- файл-образ, ОЗУ -- массив. Порты дергаются так же, как это делает TEST.COM (t_cpy):
 * байт почты можно слать, когда разряд 0 погас.
 *
 * Сборка и запуск (из корня vector06sdl):
 *   cc -O1 -Isrc/combolite -Isrc/combolite/vendor -Isrc/combolite/vendor/minimp3 -Isrc/combolite/vendor/micromod \
 *      test/cpy_host_test.c src/combolite/{pcm_host,pcm_play,pcm_src,pcm_mp3,pcm_mod,cpy}.c \
 *      src/combolite/vendor/micromod/micromod.c -lm -o /tmp/cpy_host_test && /tmp/cpy_host_test образ.hdd
 * Образ -- не меньше 16 секторов; содержимое любое, сверка идет по самому файлу. */
#include "pcm_host.h"
#include "pcm_play.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t ram[65536];
static FILE *img;
static long img_sectors;
static int fails;

static int rd_mem(void *c, uint16_t a, uint8_t *dst, int n)
{
    (void)c;
    memcpy(dst, ram + a, (size_t)n);
    return 0;
}

static int rd_sec(void *c, uint32_t lba, uint8_t *buf)
{
    (void)c;
    if ((long)lba >= img_sectors || fseek(img, (long)lba * 512, SEEK_SET) || fread(buf, 1, 512, img) != 512) return -1;
    return 0;
}

static void steps(long n)
{
    int16_t l, r;
    while (n-- > 0) pcm_host_step(&l, &r);
}

/* Дождаться, пока порт port (3Ch или 3Eh) заберет байт: разряд 0 погас, до ~2 с модели. */
static int wait0(int port)
{
    long t;
    for (t = 0; t < 2 * PCM_HOST_RATE; t++) {
        uint8_t s = port == 0x3C ? pcm_host_in() : pcm_host_cpy_in();
        if (!(s & 1)) return 0;
        steps(1);
    }
    return -1;
}

static void send(int port, uint8_t v)
{
    if (port == 0x3C) pcm_host_out(v); else pcm_host_cpy_out(v);
    if (wait0(port)) { printf("FAIL: byte %02X to %02X not taken\n", v, port); fails++; }
}

/* Длинная команда: блок по адресу a; вернуть состояние порта после переключения разряда 4. */
static int longcmd(int port, uint16_t a, const uint8_t *blk, int n)
{
    uint8_t s0 = (port == 0x3C ? pcm_host_in() : pcm_host_cpy_in()) & 0x10, s;
    long t;
    memcpy(ram + a, blk, (size_t)n);
    send(port, 0x80); send(port, (uint8_t)a); send(port, (uint8_t)(a >> 8));
    for (t = 0; t < 4 * PCM_HOST_RATE; t++) {
        s = port == 0x3C ? pcm_host_in() : pcm_host_cpy_in();
        if ((s & 0x10) != s0) return s;
        steps(1);
    }
    return -1;
}

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) fails++;
}

static void mk_cell(int k, long len)
{
    uint8_t b[5] = { 0x0A, (uint8_t)k, (uint8_t)len, (uint8_t)(len >> 8), (uint8_t)(len >> 16) };
    int s = longcmd(0x3C, 0x2000, b, 5);
    check(s >= 0 && !(s & 4), "cell created (0Ah)");
}

static void blk_hdr(uint8_t *b, int cell, long skip, long len, int m)
{
    b[0] = 1; b[1] = 1; b[2] = (uint8_t)cell;
    b[3] = (uint8_t)skip; b[4] = (uint8_t)(skip >> 8);
    b[5] = (uint8_t)len; b[6] = (uint8_t)(len >> 8); b[7] = (uint8_t)(len >> 16);
    b[8] = (uint8_t)m;
}

static void run_put(uint8_t *b, int i, uint32_t lba, int cnt)
{
    b[9 + 5 * i] = (uint8_t)lba; b[10 + 5 * i] = (uint8_t)(lba >> 8);
    b[11 + 5 * i] = (uint8_t)(lba >> 16); b[12 + 5 * i] = (uint8_t)(lba >> 24);
    b[13 + 5 * i] = (uint8_t)cnt;
}

static void expect_data(int cell, long skip, long len, const uint32_t *lba, const int *cnt, int m, const char *what)
{
    uint8_t *want = malloc((size_t)len + 4096), sec[512];
    long have = 0, off = skip;
    int i, j;
    for (i = 0; i < m && have < len; i++)
        for (j = 0; j < cnt[i] && have < len; j++) {
            long from, take;
            if (rd_sec(0, lba[i] + (uint32_t)j, sec)) break;
            if (off >= 512) { off -= 512; continue; }
            from = off; off = 0;
            take = 512 - from;
            if (take > len - have) take = len - have;
            memcpy(want + have, sec + from, (size_t)take);
            have += take;
        }
    check(have == len && pcm_debug_slot_cmp(cell, want, len) == 0, what);
    free(want);
}

int main(int argc, char **argv)
{
    uint8_t b[64];
    uint32_t lba[2];
    int cnt[2], s;
    if (argc < 2 || !(img = fopen(argv[1], "rb"))) { fprintf(stderr, "usage: %s image.hdd\n", argv[0]); return 2; }
    fseek(img, 0, SEEK_END); img_sectors = ftell(img) / 512;
    pcm_host_init(NULL, rd_mem, NULL);
    pcm_host_set_hdd(rd_sec, NULL);
    steps(PCM_HOST_RATE / 10);
    check(!(pcm_host_cpy_in() & 0xE0) && (pcm_host_cpy_in() & 8), "3Eh: bits 7..5 zero, bit 3 set (copier present)");

    /* 1. как в TEST.COM: ячейка 1024, LBA 0, 2 сектора */
    mk_cell(5, 1024);
    blk_hdr(b, 5, 0, 1024, 1); run_put(b, 0, 0, 2);
    s = longcmd(0x3E, 0x3000, b, 14);
    check(s >= 0 && !(s & 4), "LBA 0, 2 sectors: finished without error bit");
    lba[0] = 0; cnt[0] = 2;
    expect_data(5, 0, 1024, lba, cnt, 1, "LBA 0, 2 sectors: cell equals image bytes");

    /* 2. два прогона, пропуск в начале и неполный последний сектор */
    b[0] = 0x05; b[1] = 5; longcmd(0x3C, 0x2000, b, 2);                   /* 05h: освободить ячейку */
    mk_cell(7, 700);
    blk_hdr(b, 7, 100, 700, 2); run_put(b, 0, 3, 1); run_put(b, 1, 10, 1);
    s = longcmd(0x3E, 0x3000, b, 19);
    check(s >= 0 && !(s & 4), "2 runs with skip 100, 700 bytes: finished without error bit");
    lba[0] = 3; cnt[0] = 1; lba[1] = 10; cnt[1] = 1;
    expect_data(7, 100, 700, lba, cnt, 2, "2 runs with skip 100: cell equals image bytes");

    /* 3. ошибки: LBA за концом образа, ячейки нет */
    mk_cell(9, 512);
    blk_hdr(b, 9, 0, 512, 1); run_put(b, 0, (uint32_t)img_sectors + 5, 1);
    s = longcmd(0x3E, 0x3000, b, 14);
    check(s >= 0 && (s & 4), "LBA beyond the image: error bit set");
    blk_hdr(b, 33, 0, 512, 1); run_put(b, 0, 0, 1);
    s = longcmd(0x3E, 0x3000, b, 14);
    check(s >= 0 && (s & 4), "no such cell: error bit set");
    /* после ошибки следующая команда проходит */
    blk_hdr(b, 9, 0, 512, 1); run_put(b, 0, 1, 1);
    s = longcmd(0x3E, 0x3000, b, 14);
    check(s >= 0 && !(s & 4), "next command after an error works (error bit cleared)");
    lba[0] = 1; cnt[0] = 1;
    expect_data(9, 0, 512, lba, cnt, 1, "cell after the retry equals image bytes");

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
