#pragma once
// ComboLite rev5: VGA-выход платы, двойной буфер и блиттер (порт 3Fh). Спецификация -- VGA-DBUF-BLIT.md ред. 3,
// разделы 1-3; прошивка буфера -- ветка rev5-dbuf (doc/DBUF.md, hdl/fb_snap.v). Блиттер -- ядро blit/blit_core.c
// (то же, что пойдёт в ESP) с моделью ESP blit/blit_host.h: почтовый ящик (OUT 3Fh, 80h..FFh), разряды m и g в
// IN 3Fh, слой блиттера (разряд 2 записи), свод (процессор & ~маска) | блиттер по строкам памяти.
//
// Плата подслушивает записи процессора в 8000h-FFFFh основного ОЗУ (зеркало). Записи в квазидиск (окна, стек в
// квазидиск) в основное ОЗУ эмулятора и не попадают, поэтому зеркало = основное ОЗУ 8000h-FFFFh, как его видит ядро.
// VGA без режима показывает зеркало по лучу (как телевизор: строка берётся, когда луч машины её проходит).
//
// Режим буфера, как в hdl/fb_snap.v:
//   - «кадр готов» (OUT 3Fh,3 и вход OUT 3Fh,1) начинает снимок в невидимую половину: проход по строкам y = 0..255,
//     строка памяти = прокрутка - y; копируется (COPYROW тактов) только строка, грязная для этой половины, чистая
//     стоит ROWSKIP; по стенду tb_dbuf.v весь экран 4,2 мс, 20 строк 0,45 мс;
//   - после прохода показ переключается с начала следующего кадра VGA (hz, 60) -- кадры VGA идут сами по себе;
//   - OUT 3Fh,3, пока снимок идёт или ждёт перехода, не теряется: очередь глубиной один (pr_pend), несколько
//     сливаются в один; следующий снимок начинается сразу после перехода;
//   - разряд 1 («занято») стоит, пока есть идущий или отложенный снимок.
// Что показывает VGA (exact):
//   exact = false (по умолчанию, для детектора): снимок -- видеопамять в момент OUT; запись в экран при «занято» --
//     нарушение правила платы, ядро её считает (viol_bytes: байты, отличные от снимка, к моменту показа);
//   exact = true: как плата -- запись в ещё не пройденную строку попадает в кадр, в пройденную -- в следующий.
// Палитра и бордюр на VGA идут по лучу, как без режима: снимок хранит только байты и прокрутку.
#include <cstdint>
#include <cstring>
#include <vector>
#include "blit/blit_host.h"

struct VgaDbuf {
    // настройка
    bool present = false;            // плата rev5 с буфером есть: IN 3Fh = 5xh; иначе FFh
    bool exact = false;              // картинка VGA по строкам, как у платы (иначе -- снимок в момент OUT)
    int hz = 60;                     // кадры VGA
    // такты 3 МГц
    static const int CPU_HZ = 3000000;
    static const int COPYROW = 48;   // грязная строка памяти: 128 байт (4,2 мс / 256 ~ 16 мкс)
    static const int ROWSKIP = 1;    // чистая строка (проход 256 строк ~0,1 мс)

    // состояние
    uint64_t now = 0;                // такты с пуска (Board::single_step)
    bool mode = false;
    int phase = 0;                   // 0 -- нет снимка, 1 -- идёт проход, 2 -- ждёт перехода VGA
    bool pend_ready = false;         // отложенный «кадр готов» (pr_pend)
    int row = 0;                     // проход: следующая строка y
    uint64_t row_at = 0;             // проход: когда её очередь
    uint64_t switch_at = 0;          // начало кадра VGA, с которого показ переключится
    int par = 0;                     // половина, которую показывает VGA
    int q = 1;                       // половина, в которую идёт снимок
    uint8_t half[2][0x8000];         // половины платы (по строкам; раскладка Memory::bytes: (адрес<<2)|план)
    uint8_t strict[2][0x8000];       // снимок в момент OUT (exact = false)
    uint8_t snap_scroll[2] = {0xff, 0xff};
    uint8_t snap_hscroll[2] = {0, 0};        // порт 3Bh, взят в снимок вместе с прокруткой 03h
    int hscroll_now = 0, beam_hscroll = 0;
    bool snap_m512[2] = {false, false};      // режим 512 «Вектора» (порт 02h, разряд 4) в момент снимка
    bool m512_now = false;
    bool snap_full[2] = {true, true};// половина целиком грязная (после входа)
    // VGA без режима: строки по лучу
    uint8_t beam[256][128], beam_done[256][128];
    int beam_scroll = 0xff, last_line = -1, scroll_now = 0xff;
    // счёт
    uint32_t n_ready = 0;            // начатых снимков
    uint32_t n_shown = 0;            // показанных снимков
    uint32_t n_ready_busy = 0;       // «кадр готов» при «занято» (ушёл в очередь или слился с ней) -- справка
    uint32_t viol_bytes = 0, viol_frames = 0;   // exact = false: записи в экран при «занято»
    uint32_t last_copy_rows = 0, cur_rows = 0;
    uint64_t busy_cycles = 0;        // сумма тактов с «занято»
    uint64_t busy_from = 0;          // начало «занято» + 1 (0 -- не стоит)

