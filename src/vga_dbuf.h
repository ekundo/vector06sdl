#pragma once
// ComboLite rev5: VGA-выход платы и двойной буфер (порт 3Fh). Спецификация -- VGA-DBUF-BLIT.md, раздел 2;
// прошивка -- ветка rev5-dbuf (doc/DBUF.md, hdl/fb_snap.v). Блиттера (разряды 2-7 записи) нет.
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
    // Второй холст (слой блиттера, VGA-DBUF-BLIT.md ред. 2, режимы 3Fh,4/5/7): 256x256 точек по 4 разряда цвета и
    // маска; при показе кадра VGA точка с маской берётся из холста. Пока пуст: сюда встанет общее с ESP ядро блиттера на C
    uint8_t layer[256 * 256] = {};   // индекс цвета 0..15
    uint8_t layer_mask[256 * 256] = {};
    bool layer_on = false;

    uint64_t vga_period() const { return (uint64_t)CPU_HZ / (uint64_t)hz; }
    bool busy() const { return phase != 0 || pend_ready; }

    void reset()
    {
        mode = false; phase = 0; pend_ready = false; n_ready = n_shown = 0; busy_from = 0;
        snap_full[0] = snap_full[1] = true;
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
        q = par ^ 1;
        snap_scroll[q] = (uint8_t)scroll_now;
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
        update();
        return 0x50 | (busy() ? 2 : 0) | (mode ? 1 : 0);
    }

    void out(int w8)
    {
        if (!present) return;
        update();
        if (w8 & 0x80) return;                       // почтовый ящик блиттера: не сделан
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
    void step(uint64_t cycles, int raster_line, int scroll)
    {
        now = cycles; scroll_now = scroll;
        if (phase) update();
        if (raster_line == last_line) return;
        last_line = raster_line;
        if (raster_line == 40) beam_scroll = scroll;
        if (raster_line >= 40 && raster_line < 296) {
            int y = raster_line - 40, r = (beam_scroll - y) & 0xff;
            for (int c = 0; c < 32; ++c) memcpy(&beam[y][c * 4], ram + 0x8000 + (((c << 8) | r) << 2), 4);
        } else if (raster_line == 296) {
            memcpy(beam_done, beam, sizeof(beam));
        }
    }

    // кадр VGA 256x256: индексы цветов (разряд 3 -- план 8000h, ... разряд 0 -- план E000h)
    void render(uint8_t * idx)
    {
        update();
        uint8_t * out0 = idx;
        const uint8_t * src = exact ? half[par] : strict[par];
        for (int y = 0; y < 256; ++y) {
            const uint8_t * row_;
            uint8_t tmp[128];
            if (mode && n_shown) {
                int r = (snap_scroll[par] - y) & 0xff;
                for (int c = 0; c < 32; ++c) memcpy(tmp + c * 4, src + (((c << 8) | r) << 2), 4);
                row_ = tmp;
            } else row_ = beam_done[y];
            for (int c = 0; c < 32; ++c) {
                uint8_t p0 = row_[c * 4], p1 = row_[c * 4 + 1], p2 = row_[c * 4 + 2], p3 = row_[c * 4 + 3];
                for (int b = 7; b >= 0; --b)
                    *idx++ = (uint8_t)(((p0 >> b) & 1) << 3 | ((p1 >> b) & 1) << 2 | ((p2 >> b) & 1) << 1 | ((p3 >> b) & 1));
            }
        }
        if (layer_on)                                // сведение со слоем блиттера
            for (int i = 0; i < 256 * 256; ++i) if (layer_mask[i]) out0[i] = layer[i] & 15;
    }

    // кадр VGA на место картинки телевизионного кадра (основное окно оболочки показывает VGA): px -- кадр TV
    // W x H в формате палитры pal (io.Palette), рамка border точек слева; строка кадра ty = строка растра - (312 - H),
    // картинка -- строки растра 40..295, по 512 точек (точка VGA -- две)
    void compose(uint32_t * px, int W, int H, int border, const uint32_t * pal)
    {
        static uint8_t idx[256 * 256];
        render(idx);
        for (int y = 0; y < 256; ++y) {
            int ty = 40 + y - (312 - H);
            if (ty < 0 || ty >= H) continue;
            uint32_t * d = px + (size_t)ty * W + border;
            const uint8_t * s = idx + y * 256;
            for (int x = 0; x < 256 && border + 2 * x + 1 < W; ++x) d[2 * x] = d[2 * x + 1] = pal[s[x]];
        }
    }
};

extern VgaDbuf g_vga;
