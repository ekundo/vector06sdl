// combolite.h -- плата ComboLite в эмуляторе: Wi-Fi модем на портах 28h-2Dh
// (подмножество UART 16550, doc/MODEM.md в репозитории платы) и
// настройки платы для CL.COM в том же канале (кадры по AT*CL).
//
// Код ESP -- тот же, что на плате, копией в src/combolite/ (sync.sh). Вместо
// ПЛИС и SPI -- модель канала из vchan_sim.c: две очереди по 14 байт, ESP
// видит только «к машине пусто». Сеть -- настоящая, сокетами хоста:
// ATDT telehack.com:23 идёт в интернет.
//
// ВРЕМЯ. ESP опрашивает канал по своему таймеру, и скорость канала решает
// именно период опроса: за опрос к «Вектору» уходит не больше 14 байт. Здесь
// опрос идёт по тактам «Вектора» (3 МГц): раз в poll_us мкс, как на плате
// (--combolite-poll-us, по умолчанию 10000 -- тик FreeRTOS). Опрос делается
// при обращении к порту канала или в начале кадра: между обращениями
// «Вектор» канал не видит, так что пропущенные опросы ничего бы не изменили.
// Время ESP (vchan.c, модем) -- те же такты в миллисекундах.
// poll_us = 0 -- опрос на каждом обращении: ESP бесконечно быстрая.
//
// Палитра и регистр квазидиска 10h -- для ответа на DIAG: TERM.COM
// возвращает их на выходе. Палитру эмулятор хранит в цветах экрана, поэтому
// сырые байты копятся здесь же, на записи (IO::commit_palette).
#pragma once
// ПРОИГРЫВАТЕЛЬ PCM (rev5). Почтовый порт 3Ch, протокол -- src/combolite/pcm_play.h:
// игра пишет байт команды (играть дорожку N, по кругу, стоп, длинная команда с
// блоком параметров в ОЗУ), плата играет WAV, MP3 или MOD, 44 092 Гц, 8 бит,
// стерео, поверх AY. Код ESP -- тот же, что на плате (pcm_play.c, декодеры),
// ПЛИС и задача ESP -- модель в combolite/pcm_host.c (общая с Emu80). Дорожка
// N -- N-й по алфавиту файл папки --combolite-music (на плате -- music на
// карте). Отсчёты шагает Soundnik по тактам 1,5 МГц (sound.cpp), так что звук
// и состояние порта идут по времени «Вектора», и в --nosound тоже.

#include "memory.h"
#include <stdint.h>
#include <stdio.h>
#include <functional>
#include <string>
#include <stdlib.h>
#include "combolite/pcm_host.h"
#include "combolite/setuphost.h"
extern "C" uint8_t pcm_state(void);   // combolite/pcm_play.c: PCM_ST_* (журнал V06X_PCMLOG)

extern bool g_pcm_on;           // sound.cpp: шагать проигрыватель PCM

extern "C" {
    int  sim_in(int port);
    void sim_out(int port, int val);
    void sim_esp(unsigned now_ms);
    void sim_init(void);
    int  sim_r5_num(int id);            // 2 - буква виртуального дисковода (0 нет, 1 A:, 2 B:)
    const char *sim_r5_str(int id);     // 3 - образ виртуального дисковода (имя в <карта>/fdd)
    extern int     (*sim_palette)(uint8_t pal[17]);
    extern uint8_t (*sim_kvaz)(void);
}

class ComboLite {
public:
    static const unsigned CPU_HZ = 3000000;

    bool on = false;
    int poll_us = 10000;
    bool trace = false;
    std::function<size_t(void)> clock;      // такты «Вектора»
    uint8_t rawpal[16] = {};
    uint8_t (*kvaz_reg)(void) = nullptr;

    static ComboLite *& self() { static ComboLite *p = nullptr; return p; }