    const uint8_t * ram = nullptr;   // Memory::buffer(): основное ОЗУ 0..FFFF (видео -- 8000h..FFFFh)
    // Блиттер (раздел 3): ядро и модель ESP. По умолчанию выключен (g = 0, плата -- чистый двойной буфер); включают
    // явно: V06X_BLIT=1, --combolite-blit (нативный), v_blit_cfg(0, 1) (ядро Node)
    bool blitter = false;
    BlitHost blit;
    bool blit_setup = false;
    bool layer_on = false;           // разряд 2 последней записи (и ESP жива)
    uint8_t lsnap[2][256 * BLIT_ROW_BYTES];  // слой блиттера, снятый вместе с половиной (режим буфера)
    bool lsnap_on[2] = {false, false};
    uint8_t llive[256 * BLIT_ROW_BYTES];     // без буфера: показываемая страница в момент render

    // квазидиск: страница p (0..7) = bytes[(p + 1) << 16 | адрес] в раскладке Memory::tobank; страница 8
    // (BLIT_PAGE_VRAM, кольцо в зеркале) -- основное ОЗУ, то есть зеркало видеоОЗУ
    static uint32_t kd_idx(int p, uint16_t a)
    {
        uint32_t x = p == BLIT_PAGE_VRAM ? a : (((uint32_t)(p + 1) << 16) | a);
        return (x & 0xf8000) | ((x << 2) & 0x7ffc) | ((x >> 13) & 3);
    }
    void setup_blit()
    {
        if (blit_setup || !ram) return;
        blit_setup = true;
        uint8_t * m = const_cast<uint8_t *>(ram);
        blit.cpu_hz = CPU_HZ;
        blit.kd_rd = [m](int p, uint16_t a) { return m[kd_idx(p, a)]; };
        blit.kd_wr = [m](int p, uint16_t a, uint8_t v) { m[kd_idx(p, a)] = v; };
        if (const char * e = getenv("V06X_BLIT")) blitter = *e != '0';
        if (const char * e = getenv("V06X_BLIT_WAIT")) blit.wait_esp = *e != '0';
        if (const char * e = getenv("V06X_BLIT_TAKE_US")) blit.take_us = atoi(e);
        blit.esp_alive = blitter;
        blit.init();
    }
    // запись процессора в квазидиск (Memory::write, bigaddr >= 10000h)
    void kd_write(uint32_t bigaddr)
    {
        if (present) blit.kd_write((int)(bigaddr >> 16) - 1, bigaddr & 0xffff);
    }

    uint64_t vga_period() const { return (uint64_t)CPU_HZ / (uint64_t)hz; }
    bool busy() const { return phase != 0 || pend_ready; }

    void reset()
    {
        layer_on = false; blit.reset_machine();
        mode = false; phase = 0; pend_ready = false; n_ready = n_shown = 0; busy_from = 0;
        n_ready_busy = 0; viol_bytes = viol_frames = 0; last_copy_rows = cur_rows = 0; busy_cycles = 0;
        now = 0; row = 0; row_at = 0; switch_at = 0; par = 0; q = 1;       // часы машины после сброса идут с нуля
        snap_full[0] = snap_full[1] = true;
        lsnap_on[0] = lsnap_on[1] = false;
        snap_scroll[0] = snap_scroll[1] = 0xff;
        snap_hscroll[0] = snap_hscroll[1] = 0; hscroll_now = beam_hscroll = 0;
        snap_m512[0] = snap_m512[1] = false; m512_now = false;
        beam_scroll = 0xff; last_line = -1; scroll_now = 0xff;
    }

