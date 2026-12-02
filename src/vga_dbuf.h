#pragma once
// ComboLite rev5: VGA-выход платы и двойной буфер (порт 3Fh). Спецификация -- VGA-DBUF-BLIT.md, разделы 1-2;
// прошивка -- ветка rev5-dbuf, doc/DBUF.md. Блиттера (разряды 2-7 записи) нет.
//
// Плата подслушивает записи процессора в 8000h-FFFFh основного ОЗУ (зеркало). Записи в квазидиск (окна, стек в
// квазидиск) в основное ОЗУ эмулятора и не попадают, поэтому зеркало = основное ОЗУ 8000h-FFFFh, как его видит ядро.
// VGA без режима показывает зеркало по лучу (как телевизор: строка берётся, когда луч машины её проходит).
// В режиме VGA показывает снимок, сделанный по «кадр готов» (OUT 3Fh,3). Модель времени:
//   - снимок берётся в момент OUT (запись до OUT в кадр попадает, после -- нет);
//   - копия идёт COPY0 + COPYROW на каждую строку памяти, менявшуюся с прошлого снимка той же чётности (первый
//     снимок после входа -- весь экран): по стенду tb_dbuf.v весь экран 4,2 мс, 20 строк 0,45 мс;
//   - показ переключается с начала первого кадра VGA после конца копии; до этого стоит «занято» (разряд 1);
//   - кадры VGA идут сами по себе, HZ раз в секунду (60, у 50-герцовых режимов 50), не в такт кадрам машины.
// Записи в видеопамять, пока стоит «занято», -- нарушение правила платы (могли попасть в кадр наполовину):
// ядро их считает (viol_bytes по итогу «занято»: байты, отличные от снимка), в снимок они не идут.
// Палитра и бордюр на VGA идут по лучу, как без режима: снимок хранит только байты и прокрутку.
#include <cstdint>
#include <cstring>

struct VgaDbuf {
    // настройка
    bool present = false;            // плата rev5 с буфером есть: IN 3Fh = 5xh; иначе FFh, OUT 3Fh никуда
    int hz = 60;                     // кадры VGA
    // такты 3 МГц
    static const int CPU_HZ = 3000000;
    static const int COPY0 = 330;    // проход 256 строк без копирования (0,45 мс - 20 строк)
    static const int COPYROW = 48;   // строка памяти: 128 байт (4,2 мс / 256 ~ 16 мкс)

    // состояние
    uint64_t now = 0;                // такты с пуска (Board::single_step)
    bool mode = false, busy = false;
    uint64_t switch_at = 0;          // начало кадра VGA, с которого показ переключится (busy до него)
    int par = 0;                     // чётность показанного снимка
    uint8_t snap[2][0x8000];         // снимки (байты в раскладке Memory::bytes: (адрес<<2)|план)
    uint8_t snap_scroll[2] = {0xff, 0xff};
    bool snap_full[2] = {true, true};// снимок целый -- следующая копия в него только по грязным строкам
    int pend = 0;                    // чётность снимка, ждущего показа
    // VGA без режима: строки по лучу
    uint8_t beam[256][128], beam_done[256][128];
    int beam_scroll = 0xff, last_line = -1, scroll_now = 0xff;
    // счёт
    uint32_t n_ready = 0;            // принятых «кадр готов» (и входов)
    uint32_t n_shown = 0;            // показанных снимков
    uint32_t n_ready_busy = 0;       // «кадр готов» при стоящем «занято» (не принят)
    uint32_t viol_bytes = 0, viol_frames = 0;   // записи в экран при «занято»
    uint32_t last_copy_rows = 0;
    uint64_t busy_cycles = 0;        // сумма тактов с «занято»
    uint64_t busy_from = 0;

    const uint8_t * ram = nullptr;   // Memory::buffer(): основное ОЗУ 0..FFFF (видео -- 8000h..FFFFh)
    // Второй холст (слой блиттера, VGA-DBUF-BLIT.md ред. 2, режимы 3Fh,4/5/7): 256x256 точек по 4 разряда цвета и
    // маска; при показе кадра VGA точка с маской берётся из холста. Пока пуст: сюда встанет общее с ESP ядро блиттера на C
    uint8_t layer[256 * 256] = {};   // индекс цвета 0..15
    uint8_t layer_mask[256 * 256] = {};
    bool layer_on = false;