    // Проигрыватель PCM: ram -- 64 КБ основного ОЗУ (на плате -- его зеркало),
    // из него длинные команды берут блок параметров и данные ячеек.
    bool pcm = false;
    // ОЗУ -- через Memory: v06x хранит его с перестановкой адресов (tobank), и
    // прямое чтение буфера по адресу процессора отдавало проигрывателю чужие
    // байты (блок длинной команды, данные ячеек): 07h отвечало ошибкой
    void enable_pcm(const Memory * ram, const std::string & music_dir)
    {
        static const Memory * mem;
        mem = ram;
        // папка: --combolite-music, иначе $COMBOLITE_MUSIC, иначе ~/Music/ComboLite
        std::string dir = music_dir;
        if (dir.empty()) {
            const char * env = getenv("COMBOLITE_MUSIC"), * home = getenv("HOME");
            if (env && *env) dir = env;
            else if (home) dir = std::string(home) + "/Music/ComboLite";
        }
        pcm_host_init(dir.empty() ? nullptr : dir.c_str(),
            [](void *, uint16_t a, uint8_t * dst, int n) -> int {
                for (int i = 0; i < n; ++i) mem->export_bytes(dst + i, (uint16_t)(a + i), 1);
                return 0;
            }, nullptr);
        pcm = true;
        g_pcm_on = true;
    }
    int  pcm_in() { return pcm ? pcm_host_in() : 0xff; }
    // КОПИРОВЩИК (порт 3Eh, doc/COPY.md платы): винт -> ячейка проигрывателя. Секторы -- с образа винта
    // v06x (read_sector), блок параметров -- из ОЗУ, как у длинных команд 3Ch. Ядро -- combolite/cpy.c.
    int  cpy_in() { return pcm ? pcm_host_cpy_in() : 0xff; }
    void cpy_out(int v) { if (pcm) pcm_host_cpy_out((uint8_t)v); }
    void set_hdd(std::function<int(uint32_t, uint8_t *)> rd)
    {
        static std::function<int(uint32_t, uint8_t *)> fn;
        fn = rd;
        pcm_host_set_hdd([](void *, uint32_t lba, uint8_t * buf) -> int { return fn ? fn(lba, buf) : -1; }, nullptr);
    }
    // V06X_PCMLOG=путь: время (мс от запуска) и байт каждой записи в 3Ch -- промежутки между пинками сторожа
    void pcm_out(int v)
    {
        extern unsigned long long g_clk1m5;
        static FILE * log = nullptr; static int state = -1;
        if (state < 0) { const char * p = getenv("V06X_PCMLOG"); state = p && *p && (log = fopen(p, "w")); }
        if (log) { fprintf(log, "%.3f %02X %02X\n", g_clk1m5 / 1500.0, v & 0xff, pcm ? pcm_state() & 0xff : 0); fflush(log); }
        if (pcm) pcm_host_out((uint8_t)v);
    }


    // ПОДСТАВНОЙ ЗАГРУЗЧИК И НАСТРОЙКА (setuphost.h). Квазидиск 1 -- в Memory, сброс машины --
    // обратным вызовом, его ставит Board::init.
    bool setup = false, powered = false;
    std::function<void(int)> reset_cb;          // BH_RST_*: сбросить машину
    std::function<void(void)> kd_reload;        // квазидиски из образов (--edd); нет -- как есть
    // boot: -1 -- как в файле настроек, 0 ПЗУ, 1 при включении, 2 и после ВВОД
    void enable_setup(Memory * m, int boot, const std::string & settings, const std::string & sd)
    {
        static Memory * mem;
        mem = m;
        static bh_host_t host;
        host.kd_dump = [](uint8_t * dst) { mem->export_bytes(dst, 0x10000, BH_KD_BYTES); };
        host.kd_fill = [](const uint8_t * src) { mem->import_bytes(src, 0x10000, BH_KD_BYTES); };
        host.kd_reload = kd_reload ? +[]() { if (self()->kd_reload) self()->kd_reload(); } : nullptr;
        host.reset = [](int how) { if (self()->reset_cb) self()->reset_cb(how); };
        std::string path = settings.empty() ? std::string(bh_default_settings_path()) : settings;
        bh_init(&host, path.c_str(), sd.empty() ? nullptr : sd.c_str(), boot);
        setup = true;
    }
    // ВВОД или включение: взвести подставной загрузчик вместо ПЗУ? Первый вызов -- включение.
    bool vvod_loader()
    {
        if (!on || !setup) return false;
        bool power = !powered;
        powered = true;
        return bh_vvod_loader(power) != 0;
    }
    void pc3(bool level) { if (setup) bh_pc3(level); }
    // сброс машины: громкости смесителя к настройке, проигрыватель PCM и копировщик остановлены, почта пуста
    void machine_reset() { if (setup) { bh_mix_reset(); } if (pcm) pcm_host_reset(); }
    int mix_in() { return setup ? bh_mix_in() : 0xff; }
    void mix_out(int v) { if (setup) bh_mix_out(v); }