    // строка y снимка: из видеопамяти в половину q, если она грязная для этой половины
    bool copy_row(int y)
    {
        int r = (snap_scroll[q] - y) & 0xff;
        bool dirty = snap_full[q];
        for (int c = 0; c < 32 && !dirty; ++c) {
            int o = ((c << 8) | r) << 2;
            dirty = memcmp(half[q] + o, ram + 0x8000 + o, 4) != 0;
        }
        if (dirty) for (int c = 0; c < 32; ++c) { int o = ((c << 8) | r) << 2; memcpy(half[q] + o, ram + 0x8000 + o, 4); }
        return dirty;
    }

    void start(uint64_t t)
    {
        if (!busy_from) busy_from = t + 1;
        // слой блиттера: «кадр готов для обоих слоёв» -- снимок после того, как ESP выполнит кольцо
        if (layer_on && blit.wait_esp) t = blit.drain(t);
        q = par ^ 1;
        lsnap_on[q] = layer_on;
        snap_m512[q] = m512_now;
        if (layer_on) blit.snapshot(lsnap[q]);
        snap_scroll[q] = (uint8_t)scroll_now;
        snap_hscroll[q] = (uint8_t)hscroll_now;
        memcpy(strict[q], ram + 0x8000, 0x8000);
        phase = 1; row = 0; row_at = t; cur_rows = 0;
        if (!busy_from) busy_from = t + 1;
        ++n_ready;
    }

    void update()
    {
        for (;;) {
            if (phase == 1) {
                while (row < 256 && row_at <= now) {
                    bool d = copy_row(row++);
                    if (d) ++cur_rows;
                    row_at += d ? COPYROW : ROWSKIP;
                }
                if (row < 256) return;
                snap_full[q] = false; last_copy_rows = cur_rows;
                uint64_t P = vga_period();
                switch_at = (row_at / P + 1) * P;
                phase = 2;
            }
            if (phase == 2) {
                if (now < switch_at) return;
                par = q; ++n_shown; phase = 0;
                if (!exact) {
                    // всё, что изменилось в видеопамяти после OUT, пока стояло «занято», -- нарушение
                    uint32_t d = 0;
                    for (int i = 0; i < 0x8000; ++i) if (strict[par][i] != ram[0x8000 + i]) ++d;
                    if (d) { viol_bytes += d; ++viol_frames; }
                }
                if (pend_ready) { pend_ready = false; start(switch_at); continue; }
                if (busy_from) { busy_cycles += switch_at - (busy_from - 1); busy_from = 0; }
            }
            return;
        }
    }

    void ready()
    {
        if (busy()) { ++n_ready_busy; pend_ready = true; return; }
        start(now);
        update();
    }

    int in()
    {
        if (!present) return 0xff;
        setup_blit();
        update();
        return 0x50 | blit.in_bits(now) | (busy() ? 2 : 0) | (mode ? 1 : 0);
    }

    void out(int w8)
    {
        if (!present) return;
        setup_blit();
        update();
        if (w8 & 0x80) { blit.mbox_write(now, (uint8_t)w8); return; }   // почтовый ящик ESP
        layer_on = (w8 & 4) && blit.esp_alive;       // слой без живой ESP ПЛИС не включает
        if (!(w8 & 1)) {                             // выход: VGA снова по лучу
            if (busy_from) { busy_cycles += now - (busy_from - 1); busy_from = 0; }
            mode = false; phase = 0; pend_ready = false;
            snap_full[0] = snap_full[1] = true;
            return;
        }
        if (!mode) {                                 // вход: сам объявляет кадр готовым
            mode = true;
            snap_full[0] = snap_full[1] = true;
            ready();
            return;
        }
        if (w8 & 2) ready();
    }

