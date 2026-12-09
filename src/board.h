#pragma once

#include <stdio.h>
#include <vector>
#include <functional>
#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
#include "SDL.h"
#else
#include "event.h"
#endif
#include "i8080.h"
#include "filler.h"
#include "sound.h"
#include "tv.h"
#include "cadence.h"
#include "breakpoint.h"
#include "serialize.h"
#include "debug.h"

class Board;

void i8080_hal_bind(Memory& _mem, IO& _io, Board& _board);
void create_timer();

class Board
{
  public:
    enum ResetMode
    {
        BLKSBR,
        BLKVVOD,
        LOADROM,
        LOADER,     // ComboLite: СБР с окном подставного загрузчика (ПЗУ выключено)
        VVODROM     // ComboLite: ВВОД, но только ПЗУ (без решения платы)
    };

  private:
    int between;
    int instr_time;
    uint64_t total_v_cycles;   // 64 разряда: при 32-разрядном size_t (wasm32, mingw32) счёт вставал через 2^32 тактов (~24 мин)
    int last_opcode;
    int frame_no;

    const int* cadence_frames;
    int cadence_length = 1;
    int cadence_seq = 0;

    bool irq;
    bool inte;      /* CPU INTE pin */
    bool irq_carry; /* imitates cpu waiting after T2 when INTE */

    Memory& memory;
    IO& io;
    PixelFiller& filler;
    Soundnik& soundnik;
    TV& tv;
    WavPlayer& tape_player;
    Debug& debug;

    std::vector<uint8_t> boot;

    bool mouse_inside = false;
    bool cursor_hidden = false;

    int debugging;
    int debugger_interrupt; // debugger interrupted

    // script specific hooks, independent of debugger hooks
    bool scripting;         // check hooks on every instruction
    bool script_interrupt;  // paused execution because of script hook
    std::vector<Breakpoint> breakpoints;  // list of script breakpoints
    std::vector<Watchpoint> memory_watchpoints;
    std::vector<Watchpoint> io_watchpoints;

  public:
    Memory & get_memory() { return memory; }   // чтобы выгрузить квазидиск на лету

    std::function<void(void)> poll_debugger;
    std::function<void(void)> onbreakpoint = nullptr;
    std::function<void(void)> onframetimer;

    struct
    {
        std::function<void(int)> frame;
        std::function<void(void)> device_frame;   // устройства, которым нужен кадр (ComboLite)
        std::function<void(int)> jump;
        std::function<void(bool)> after_reset;    // ComboLite: после сброса по просьбе платы (оболочка Godot держит свой флаг автозапуска)
    } hooks;

    // a hack to pass return value from io.onread
    int ioread;

  private:
    void refresh_watchpoint_listeners(void);
    void init_bootrom(const uint8_t* src, size_t size);
    void attach_loader_window();

  public:
    Board(Memory& _memory, IO& _io, PixelFiller& _filler, Soundnik& _snd,
      TV& _tv, WavPlayer& _tape_player, Debug& _debug);

    void init();
    void reset(Board::ResetMode
        blkvvod); // true: power-on reset, false: boot loaded prog
    int get_frame_no() const { return frame_no; }
    uint64_t get_cycles() const { return total_v_cycles; }   // такты 3 МГц с пуска
    void handle_quit();
    bool terminating() const { return io.the_keyboard().terminate; };
    void interrupt(bool on);

    void handle_event(SDL_Event& event);
    void handle_keyup(SDL_KeyboardEvent& key);
    void handle_keydown(SDL_KeyboardEvent& key);
    void handle_window_event(SDL_Event& event);
#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
    void handle_mouse_event(SDL_Event& event);  /* ui thread */
    void update_cursor();                       /* ui thread: hide host arrow while the program owns the mouse */
#endif
    void set_joysticks(int joy_0e, int joy_0f);

    void toggle_fullscreen() { tv.toggle_fullscreen(); }
    void render_frame(const int frame, const bool executed);
    void pause_sound(bool topause) { soundnik.pause((int)topause); }
    int execute_frame_with_cadence(bool update_screen, bool use_cadence);
    void single_step(bool update_screen);

    TV& get_tv() const { return tv; }
    Soundnik& get_soundnik() const { return soundnik; }

  public:
    auto read_stack(const size_t _len) const -> std::vector<uint16_t>;
    auto debug_read_executed_memory(uint16_t _addr, const size_t _len) const
      -> std::vector<uint8_t>;
    auto debug_read_hw_info() const -> std::vector<int>;
    auto read_memory(const int start, const int count) -> const std::string;
    void write_memory_byte(int addr, int value);
    /* AA FF BB CC DD EE HH LL 00 00 00 00 SS PP
     * 00 00 00 00 00 00 00 00 00 00 PP CC */
    std::string read_registers();
    auto read_registers_b() -> const std::vector<int>;
    void write_registers(uint8_t* regs);
    int is_break() const;
    void set_debugging(const bool _debugging);
    void debugger_attached();
    void debugger_detached();
    void debugger_break();
    void debugger_continue();
    std::string insert_breakpoint(int type, int addr, int kind);
    std::string remove_breakpoint(int type, int addr, int kind);
    bool check_breakpoint();
    void check_watchpoint(uint32_t addr, uint8_t value, int how);

    void script_attached();   // script on, begin checking hooks
    void script_detached();   // script off
    void script_break();      // break execution from script
    void script_continue();   // continue execution from script

    void serialize(std::vector<uint8_t>& to);
    bool deserialize(std::vector<uint8_t>& from);
    void serialize_self(SerializeChunk::stype_t& to) const;
    void deserialize_self(
      SerializeChunk::stype_t::iterator from, uint32_t size);

    void set_bootrom(const std::vector<uint8_t>& bootbytes);

  private:
    /* Fuses together inner CPU logic and Vector-06c interrupt logic */
    bool check_interrupt();
    int execute_frame(bool update_screen);
    bool cadence_allows();
    void dump_memory(const int start, const int count);
};