    void enable(uint8_t (*kvaz)(void))
    {
        on = true;
        kvaz_reg = kvaz;
        self() = this;
        sim_palette = [](uint8_t pal[17]) -> int {
            for (int i = 0; i < 16; ++i) pal[i] = self()->rawpal[i];
            pal[16] = 0;
            return 0;
        };
        sim_kvaz = []() -> uint8_t { return self()->kvaz_reg ? self()->kvaz_reg() : 0; };
        sim_init();
        poll(now());
    }

    int in(int port)
    {
        if (!on) return 0xff;
        sync();
        if (port == 0x2d && !(sim_in(0x2d) & 1)) ++empty;
        if (port == 0x28 && (sim_in(0x2d) & 1)) {
            ++to_vec;
            return sim_in(port);
        }
        return sim_in(port);
    }

    void out(int port, int val)
    {
        if (!on) return;
        sync();
        static const bool log = getenv("V06X_COMBOLOG") != nullptr;   // байты канала от «Вектора» в stderr
        if (log && port == 0x28) fprintf(stderr, "chan> %02X\n", val & 0xff);
        sim_out(port, val);
    }

    void frame(int frame_no)
    {
        if (!on) return;
        sync();
        if (setup) bh_frame();
        if (trace && to_vec) {
            printf("combolite: frame %d: %u bytes ESP -> Vector, %u polls, %u empty reads\n",
                   frame_no, to_vec, polls, empty);
        }
        to_vec = polls = empty = 0;
    }

private:
    size_t next = 0, last = 0;
    unsigned to_vec = 0, polls = 0, empty = 0;

    size_t now() const { return clock ? clock() : 0; }

    void sync()
    {
        size_t t = now();
        if (poll_us <= 0 || !clock) { poll(t); return; }
        // Сброс машины (Board::reset, БЛК+СБР загрузчика) обнуляет такты:
        // часы пошли назад -- сетку опросов отсчитать заново, иначе ESP
        // молчала бы, пока такты не догонят прежнюю отметку.
        if (t < last) next = t;
        last = t;
        if (t < next) return;
        size_t period = (size_t)poll_us * (CPU_HZ / 1000000);
        // опросы по сетке таймера ESP, а не от последнего обращения
        next += period * ((t - next) / period + 1);
        poll(t);
    }

    void poll(size_t t)
    {
        ++polls;
        sim_esp((unsigned)(t / (CPU_HZ / 1000)));
        vfd_check();
        kd_check();
    }

    // Виртуальный дисковод rev5: SET VFD_LETTER (поле 20) и STRSET 3 (образ)
    // с «Вектора» - образ <карта>/fdd/<имя> вместо дисковода на этой букве,
    // буква 0 - дисковод обратно. Проверка - сразу за опросом ESP: ответ на
    // SET «Вектор» получает уже после неё, и ВГ93 видит новый образ.
    int vfd_let = 0;
    std::string vfd_img;
    void vfd_check()
    {
        if (!setup || !vfd_cb) return;
        int l = sim_r5_num(2);
        std::string n = sim_r5_str(3);
        if (l == vfd_let && (l == 0 || n == vfd_img)) return;
        vfd_let = l;
        vfd_img = n;
        std::string p;
        if (l && !n.empty() && bh_sd_dir()[0]) p = std::string(bh_sd_dir()) + "/fdd/" + n;
        vfd_cb(l, p);
    }

    // Квазидиски и их образы <карта>/<kd1|kd2>: снятый разряд KD_SAVE (поле 19) - плата
    // дописывает в образ блоки, изменённые с прошлого раза (rev5_cfg_set, kvaz_flush_mask).
    // Автосохранения (через 2 с после записи) модель не делает.
    int kd_sv = 0;
    void kd_check()
    {
        if (!setup || !kd_flush_cb) return;
        int sv = sim_r5_num(1), off = kd_sv & ~sv;
        kd_sv = sv;
        for (int n = 0; n < 2; ++n) {
            std::string name = sim_r5_str(n);
            if ((off & (1 << n)) && !name.empty() && bh_sd_dir()[0])
                kd_flush_cb(n, std::string(bh_sd_dir()) + "/" + name);
        }
    }
public:
    std::function<void(int, const std::string &)> kd_flush_cb;  // квазидиск 0/1 - в образ
    std::function<void(int, const std::string &)> vfd_cb;   // буква (0 - снять), путь образа
private:
};