    // каждую команду (Board::single_step): проход снимка по строкам; строки VGA без режима -- по лучу
    void step(uint64_t cycles, int raster_line, int scroll, bool m512 = false, int hscroll = 0)
    {
        m512_now = m512;
        now = cycles; scroll_now = scroll; hscroll_now = hscroll;
        if (phase) update();
        if (blit_setup) blit.advance(now);
        if (raster_line == last_line) return;
        last_line = raster_line;
        if (raster_line == 40) { beam_scroll = scroll; beam_hscroll = hscroll; }
        if (raster_line >= 40 && raster_line < 296) {
            int y = raster_line - 40, r = (beam_scroll - y) & 0xff;
            for (int c = 0; c < 32; ++c) memcpy(&beam[y][c * 4], ram + 0x8000 + (((c << 8) | r) << 2), 4);
        } else if (raster_line == 296) {
            memcpy(beam_done, beam, sizeof(beam));
        }
    }

    // кадр VGA 256x256: индексы цветов (разряд 3 -- план 8000h, ... разряд 0 -- план E000h)
    // кадр VGA 256x256 (режим 256): индексы цветов
    void render(uint8_t * idx) { render_any(idx, false); }

    // кадр VGA 512x256: в режиме 512 «Вектора» (hdl/vid_play.v) чётная точка -- {0, 0, C000h, E000h} (палитра 0..3),
    // нечётная -- {8000h, A000h, 0, 0} (0/4/8/12); в режиме 256 точка 256 -- две одинаковые точки 512
    void render512(uint8_t * idx) { render_any(idx, true); }
    bool shown_m512() { update(); return (mode && n_shown) ? snap_m512[par] : m512_now; }

    void render_any(uint8_t * idx, bool w512)
    {
        update();
        bool m512 = shown_m512();
        const uint8_t * src = exact ? half[par] : strict[par];
        bool snap = mode && n_shown;
        // слой: в режиме буфера -- снятый с половиной; без режима -- показываемая страница сейчас
        const uint8_t * lay = nullptr;
        if (snap) { if (lsnap_on[par]) lay = lsnap[par]; }
        else if (layer_on) { blit.snapshot(llive); lay = llive; }
        for (int y = 0; y < 256; ++y) {
            const uint8_t * row_;
            uint8_t tmp[128];
            int r = ((snap ? snap_scroll[par] : beam_scroll) - y) & 0xff;   // строка памяти
            if (snap) {
                for (int c = 0; c < 32; ++c) memcpy(tmp + c * 4, src + (((c << 8) | r) << 2), 4);
                row_ = tmp;
            } else row_ = beam_done[y];
            const uint8_t * lr = lay ? lay + r * BLIT_ROW_BYTES : nullptr;
            uint8_t dots[256];                       // точки строки памяти, по порядку
            for (int c = 0; c < 32; ++c) {
                uint8_t p0 = row_[c * 4], p1 = row_[c * 4 + 1], p2 = row_[c * 4 + 2], p3 = row_[c * 4 + 3];
                if (lr) {                            // свод: (процессор & ~маска) | блиттер
                    p0 = BlitHost::merge(p0, lr, c, 0); p1 = BlitHost::merge(p1, lr, c, 1);
                    p2 = BlitHost::merge(p2, lr, c, 2); p3 = BlitHost::merge(p3, lr, c, 3);
                }
                for (int b = 7; b >= 0; --b)
                    dots[c * 8 + 7 - b] = (uint8_t)(((p0 >> b) & 1) << 3 | ((p1 >> b) & 1) << 2 | ((p2 >> b) & 1) << 1 | ((p3 >> b) & 1));
            }
            // порт 3Bh: точка экрана x -- точка памяти (x + n) mod 256 (в режиме 512 -- пары, то же n)
            int hs = snap ? snap_hscroll[par] : beam_hscroll;
            for (int x = 0; x < 256; ++x) {
                uint8_t i4 = dots[(x + hs) & 255];
                if (!w512) *idx++ = i4;
                else if (m512) { *idx++ = i4 & 3; *idx++ = i4 & 12; }
                else { *idx++ = i4; *idx++ = i4; }
            }
        }
    }

