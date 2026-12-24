#pragma once
#include <stdlib.h>

#include <stdio.h>
#include <string.h>
#include <functional>
#include "keyboard.h"
#include "8253.h"
#include "ay.h"
#include "fd1793.h"
#include "hdd.h"
#include "combolite.h"
#include "vga_dbuf.h"
#include "i8080.h"
#include "wav.h"
#include "mouse.h"

#include "serialize.h"

class IO {
private:
    uint32_t palette[16];

    Memory & kvaz;
    Keyboard & keyboard;
    I8253 & timer;
    FD1793 & fdc;
    AY & ay;
    WavPlayer & tape_player;

    uint8_t CW, PA, PB, PC, PIA1_last;
    uint8_t HS = 0;                 // ComboLite rev5: порт 3Bh, сдвиг картинки влево на n точек (0..255)
    uint8_t CW2, PA2, PB2, PC2;

    uint8_t joy_0e, joy_0f;

    int outport;
    int outbyte;
    int palettebyte;
public:
    VectorMouse mouse;      // KTSerg mouse, port D4h

    std::function<void(int)> onborderchange;
    std::function<void(bool)> onmodechange;
    std::function<void(bool)> onruslat;
    std::function<uint32_t(uint8_t,uint8_t,uint8_t)> rgb2pixelformat;

    std::function<int(uint32_t,uint8_t)> onread;
    std::function<void(uint32_t,uint8_t)> onwrite;

    // НЖМД: регистры ATA на портах 50h..58h. Без образа молчит, и система
    // решает, что винчестера нет, -- ровно как было до него.
    Hdd hdd;

    // ComboLite: канал к ESP на 59h/5Ah (combolite.h). Без --combolite молчит.
    ComboLite combo;

    void enable_combolite()
    {
        static Memory * mem;
        mem = &this->kvaz;
        combo.enable([]() -> uint8_t { return mem->get_last_control(); });
        combo.enable_pcm(mem, Options.combolite_music);
        combo.set_hdd([this](uint32_t lba, uint8_t * buf) -> int { return this->hdd.read_sector(lba, buf); });
        // образ .fdd и дискета винчестера на плате - один файл: подключаем с тем, что на винте, а
        // записанное дисководом пишем и на винт
        combo.vfd_cb = [this](int letter, const std::string & path) {
            this->fdc.vfd(0, "");               // прежний - дописать в его файл
            this->hdd.sync();
            if (!letter || path.empty()) return;
            this->hdd.to_fdd(path);
            long base = this->hdd.fdd_base(path);
            this->fdc.vfd(letter, path, [this, base](int off, uint8_t v) { this->hdd.from_fdd(base, off, v); });
        };
        combo.kd_flush_cb = [](int n, const std::string & path) {
            static uint16_t pend = 0;
            pend |= mem->take_kd_dirty();
            int mask = (pend >> (8 * n)) & 0xff;
            pend &= ~(0xff << (8 * n));
            FILE * f = fopen(path.c_str(), "r+b");
            if (!f) f = fopen(path.c_str(), "w+b");
            if (!f) return;
            std::vector<uint8_t> b(0x8000);
            for (int i = 0; i < 8; ++i) {
                if (!(mask & (1 << i))) continue;
                mem->export_bytes(b.data(), 0x10000 + n * 0x40000 + i * 0x8000, 0x8000);
                fseek(f, i * 0x8000L, SEEK_SET);
                fwrite(b.data(), 1, b.size(), f);
            }
            fclose(f);
            fprintf(stderr, "combolite: quasi-disk %d blocks %02x -> %s\n", n + 1, mask, path.c_str());
        };
        // подставной загрузчик, вход в настройку по АР2, настройки платы между запусками;
        // для оболочки Godot -- переменные окружения COMBOLITE_BOOT (rom|power|vvod), COMBOLITE_SD
        int boot = Options.combolite_boot;
        if (const char * e = getenv("COMBOLITE_BOOT")) {
            boot = !strcmp(e, "rom") ? 0 : !strcmp(e, "power") ? 1 : !strcmp(e, "vvod") ? 2 : boot;
        }
        std::string sd = Options.combolite_sd;
        if (const char * e = getenv("COMBOLITE_SD")) sd = e;
        combo.enable_setup(mem, boot, Options.combolite_settings, sd);
    }

public:
    IO(Memory & _memory, Keyboard & _keyboard, I8253 & _timer, FD1793 & _fdc, 
            AY & _ay, WavPlayer & _tape_player) 
        : kvaz(_memory), keyboard(_keyboard), timer(_timer), fdc(_fdc), ay(_ay),
        tape_player(_tape_player),
        CW(0x08), PA(0xff), PB(0xff), PC(0xff), CW2(0), PA2(0xff), PB2(0xff), PC2(0xff)
    {
        for (unsigned i = 0; i < sizeof(palette)/sizeof(palette[0]); ++i) {
            palette[i] = 0xff000000;
        }
        outport = outbyte = palettebyte = -1;
        joy_0e = joy_0f = 0xff;
    }

