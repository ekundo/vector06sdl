#pragma once

#include <string>
#include <vector>

struct _options
{
    std::string bootromfile;
    std::string romfile;
    int rom_org;
    int pc;
    std::string wavfile;
    std::vector<std::string> eddfile;
    std::string hddfile;        // образ НЖМД: порты 50h..58h
    bool combolite;             // плата ComboLite: канал к ESP на 59h/5Ah
    int combolite_poll_us;      // период опроса канала ESP, мкс; 0 -- на каждом обращении
    bool combolite_trace;       // раз в кадр: сколько байт ESP отдала «Вектору»
    std::string combolite_music; // ComboLite: папка дорожек проигрывателя PCM (порт 3Ch)
    int combolite_boot;         // ComboLite rev5 (по умолчанию 2): -1 -- из файла настроек, 0 ПЗУ, 1 подставной загрузчик при включении, 2 и после ВВОД
    std::string combolite_sd;   // ComboLite rev5: папка «карты» (.edd, подпапка fdd) для списков образов настройки
    std::string combolite_settings; // ComboLite rev5: файл настроек платы (по умолчанию $COMBOLITE_SETTINGS или рядом с v06x.settings)
    bool combolite_vga;         // ComboLite rev5: двойной буфер VGA, порт 3Fh (vga_dbuf.h)
    bool combolite_blit;        // ComboLite rev5: и блиттер ESP (разряд g), по умолчанию нет
    int vga_hz;                 // кадры VGA платы, Гц
    bool vga_exact;             // картинка VGA по строкам, как у платы
    std::string vga_dump;       // каталог: кадры VGA платы (PPM) раз в vga_dump_every кадров машины
    int vga_dump_every;
    int max_frame;
    bool vsync;
    bool novideo;
    int screen_width;
    int screen_height;
    int border_width;
    int center_offset;

    struct _volume {
        float timer;
        float beeper;
        float ay;
        float covox;
        float pcm;          // проигрыватель PCM ComboLite (порт 3Ch)
        float global;
    } volume;

    struct _enables {
        bool timer_ch0;
        bool timer_ch1;
        bool timer_ch2;
        bool ay_ch0;
        bool ay_ch1;
        bool ay_ch2;
    } enable;

    bool nofilter;      /* bypass audio filter */

    bool nosound;
    bool nofdc;
    bool bootpalette;

    bool autostart;
    bool window;        /* run in a window */
    int blendmode;      /* 0: no blend, 1: mix in doubled frames */

    bool opengl;
    struct _opengl_opts {
        /* e.g. myshader for myshader.vsh/fsh for use shader */
        std::string shader_basename; 
        bool use_shader;
        bool default_shader;
        bool filtering;
    } gl;

    struct _log {
        bool fdc;
        bool audio;
        bool video;
    } log;

    bool profile;       /* enable gperftools CPU profiler */

    bool vsync_enable;  /* true if window has mouse focus */

    std::vector<std::string> scriptfiles;
    std::vector<std::string> scriptargs;

    std::string path_for_frame(int n);
    std::vector<std::string> fddfile;
    std::vector<int> save_frames;
    std::string audio_rec_path;

    void load(const std::string & filename);
    void save(const std::string & filename);
    std::string get_config_path(void);
    void parse_log(const std::string & opt);
};

extern _options Options;

void options(int argc, char ** argv);