    // ПАЛИТРА ПО ЛУЧУ. Плата пишет в журнал записи машины в порт 0Ch по строкам растра, и проигрыватель VGA
    // применяет их при показе (hdl/vid_rec.v, vid_play.v): мультиколор виден и на VGA. Модель копит те же записи
    // за кадр растра: время T = строка * 768 + raster_pixel шага, байт и цвет; запись вне картинки идёт в ячейку
    // бордюра (cell), в картинке -- в ячейку той точки VGA, что рисуется в этом месте (cell узнаёт colorize).
    struct PalEv { uint32_t t; uint8_t cell, raw; bool pic; uint32_t col; };
    std::vector<PalEv> ev_cur, ev_done;
    uint8_t st_cur_raw[16] = {}, st_done_raw[16] = {};
    uint32_t st_cur_col[16] = {}, st_done_col[16] = {};
    bool pal_have = false;
    static const int PIC_L0 = 40, PIC_X0 = 24 + 128;   // строка и raster_pixel (с поправкой 24) первой точки картинки
    void pal_event(int line, int pix, int cell, uint8_t raw, uint32_t col)
    {
        int x = pix - PIC_X0;
        bool pic = line >= PIC_L0 && line < PIC_L0 + 256 && x >= 0 && x < 512;
        ev_cur.push_back({(uint32_t)(line * 768 + pix), (uint8_t)cell, raw, pic, col});
    }
    // конец кадра растра: события и палитра в его начале уходят в «готовый» кадр, который покажет compose
    void pal_wrap(const uint8_t * raw, const uint32_t * col)
    {
        ev_done.swap(ev_cur); ev_cur.clear();
        memcpy(st_done_raw, st_cur_raw, 16); memcpy(st_done_col, st_cur_col, sizeof(st_done_col));
        memcpy(st_cur_raw, raw, 16); memcpy(st_cur_col, col, sizeof(st_cur_col));
        pal_have = true;
    }
    // цвета точек кадра idx (512 x 256, как render512) с палитрой по лучу. raw -- байты BBGGGRRR (можно nullptr),
    // col -- цвета в формате палитры эмулятора; cur_* -- палитра сейчас (без записей -- как есть)
    void colorize(const uint8_t * idx, uint32_t * col, uint8_t * raw, const uint8_t * cur_raw, const uint32_t * cur_col)
    {
        uint8_t pr[16]; uint32_t pc[16];
        const std::vector<PalEv> * ev = &ev_done;
        if (pal_have) { memcpy(pr, st_done_raw, 16); memcpy(pc, st_done_col, sizeof pc); }
        else { memcpy(pr, cur_raw, 16); memcpy(pc, cur_col, sizeof pc); ev = nullptr; }
        size_t k = 0, n = ev ? ev->size() : 0;
        auto apply = [&](const PalEv & e) {
            int cell = e.cell;
            if (e.pic) cell = idx[(e.t / 768 - PIC_L0) * 512 + (e.t % 768 - PIC_X0)];
            pr[cell & 15] = e.raw; pc[cell & 15] = e.col;
        };
        for (int y = 0; y < 256; ++y) {
            uint32_t lt = (uint32_t)((PIC_L0 + y) * 768 + PIC_X0);
            for (int x = 0; x < 512; ++x) {
                while (k < n && (*ev)[k].t <= lt + x) apply((*ev)[k++]);
                uint8_t i = idx[y * 512 + x] & 15;
                col[y * 512 + x] = pc[i];
                if (raw) raw[y * 512 + x] = pr[i];
            }
        }
    }

    // кадр VGA на место картинки телевизионного кадра (основное окно оболочки показывает VGA): px -- кадр TV
    // W x H в формате палитры pal (io.Palette), рамка border точек слева; строка кадра ty = строка растра - (312 - H),
    // картинка -- строки растра 40..295, по 512 точек (кадр VGA 512, в режиме 256 точка VGA -- две)
    void compose(uint32_t * px, int W, int H, int border, const uint32_t * pal, const uint8_t * rawpal)
    {
        static uint8_t idx[512 * 256];
        static uint32_t cols[512 * 256];
        render512(idx);
        colorize(idx, cols, nullptr, rawpal, pal);
        for (int y = 0; y < 256; ++y) {
            int ty = 40 + y - (312 - H);
            if (ty < 0 || ty >= H) continue;
            uint32_t * d = px + (size_t)ty * W + border;
            const uint32_t * s = cols + y * 512;
            for (int x = 0; x < 512 && border + x < W; ++x) d[x] = s[x];
        }
    }
};

extern VgaDbuf g_vga;