    void yellowblue()
    {
        // Create boot-time yellow/blue yeblette using correct pixelformat
        for (int i = 0; i < 16; ++i) {
            if (i & 2) {
                this->palette[i] = rgb2pixelformat(5, 5, 0); 
            } 
            else {
                this->palette[i] = rgb2pixelformat(0, 0, 2); 
            }
        }
    }

    int input(int port)
    {
        int result = 0xff;
        
        switch(port) {
            case 0x00:
                result = 0xff;
                break;
            case 0x01:
                {
                /* PC.low input ? */
                auto pclow = (this->CW & 0x01) ? 0x0b : (this->PC & 0x0f);
                /* PC.high input ? */
                auto pcupp = (this->CW & 0x08) ? 
                    ((this->tape_player.sample() << 4) |
                     (this->keyboard.ss ? 0 : (1 << 5)) |
                     (this->keyboard.us ? 0 : (1 << 6)) |
                     (this->keyboard.rus ? 0 : (1 << 7))) : (this->PC & 0xf0);
                result = pclow | pcupp;
                }
                break;
            case 0x02:
                if ((this->CW & 0x02) != 0) {
                    result = this->keyboard.read(~this->PA); // input
                } else {
                    result = this->PB;       // output
                }
                break;
            case 0x03:
                if ((this->CW & 0x10) == 0) { 
                    result = this->PA;       // output
                } else {
                    result = 0xff;          // input
                }
                break;

            case 0x04:
                result = this->CW2;
                break;
            case 0x05:
                result = this->PC2;
                // V06X_LPT=1 -- сказать программе, что принтер готов. Разряд 0
                // порта 05 -- это «занят»: CO крутится в 30B4, пока он взведён
                // (IN 05h / ANI 01h / JNZ -- ждать), и печатает, когда снят.
                // Готовность -- это СНЯТЫЙ разряд, а не взведённый; пока было
                // наоборот, печать не доходила до конца ни в одном сценарии.
                if (getenv("V06X_LPT")) result &= ~1;
                break;
            case 0x06:
                result = this->PB2;
                break;
            case 0x07:
                result = this->PA2;
                break;

                // Timer
            case 0x08:
            case 0x09:
            case 0x0a:
            case 0x0b:
                {   // V06X_PITRD (board.cpp): кадр, строка растра, пиксель, байт и PC каждого чтения счётчика 0
                    extern void (*g_pitrd_hook)(int port, int val);
                    int v = this->timer.read(~(port & 3));
                    if (g_pitrd_hook) g_pitrd_hook(port, v);
                    return v;
                }

                // Joystick "C"
            case 0x0e:
                return this->joy_0e;
            case 0x0f:
                return this->joy_0f;

            case 0x14:
            case 0x15:
                result = this->ay.read(port & 1);
                break;

            case 0x18: // fdc data
                result = this->fdc.read(3);
                break;
            case 0x19: // fdc sector
                result = this->fdc.read(2);
                break;
            case 0x1a: // fdc track
                result = this->fdc.read(1);
                break;
            case 0x1b: // fdc status
                result = this->fdc.read(0);
                break;
            case 0x1c: // fdc control - readonly
                //result = this->fdc.read(4);
                break;

            case 0x50: case 0x51: case 0x52: case 0x53:  // НЖМД: регистры ATA
            case 0x54: case 0x55: case 0x56: case 0x57:
            case 0x58:                                   // ... и старший байт
                result = this->hdd.read(port - 0x50);
                break;
            case 0x28: case 0x29: case 0x2a:             // ComboLite: модем, UART 16550
            case 0x2b: case 0x2c: case 0x2d:
                result = this->combo.in(port);
                break;
            case 0x3c:                                   // ComboLite rev5: почта проигрывателя PCM
                result = this->combo.pcm_in();
                break;
            case 0x3e:                                   // ComboLite rev5: копировщик винт -> проигрыватель
                result = this->combo.cpy_in();
                break;
            case 0x3d:                                   // ComboLite rev5: громкость источников смесителя
                result = this->combo.mix_in();
                break;
            case 0x3f:                                   // ComboLite rev5: двойной буфер VGA (vga_dbuf.h)
                result = g_vga.in();
                break;
            case 0xd4:
                result = this->mouse.read();
                break;
            default:
                break;
        }

        if (this->onread) {
            int hookresult = this->onread((uint32_t)port, (uint8_t)result);
            if (hookresult != -1) {
                result = hookresult;
            }
        }

        return result;
    }