    uint64_t vga_period() const { return (uint64_t)CPU_HZ / (uint64_t)hz; }

    void reset()
    {
        mode = busy = false; n_ready = n_shown = 0;
        snap_full[0] = snap_full[1] = true;
    }

    void update()
    {
        if (busy && now >= switch_at) {
            busy = false;
            busy_cycles += switch_at - busy_from;
            par = pend; ++n_shown;
            // всё, что изменилось в видеопамяти после снимка, пока стояло «занято», -- нарушение
            uint32_t d = 0;
            const uint8_t * s = snap[par];
            for (int i = 0; i < 0x8000; ++i) if (s[i] != ram[0x8000 + i]) ++d;
            if (d) { viol_bytes += d; ++viol_frames; }
        }
    }

    void take()
    {
        int q = par ^ 1;
        uint8_t * s = snap[q];
        uint32_t rows = 0;
        if (snap_full[q]) {
            rows = 256;
        } else {
            // строка памяти r: байты (c<<8|r) всех колонок и планов -> в раскладке bytes: ((c<<8|r)<<2)|p
            for (int r = 0; r < 256; ++r) {
                bool dirty = false;
                for (int c = 0; c < 32 && !dirty; ++c) {
                    int o = ((c << 8) | r) << 2;
                    dirty = memcmp(s + o, ram + 0x8000 + o, 4) != 0;
                }
                if (dirty) ++rows;
            }
        }
        memcpy(s, ram + 0x8000, 0x8000);
        snap_full[q] = false;
        snap_scroll[q] = (uint8_t)scroll_now;
        last_copy_rows = rows;
        uint64_t done = now + COPY0 + (uint64_t)rows * COPYROW;
        uint64_t P = vga_period();
        switch_at = (done / P + 1) * P;
        busy = true; busy_from = now; pend = q;
        ++n_ready;
    }

    int in()
    {
        if (!present) return 0xff;
        update();
        return 0x50 | (busy ? 2 : 0) | (mode ? 1 : 0);
    }

    void out(int w8)
    {
        if (!present) return;
        update();
        if (w8 & 0x80) return;                       // почтовый ящик блиттера: не сделан
        if (!(w8 & 1)) {                             // выход: VGA снова по лучу
            if (busy) busy_cycles += now - busy_from;
            mode = busy = false;
            snap_full[0] = snap_full[1] = true;
            return;
        }
        if (!mode) {                                 // вход: сам объявляет кадр готовым
            mode = true;
            snap_full[0] = snap_full[1] = true;
            if (busy) { ++n_ready_busy; return; }
            take();
            return;
        }
        if (w8 & 2) {
            if (busy) { ++n_ready_busy; return; }
            take();
        }
    }

    // каждую команду (Board::single_step): строки VGA без режима -- по лучу
    void step(uint64_t cycles, int raster_line, int scroll)
    {
        now = cycles; scroll_now = scroll;
        if (busy && now >= switch_at) update();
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
        for (int y = 0; y < 256; ++y) {
            const uint8_t * row;
            uint8_t tmp[128];
            if (mode) {
                int r = (snap_scroll[par] - y) & 0xff;
                for (int c = 0; c < 32; ++c) memcpy(tmp + c * 4, snap[par] + (((c << 8) | r) << 2), 4);
                row = tmp;
            } else row = beam_done[y];
            for (int c = 0; c < 32; ++c) {
                uint8_t p0 = row[c * 4], p1 = row[c * 4 + 1], p2 = row[c * 4 + 2], p3 = row[c * 4 + 3];
                for (int b = 7; b >= 0; --b)
                    *idx++ = (uint8_t)(((p0 >> b) & 1) << 3 | ((p1 >> b) & 1) << 2 | ((p2 >> b) & 1) << 1 | ((p3 >> b) & 1));
            }
        }
        if (layer_on) {                              // сведение со слоем блиттера
            idx -= 256 * 256;
            for (int i = 0; i < 256 * 256; ++i) if (layer_mask[i]) idx[i] = layer[i] & 15;
        }
    }
};

extern VgaDbuf g_vga;
