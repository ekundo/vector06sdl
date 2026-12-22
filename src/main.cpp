#include <iostream>
#include <fstream>
#include <iterator>

#include "memory.h"
#include "vio.h"
#include "vga_dbuf.h"
#include "tv.h"
#include "board.h"
#include "combolite/setuphost.h"
#include "emulator.h"
#include "options.h"
#include "keyboard.h"
#include "8253.h"
#include "sound.h"
#include "ay.h"
#include "wav.h"
#include "server.h"
#include "SDL.h"
#include "util.h"
#include "version.h"
#include "debug.h"

#if HAVE_GPERFTOOLS
#include <gperftools/profiler.h>
#endif

#include "scriptnik.h"

void load_edd(Memory & memory)
{
    for (unsigned i = 0; i < Options.eddfile.size(); ++i) {
        //printf("Loading EDD: %s\n", Options.eddfile[i].c_str());
        memory.init_from_vector(util::load_binfile(Options.eddfile[i]),
                0x10000 + 0x40000 * i);
    }
}

static void save_edd_at_exit(Memory & memory)
{
    const char * path = getenv("V06X_EDD_SAVE");
    if (path && Options.eddfile.size()) {
        memory.save_edd(path, 0x10000, 0x40000);
        fprintf(stderr, "квазидиск сохранён в %s\n", path);
    }
    const char * path2 = getenv("V06X_EDD_SAVE2");
    if (path2 && Options.eddfile.size() > 1) {
        memory.save_edd(path2, 0x50000, 0x40000);
        fprintf(stderr, "второй квазидиск сохранён в %s\n", path2);
    }
}

void load_rom(Memory & memory)
{
    memory.init_from_vector(util::load_binfile(Options.romfile), 
            Options.rom_org);
}

void load_one_disk(FD1793 & fdc, int index, const std::string & path)
{
    fdc.disk(index).attach(path);
}

void load_wav(Wav & wav, const std::string & path)
{
    if (!wav.set_bytes(util::load_binfile(path))) {
        printf("Warning: error loading wav file %s\n", path.c_str());
    }
}

void load_disks(FD1793 & fdc)
{
    for (unsigned i = 0; i < Options.fddfile.size(); ++i) {
        load_one_disk(fdc, i, Options.fddfile[i]);
    }
}

/* This block must be de-staticized, but currently trying to do so breaks tests */
Memory memory;
Debug debug(&memory);
FD1793 fdc;
Wav wav;
WavPlayer tape_player(wav);
Keyboard keyboard;
I8253 timer;
TimerWrapper tw(timer);
AY ay;
AYWrapper aw(ay);
Soundnik soundnik(tw, aw);
IO io(memory, keyboard, timer, fdc, ay, tape_player);
TV tv;
PixelFiller filler(memory, io, tv);
Board board(memory, io, filler, soundnik, tv, tape_player, debug);

GdbServer gdbserver(board);

Scriptnik scriptnik;

