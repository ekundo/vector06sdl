#pragma once
// Блиттер ComboLite rev5 в эмуляторе: ядро blit_core (то же, что пойдёт в ESP) + модель ESP и ПЛИС вокруг него.
// Общий для v06x (vga_dbuf.h) и Emu80 (VectorVgaDbuf). Спецификация -- VGA-DBUF-BLIT.md ред. 3, разделы 1, 3.
//
// Время ESP: ядро копит условное время команд (blit_cost); здесь оно идёт часами esp_t в тактах машины. ESP
// берёт следующую команду, когда её часы не впереди машины; кольцо опрашивает раз в poll_us.
// Почтовый ящик -- как hdl/db_port.v (b13e63e): очередь на два слова, третье до забора вытесняет самое старое;
// ESP забирает очередь целиком раз в take_us (2 мс, такт ESP), пока очередь не пуста -- разряд m.
// «Кадр готов» с ожиданием ESP (wait_esp, ред. 3.2): ESP выполняет кольцо до указателя записи на миг запроса,
// включая команды после SHOW; в кадр идёт страница последнего SHOW. Конец ожидания -- esp_t после выполнения.
//
// Переключатели: esp_alive (разряд g; 0 -- ящик висит, слой не включается), take_us (период забора ящика),
// wait_esp (ожидание ESP перед снимком в двойном буфере -- [решить] спецификации).
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <functional>
#include "blit_core.h"

struct BlitHost {
    // ---- параметры
    bool esp_alive = true;          // разряд g: ESP с блиттером жива
    int take_us = 2000;             // ESP забирает очередь ящика раз в столько мкс
    bool wait_esp = true;           // OUT 3Fh,7: снимок -- после того, как ESP выполнит кольцо
    int poll_us = 250;              // ESP смотрит указатель записи раз в столько мкс, когда кольцо пусто
    uint64_t cpu_hz = 3000000;      // такты машины (часы эмулятора)

    // ---- квазидиск: страница 0..7 ({КД, страница}), адрес
    std::function<uint8_t(int, uint16_t)> kd_rd;
    std::function<void(int, uint16_t, uint8_t)> kd_wr;

    blit_ctx ctx;
    bool ready_ = false;
    uint16_t dirty = 0;             // блоки {p, A15}, куда писал процессор, ещё не сообщённые ядру
    int mb_n = 0;                   // слов в очереди ящика (0..2)
    uint8_t mb_old = 0, mb_new = 0; // раньше записанное и последнее
    uint64_t mbox_at = 0;           // когда ESP заберёт очередь
    uint32_t mbox_lost = 0;         // слов, вытесненных третьим до забора
    uint64_t esp_t = 0;             // часы ESP, такты машины
    uint64_t next_poll = 0;
    uint64_t esp_busy_cycles = 0;   // сумма тактов ожидания ESP в «кадр готов»
    uint32_t n_wait = 0;            // «кадр готов» с ожиданием ESP
    uint64_t wait_max = 0;          // наибольшее ожидание, такты

    static void * a_(void *, uint32_t n) { return malloc(n); }
    static void f_(void *, void * p, uint32_t) { free(p); }
    static void r_(void * u, int p, uint16_t a, uint16_t n, uint8_t * b)
    {
        BlitHost * h = (BlitHost *)u;
        for (uint32_t i = 0; i < n; ++i) b[i] = h->kd_rd(p, (uint16_t)(a + i));
    }
    // карта изменённых блоков ПЛИС -> ядро: ядро зовёт после чтения указателя записи, до команд (как ESP)
    static void s_(void * u) { ((BlitHost *)u)->flush_dirty(); }
    static void w_(void * u, int p, uint16_t a, uint16_t n, const uint8_t * b)
    {
        BlitHost * h = (BlitHost *)u;
        for (uint32_t i = 0; i < n; ++i) h->kd_wr(p, (uint16_t)(a + i), b[i]);
    }