    void output(int port, int w8) {
        if (this->onwrite) {
            this->onwrite((uint32_t)port, (uint8_t)w8);
        }
        if (port == 0x3f) {                          // двойной буфер VGA: «кадр готов» -- в момент OUT
            g_vga.out(w8);
            return;
        }
        if (port == 0xd4) {
            // no raster timing for the mouse: the next IN must see the register
            this->mouse.write(w8);
            return;
        }
        this->outport = port;
        this->outbyte = w8;

        //if (port == 0x02) {
        //    this->onmodechange((w8 & 0x10) != 0);
        //}
        #if 0
        /* debug print from guest */
        switch (port) {
            case 0x77:  
                this->str1 += w8.toString(16) + " ";
                break;
            case 0x79:
                if (w8 != 0) {
                    this->str1 += String.fromCharCode(w8);
                } else {
                    console.log(this->str1);
                    this->str1 = "";
                }
        }
        #endif
    }

    void realoutput(int port, int w8) {
        bool ruslat;
        switch (port) {
            // PIA 
            case 0x00:
                this->PIA1_last = w8;
                ruslat = this->PC & 8;
                if ((w8 & 0x80) == 0) {
                    // port C BSR: 
                    //   bit 0: 1 = set, 0 = reset
                    //   bit 1-3: bit number
                    int bit = (w8 >> 1) & 7;
                    if ((w8 & 1) == 1) {
                        this->PC |= 1 << bit;
                    } else {
                        this->PC &= ~(1 << bit);
                    }
                    //this->ontapeoutchange(this->PC & 1);
                } else {
                    this->CW = w8;
                    this->realoutput(1, 0);
                    this->realoutput(2, 0);
                    this->realoutput(3, 0);
                }
                this->combo.pc3((this->PC & 8) != 0);     // конец загрузки подставного загрузчика (fakerom.v)
                if (((this->PC & 8) != ruslat) && this->onruslat) {
                    this->onruslat((this->PC & 8) == 0);
                }
                // if (debug) {
                //     console.log("output commit cw = ", this->CW.toString(16));
                // }
                break;
            case 0x01:
                this->PIA1_last = w8;
                ruslat = this->PC & 8;
                this->PC = w8;
                //this->ontapeoutchange(this->PC & 1);
                this->combo.pc3((this->PC & 8) != 0);
                if (((this->PC & 8) != ruslat) && this->onruslat) {
                    this->onruslat((this->PC & 8) == 0);
                }
                break;
            case 0x02:
                this->PIA1_last = w8;
                this->PB = w8;
                this->onborderchange(this->PB & 0x0f);
                this->onmodechange((this->PB & 0x10) != 0);
                break;
            case 0x03:
                this->PIA1_last = w8;
                this->PA = w8;
                break;
                // PPI2
            case 0x04:
                this->CW2 = w8;
                break;
            case 0x05:
                this->PC2 = w8;
                break;
            case 0x06:
                this->PB2 = w8;
                break;
            case 0x07:
                this->PA2 = w8;
                break;

                // Timer
            case 0x08:
            case 0x09:
            case 0x0a:
            case 0x0b:
                {   // V06X_PITLOG=путь: время (мс), порт, байт и PC каждой записи в ВИ53 (щелчки таймера)
                    extern unsigned long long g_clk1m5;
                    static FILE * f = nullptr; static int st = -1;
                    if (st < 0) { const char * p = getenv("V06X_PITLOG"); st = p && *p && (f = fopen(p, "w")); }
                    if (f) { fprintf(f, "%.3f %02X %02X %04X\n", g_clk1m5 / 1500.0, port, w8, i8080cpu::i8080_pc()); fflush(f); }
                }
                this->timer.write((~port & 3), w8);
                break;

            case 0x0c:
            case 0x0d:
            case 0x0e:
            case 0x0f:
                this->palettebyte = w8;
                break;
            case 0x10:
                // kvas 
                this->kvaz.control_write(w8);
                break;
            case 0x11:
                // второй квазидиск; без второго --edd платы нет и порт молчит
                this->kvaz.control_write2(w8);
                break;
            case 0x14:
            case 0x15:
                {   extern void (*g_pitrd_hook)(int port, int val);   // V06X_PITRD: и записи в AY
                    if (g_pitrd_hook) g_pitrd_hook(port, w8);
                }
                this->ay.write(port & 1, w8);
                break;

            case 0x18: // fdc data
                this->fdc.write(3, w8);
                break;
            case 0x19: // fdc sector
                this->fdc.write(2, w8);
                break;
            case 0x1a: // fdc track
                this->fdc.write(1, w8);
                break;
            case 0x1b: // fdc command
                this->fdc.write(0, w8);
                break;
            case 0x1c: // fdc control
                this->fdc.write(4, w8);
                break;

            case 0x50: case 0x51: case 0x52: case 0x53:  // НЖМД: регистры ATA
            case 0x54: case 0x55: case 0x56: case 0x57:
            case 0x58:                                   // ... и старший байт
                this->hdd.write(port - 0x50, w8);
                break;
            case 0x28: case 0x29: case 0x2a:             // ComboLite: модем, UART 16550
            case 0x2b: case 0x2c: case 0x2d:
                this->combo.out(port, w8);
                break;
            case 0x3c:                                   // ComboLite rev5: почта проигрывателя PCM
                this->combo.pcm_out(w8);
                break;
            case 0x3e:                                   // ComboLite rev5: копировщик винт -> проигрыватель
                this->combo.cpy_out(w8);
                break;
            case 0x3d:                                   // ComboLite rev5: громкость источников смесителя
                this->combo.mix_out(w8);
                break;
            case 0x3b:                                   // ComboLite rev5: горизонтальная прокрутка VGA
                this->HS = (uint8_t)w8;
                break;
            case 0x39: case 0x3a:                        // метки замера Gobliiins (GOB_MEAS, GOB_IRQM): в журнал V06X_PITRD
                {   extern void (*g_pitrd_hook)(int port, int val);
                    if (g_pitrd_hook) g_pitrd_hook(port, w8);
                }
                break;
            default:
                break;
        }
    }