void bootstrap_scriptnik()
{
    using namespace i8080cpu;

    int script_size = 0;
    for (auto & scriptfile : Options.scriptfiles) {
        script_size += scriptnik.append_from_file(scriptfile);
    }

    for (auto & arg : Options.scriptargs) {
        scriptnik.append_arg(arg);
    }

    if (script_size) {
        printf("Bootstrapping scriptnik...\n");

        scriptnik.loadwav = [](const std::string & filename) {
            load_wav(wav, filename);
            return 0;
        };

        // probably same as lambda..
        board.hooks.frame = std::bind(&Scriptnik::onframe, &scriptnik,
                std::placeholders::_1);

        tape_player.hooks.finished = 
            std::bind(&Scriptnik::onwavfinished, &scriptnik, std::placeholders::_1);

        scriptnik.keydown = [](int scancode) {
            SDL_KeyboardEvent e;
            e.keysym.scancode = (SDL_Scancode)scancode;
            io.the_keyboard().key_down(e);
        };

        scriptnik.mouse = [](int x, int y, int b) {   // мышь KTSerg (D4h) из сценария
            io.mouse.host_move(x, y);
            io.mouse.host_buttons(b & 0xff);
            int w = (int8_t)((b >> 8) & 0xff);  // разряды 15:8 - шаги колеса со знаком
            if (w) io.mouse.host_wheel(w);
        };

        scriptnik.save_state = [](const std::string & path) {
            std::vector<uint8_t> v; board.serialize(v);
            std::ofstream f(path, std::ios::binary); f.write((const char *)v.data(), v.size());
            fprintf(stderr, "state saved %s %zu\n", path.c_str(), v.size());
        };

        scriptnik.keyup = [](int scancode) {
            SDL_KeyboardEvent e;
            e.keysym.scancode = (SDL_Scancode)scancode;
            io.the_keyboard().key_up(e);
        };

        scriptnik.insert_breakpoint = [](int type, int addr, int kind) {
            board.ioread = -1;
            return board.insert_breakpoint(type, addr, kind);
        };
        scriptnik.script_attached = []() {
            board.ioread = -1;
            return board.debugger_attached();
        };
        scriptnik.script_detached = []() {
            board.ioread = -1;
            return board.debugger_detached();
        };
        scriptnik.script_break = []() {
            board.ioread = -1;
            return board.debugger_break();
        };
        scriptnik.script_continue = []() {
            return board.debugger_continue();
        };
        board.onbreakpoint = []() {
            scriptnik.onbreakpoint();
        };
        scriptnik.read_register = [](const std::string & reg) {
            if (reg == "a") return i8080_regs_a();
            if (reg == "f") return i8080_regs_f();
            if (reg == "b") return i8080_regs_b();
            if (reg == "c") return i8080_regs_c();
            if (reg == "d") return i8080_regs_d();
            if (reg == "e") return i8080_regs_e();
            if (reg == "h") return i8080_regs_h();
            if (reg == "l") return i8080_regs_l();
            if (reg == "sp") return i8080_regs_sp();
            if (reg == "pc") return i8080_pc();
            return i8080_pc();
        };
        scriptnik.set_register = [](const std::string & reg, int val) {
            if (reg == "a") i8080_setreg_a(val & 0xff);
            if (reg == "f") i8080_setreg_f(val & 0xff);
            if (reg == "b") i8080_setreg_b(val & 0xff);
            if (reg == "c") i8080_setreg_c(val & 0xff);
            if (reg == "d") i8080_setreg_d(val & 0xff);
            if (reg == "e") i8080_setreg_e(val & 0xff);
            if (reg == "h") i8080_setreg_h(val & 0xff);
            if (reg == "l") i8080_setreg_l(val & 0xff);
            if (reg == "sp") i8080_setreg_sp(val & 0xffff);
            if (reg == "pc") i8080_jump(val & 0xffff);
            if (reg == "ioread") board.ioread = val & 0xff;
        };
        scriptnik.read_memory = [](int addr, int stackrq) {
            return (int)memory.read(addr, (bool)stackrq);
        };
        scriptnik.write_memory = [](int addr, int w8, int stackrq) {
            memory.write(addr, w8, stackrq);
        };

        scriptnik.start();
    }
}