    void init()
    {
        if (ready_) blit_done(&ctx);
        blit_io io = { this, a_, f_, r_, w_, s_ };
        blit_cfg cfg;
        memset(&cfg, 0, sizeof cfg);
        const char * e = getenv("BLIT_COST");   // «cmd,ring_byte,kd_byte,px,zx0_byte,row_out,kd_call», нс
        if (e) {
            unsigned v[7] = { 0 };
            if (sscanf(e, "%u,%u,%u,%u,%u,%u,%u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]) == 7) {
                cfg.cost.cmd = v[0]; cfg.cost.ring_byte = v[1]; cfg.cost.kd_byte = v[2]; cfg.cost.px = v[3];
                cfg.cost.zx0_byte = v[4]; cfg.cost.row_out = v[5]; cfg.cost.kd_call = v[6];
            }
        }
        ready_ = blit_init(&ctx, &io, &cfg) == 0;
        dirty = 0; mb_n = 0; esp_t = 0; next_poll = 0;
    }
    ~BlitHost() { if (ready_) blit_done(&ctx); }

    uint64_t cyc(uint64_t ns) const { return ns * cpu_hz / 1000000000ull; }

    // процессор писал в квазидиск (страница 0..7, адрес)
    void kd_write(int page, uint32_t addr) { dirty |= (uint16_t)(1u << ((page & 7) * 2 + ((addr >> 15) & 1))); }

    void flush_dirty()
    {
        for (int b = 0; dirty && b < 16; ++b)
            if (dirty & (1u << b)) { blit_kd_dirty(&ctx, b); dirty &= (uint16_t)~(1u << b); }
    }

    // одна команда ядра от момента at; 0 -- кольцо пусто
    bool one(uint64_t at)
    {
        uint64_t c0 = ctx.cost_ns;
        if (!blit_run(&ctx, 1, 0)) return false;
        if (esp_t < at) esp_t = at;
        esp_t += cyc(ctx.cost_ns - c0);
        return true;
    }

    // ESP живёт до момента now
    void advance(uint64_t now)
    {
        if (!ready_ || !esp_alive) return;
        if (mb_n && now >= mbox_at) {
            if (esp_t < mbox_at) esp_t = mbox_at;
            while (esp_t <= mbox_at && one(esp_t)) {}  // ESP доделывает команды до забора ящика
            flush_dirty();
            if (mb_n == 2) blit_mbox(&ctx, mb_old);    // очередь целиком, старшее слово первым
            blit_mbox(&ctx, mb_new);
            mb_n = 0;
            next_poll = 0;
        }
        if (now < next_poll || esp_t > now) return;
        while (esp_t <= now) {
            if (!one(esp_t)) { esp_t = now; next_poll = now + cyc((uint64_t)poll_us * 1000); return; }
        }
        next_poll = esp_t;
    }

    // «кадр готов» с ожиданием ESP: когда ESP выполнит кольцо до конца (такт машины)
    uint64_t drain(uint64_t now)
    {
        advance(now);
        if (!ready_ || !esp_alive) return now;
        if (mb_n) { uint64_t t = mbox_at; advance(t > now ? t : now); }
        uint64_t t0 = esp_t > now ? esp_t : now;
        esp_t = t0;
        while (one(esp_t)) {}
        next_poll = esp_t;
        uint64_t w = esp_t > now ? esp_t - now : 0;
        esp_busy_cycles += w; ++n_wait;
        if (w > wait_max) wait_max = w;
        return now + w;
    }

    void mbox_write(uint64_t now, uint8_t v)
    {
        advance(now);
        if (mb_n == 2) ++mbox_lost;
        mb_old = mb_new; mb_new = v;
        if (mb_n < 2) ++mb_n;
        uint64_t P = cyc((uint64_t)take_us * 1000);
        if (!P) P = 1;
        mbox_at = (now / P + 1) * P;            // ближайший забор ESP (такт 2 мс)
        if (!esp_alive) mbox_at = ~0ull;        // никто не заберёт: m висит
    }

    // разряды IN 3Fh: m (2), g (3)
    int in_bits(uint64_t now)
    {
        advance(now);
        return (mb_n ? 4 : 0) | (esp_alive ? 8 : 0);
    }

    // слой блиттера (показываемая страница, с курсором): 256 строк памяти x 160 байт
    void snapshot(uint8_t * dst)
    {
        if (!ready_) { memset(dst, 0, 256 * BLIT_ROW_BYTES); return; }
        blit_cursor_poll(&ctx);
        int k = blit_shown(&ctx);
        for (int r = 0; r < 256; ++r) blit_row(&ctx, k, r, dst + r * BLIT_ROW_BYTES);
    }

    // сброс машины и загрузка нового образа: ядро и ящик как после включения (ESP без INIT, кольцо молчит, страницы
    // и ресурсы забыты), иначе программа после СБР видит чужой рисунок, как только включит слой. На плате ящик сброс
    // машины переживает (hdl/db_port.v), но в эмуляторе владелец ждёт чистого состояния; esp_alive не трогаем
    void reset_machine()
    {
        if (ready_) init();
        mbox_at = 0; mbox_lost = 0; esp_busy_cycles = 0; n_wait = 0; wait_max = 0;
    }

    // свод (ред. 3.7): байт плана p колонки c строки памяти = (процессор & ~M) | P; кусок колонки -- {M01, P0, P1,
    // M23, P2, P3}: планы 8000h/A000h под M01, C000h/E000h под M23
    static inline uint8_t merge(uint8_t cpu, const uint8_t * lrow, int col, int plane)
    {
        const uint8_t * q = lrow + col * 6;
        static const int mo[4] = { 0, 0, 3, 3 }, po[4] = { 1, 2, 4, 5 };
        return (uint8_t)((cpu & (uint8_t)~q[mo[plane]]) | q[po[plane]]);
    }
};