    void commit() 
    {
        if (this->outport != -1) {
            //printf("commit: %02x = %02x\n", this->outport, this->outbyte);
            this->realoutput(this->outport, this->outbyte);
            this->outport = this->outbyte = -1;
        }
    }

    int pal_line = 0, pal_pix = 0;      // растр на момент записи палитры (filler), для журнала VGA
    void commit_palette(int index) 
    {
        int w8 = this->palettebyte;
        if (w8 == -1 && this->outport == 0x0c) {
            w8 = this->outbyte;
            this->outport = this->outbyte = -1;
        }
        if (w8 != -1) {
            int b = (w8 & 0xc0) >> 6;
            int g = (w8 & 0x38) >> 3;
            int r = (w8 & 0x07);

            this->palette[index] = rgb2pixelformat(r,g,b);
            this->combo.rawpal[index & 15] = (uint8_t)w8;     // TERM.COM вернёт её на выходе
            if (g_vga.present) g_vga.pal_event(this->pal_line, this->pal_pix, index & 15, (uint8_t)w8, this->palette[index]);
            //printf("commit palette: %02x = %02x\n", index, this->palette[index]);
            this->palettebyte = -1;
        }
    }

    int BorderIndex() const 
    {
        return this->PB & 0x0f;
    }

    int ScrollStart() const 
    {
        return this->PA;
    }