int main(int argc, char ** argv)
{
    printf("v06x version \"%s\"\n", VERSION);
    options(argc, argv);
    WavRecorder rec;
    WavRecorder * prec = 0;

    if (Options.audio_rec_path.length()) {
        rec.init(Options.audio_rec_path);
        prec = &rec;
    }

    gdbserver.init();

    filler.init();
    soundnik.init(prec);    // this may switch the audio output off
    tv.init();
    board.init();
    fdc.init();
    if (Options.bootpalette) {
        io.yellowblue();
    }

    //keyboard.onreset = [&board](bool blkvvod) {
    keyboard.onreset = [](bool blkvvod) {
        board.reset(blkvvod ? 
                Board::ResetMode::BLKVVOD : Board::ResetMode::BLKSBR);
    };

    if (Options.autostart) {
        int seq = 0;
        io.onruslat = [&seq](bool ruslat) {
            seq = (seq << 1) | (ruslat ? 1 : 0);
            if ((seq & 15) == 6 && !bh_window_on()) {   // с подставным загрузчиком автозапуск ведёт плата (fakerom.v)
                board.reset(Board::ResetMode::BLKSBR);
                io.onruslat = nullptr;
            }
        };
    }

    board.reset(Board::ResetMode::BLKVVOD);

    memory.enable_kvaz2(Options.eddfile.size() > 1);
    if (Options.eddfile.size() != 0) {
        load_edd(memory);
    }

    if (Options.romfile.length() != 0) {
        load_rom(memory);
        board.reset(Board::ResetMode::LOADROM);
    }

    if (Options.wavfile.length() != 0) {
        load_wav(wav, Options.wavfile);
    }

    //if (!Options.nofdc) {
        load_disks(fdc);
    //}

    // Образ НЖМД: без него порты 50h..58h молчат и система решает, что
    // винчестера нет. Открывается на запись -- прогон делается по копии.
    if (Options.hddfile.length() != 0 && !io.hdd.attach(Options.hddfile)) {
        printf("Warning: error opening hdd image %s\n", Options.hddfile.c_str());
    }

    // ComboLite: ESP платы (src/combolite/) на портах 28h-2Dh (UART 16550), сеть -- хоста.
    if (Options.combolite) {
        io.combo.poll_us = Options.combolite_poll_us;
        io.combo.trace = Options.combolite_trace;
        io.combo.clock = []() -> size_t { return board.get_cycles(); };
        io.combo.kd_reload = []() { if (Options.eddfile.size() != 0) load_edd(memory); };
        // NEWDISK (FM «7 Новая»): дискета - в конец образа винта
        if (io.hdd.attached())
            bh_hdd_newdisk = [](const uint8_t * l, int n) -> int { return io.hdd.add_disk(l, n); };
        io.enable_combolite();
        board.hooks.device_frame = []() { io.combo.frame(board.get_frame_no()); };
        // включение: при настройке boot = подставной загрузчик машина стартует с него (первый ВВОД
        // до enable_combolite был в ПЗУ)
        if (Options.romfile.length() == 0) board.reset(Board::ResetMode::BLKVVOD);
    }

    // ComboLite rev5: двойной буфер VGA (порт 3Fh, vga_dbuf.h). Картинка VGA платы -- кадры PPM в --vga-dump
    if (Options.combolite_vga) {
        g_vga.present = true; g_vga.blitter = Options.combolite_blit; g_vga.hz = Options.vga_hz; g_vga.exact = Options.vga_exact; g_vga.ram = memory.buffer();
        if (Options.vga_dump.length()) {
            auto prev = board.hooks.device_frame;
            board.hooks.device_frame = [prev]() {
                if (prev) prev();
                int f = board.get_frame_no();
                if (Options.vga_dump_every <= 0 || f % Options.vga_dump_every) return;
                static uint8_t idx[256 * 256];
                g_vga.render(idx);
                char name[1024]; snprintf(name, sizeof name, "%s/vga%06d.ppm", Options.vga_dump.c_str(), f);
                {   // кадр VGA 512x256 с палитрой по лучу (мультиколор), как в окне
                    static uint8_t i5[512 * 256], raw5[512 * 256];
                    static uint32_t col5[512 * 256];
                    uint32_t cp[16]; for (int i = 0; i < 16; ++i) cp[i] = io.Palette(i);
                    g_vga.render512(i5);
                    g_vga.colorize(i5, col5, raw5, io.combo.rawpal, cp);
                    if (FILE * o = fopen(name, "wb")) {
                        fprintf(o, "P6\n512 256\n255\n");
                        for (int i = 0; i < 512 * 256; ++i) {
                            uint8_t w = raw5[i];       // байт палитры Вектора: BBGGGRRR
                            uint8_t rgb[3] = { (uint8_t)((w & 7) * 255 / 7), (uint8_t)((w >> 3 & 7) * 255 / 7), (uint8_t)((w >> 6) * 255 / 3) };
                            fwrite(rgb, 1, 3, o);
                        }
                        fclose(o);
                    }
                }
                snprintf(name, sizeof name, "%s/vga%06d.idx", Options.vga_dump.c_str(), f);   // индексы цветов 256x256
                if (FILE * o = fopen(name, "wb")) { fwrite(idx, 1, sizeof idx, o); fclose(o); }
                static uint8_t idx5[512 * 256];                    // кадр VGA 512x256 (режим 512 -- по точкам 512)
                g_vga.render512(idx5);
                snprintf(name, sizeof name, "%s/vga%06d.i512", Options.vga_dump.c_str(), f);
                if (FILE * o = fopen(name, "wb")) { fwrite(idx5, 1, sizeof idx5, o); fclose(o); }
                printf("vga %d: mode %d ready %u shown %u busyviol %u/%u\n", f, g_vga.mode, g_vga.n_ready, g_vga.n_shown, g_vga.viol_bytes, g_vga.viol_frames);
                fflush(stdout);
            };
        }
    }

    // V06X_STATE: снимок состояния (save_state оболочки Godot, сброс записи F8: state_start.bin) -- прогон с него
    if (const char * st = getenv("V06X_STATE")) {
        std::ifstream f(st, std::ios::binary);
        std::vector<uint8_t> v((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        printf("state %s: %zu bytes, %s\n", st, v.size(), (v.size() && board.deserialize(v)) ? "ok" : "FAILED");
    }

    atexit(SDL_Quit);

    board.poll_debugger = [](void) {
        gdbserver.poll();
    };

#if HAVE_GPERFTOOLS
    if (Options.profile) {
        printf("Enabling profile data collection to v06x.prof\n");
        ProfilerStart("v06x.prof");
    }
#endif

    bootstrap_scriptnik();

    Emulator lator(board);
    lator.start_emulator_thread();
    lator.run_event_loop();

#if HAVE_GPERFTOOLS
    if (Options.profile) {
        ProfilerStop();
    }
#endif
    save_edd_at_exit(memory);


    return 0;
}