    int HScroll() const { return this->HS; }
    // сброс узлов платы ComboLite, которых нет у «Вектора»: сдвиг 3Bh, смеситель, проигрыватель PCM и копировщик 3Eh.
    // Двойной буфер и блиттер (порт 3Fh) сбрасывает g_vga.reset()
    void combolite_reset() { this->HS = 0; this->combo.machine_reset(); }

    bool Mode512() const 
    {
        return (this->PB & 0x10) != 0;
    }

    int TapeOut() const 
    {
        return this->PC & 1;
    }

    int Covox() const 
    {
        return this->PA2;
    }

    uint32_t Palette(int index) const
    {
        return this->palette[index];
    }

    Keyboard & the_keyboard() const
    {
        return this->keyboard;
    }

    // same as joystick "C", active 0
    void set_joysticks(int j0e, int j0f)
    {
        this->joy_0e = j0e;
        this->joy_0f = j0f;

        // USPID = PA2
        uint8_t inv = ~j0e;
        this->PA2 = ((inv & 0x40) >> 3) | // button
            ((inv & 0x02) << 3) | // left
            ((inv & 0x08) << 2) | // down
            ((inv & 0x01) << 6) | // right
            ((inv & 0x04) << 5);

        // PU0
        this->PB2 = j0e;              
    }

    void serialize(std::vector<uint8_t> & to)
    {
        std::vector<uint8_t> tmp;
        uint8_t * palette_bytes = reinterpret_cast<uint8_t *>(palette);
        tmp.insert(tmp.end(), palette_bytes, palette_bytes + sizeof(palette));
        tmp.push_back(CW);
        tmp.push_back(PA);
        tmp.push_back(PB);
        tmp.push_back(PC);
        tmp.push_back(PIA1_last);
        tmp.push_back(CW2);
        tmp.push_back(PA2);
        tmp.push_back(PB2);
        tmp.push_back(PC2);
        timer.raw_save(tmp);        // ВИ53: без него игра после загрузки снимка ждёт перезарядки часов луча вечно

        SerializeChunk::insert_chunk(to, SerializeChunk::IO, tmp);
    }

    void deserialize(std::vector<uint8_t>::iterator it, uint32_t size)
    {
        std::copy(it, it + sizeof(this->palette), reinterpret_cast<uint8_t *>(this->palette));
        it += sizeof(palette);
        CW = *it++;
        PA = *it++;
        PB = *it++;
        PC = *it++;
        PIA1_last = *it++;
        CW2 = *it++;
        PA2 = *it++;
        PB2 = *it++;
        PC2 = *it++;
        if (size >= sizeof(this->palette) + 9 + timer.raw_size()) timer.raw_load(&*it);

        if (this->onmodechange) this->onmodechange((this->PB & 0x10) != 0);
        if (this->onborderchange) this->onborderchange(this->PB & 0x0f);
        if (this->onruslat) this->onruslat((this->PC & 8) == 0);
    }
};
