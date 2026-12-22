/* Плата ComboLite rev5 в эмуляторе «Вектора»: подставной загрузчик, вход в
 * настройку по АР2 и выход из неё, настройки платы между запусками, смеситель
 * (порт 3Dh).
 *
 * Код ESP -- тот же, что на плате (vchan.c, vchan_sim.c, setup_img.c, копией
 * через sync.sh). Здесь -- то, что на плате делают ПЛИС (hdl/fakerom.v:
 * окно загрузчика и конец загрузки по миганию РУС/ЛАТ; hdl/mixer.v: порт 3Dh)
 * и прошивка вокруг канала (hdd_esp.c: setup_enter, setup_leave, setup_abort;
 * board.c: настройки в NVS). Файл общий для Emu80 и v06x: правится в одном,
 * копируется в другой как есть.
 *
 * Эмулятор даёт крючки bh_host_t: КД1, сброс машины. Остальное -- память
 * окна загрузчика (bh_window) и события: bh_pc3, bh_frame.
 *
 * ВРЕМЯ. Канал опрашивается из порта (v06x) или по таймеру (Emu80) -- внутри
 * инструкции процессора, поэтому сброс машины не делается сразу: setup_leave и
 * конец загрузки только просят его, а bh_frame (между кадрами) исполняет.
 */
#ifndef COMBO_SETUPHOST_H
#define COMBO_SETUPHOST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Как сбросить машину (bh_host_t.reset). */
#define BH_RST_ROM    0     /* ВВОД: работает ПЗУ машины, окно закрыто */
#define BH_RST_LOADER 1     /* СБР с окном: подставной загрузчик (ПЗУ выключено) */
#define BH_RST_RAM    2     /* БЛК+СБР: процессор с 0000 по ОЗУ, окно закрыто */

#define BH_KD_BYTES   (256u * 1024)
#define BH_WINDOW     0x8000u   /* окно 0000-7FFF: образ на 2 КБ повторяется */

typedef struct {
    void (*kd_dump)(uint8_t *dst);          /* квазидиск 1 -> dst (BH_KD_BYTES) */
    void (*kd_fill)(const uint8_t *src);    /* src (BH_KD_BYTES) -> квазидиск 1 */
    void (*kd_reload)(void);                /* квазидиски из образов; NULL -- нечем */
    void (*reset)(int how);                 /* BH_RST_*, вызывается из bh_frame */
} bh_host_t;

/* NEWDISK (FM «7 Новая»): дописать дискету в образ винта эмулятора; номер или -4.
 * Ставит эмулятор, без винта -- NULL (ответ VS_NOHDD). */
extern int (*bh_hdd_newdisk)(const uint8_t *label, int len);

/* Файл настроек по умолчанию: $COMBOLITE_SETTINGS, иначе каталог данных
 * пользователя v06x (Godot) на маке и в Linux, иначе ~/.v06x-combolite. Буфер
 * статический. */
const char *bh_default_settings_path(void);
const char *bh_sd_dir(void);                /* папка карты (--combolite-sd), "" - нет */

/* Включить модель rev5. settings -- файл настроек (NULL -- без сохранения),
 * sd -- папка «карты» с .edd и подпапкой fdd (NULL -- списков образов нет).
 * boot_override: -1 -- как в файле, иначе BOOT_ROM/BOOT_POWER/BOOT_VVOD. */
void bh_init(const bh_host_t *host, const char *settings, const char *sd, int boot_override);
int  bh_active(void);

/* Решение при ВВОД и включении: 1 -- вместо ПЗУ подставной загрузчик (эмулятор
 * ставит окно и зовёт bh_loader_started). power = 1 -- включение, 0 -- ВВОД с
 * клавиатуры. Заодно залива квазидисков из образов, если плата это делает. */
int  bh_vvod_loader(int power);
const uint8_t *bh_window(void);             /* BH_WINDOW байт окна загрузчика */
void bh_loader_started(void);               /* окно открыто, счёт миганий с нуля */
void bh_window_closed(void);                /* любой сброс не в окно: окно закрыто */
int  bh_window_on(void);
void bh_pc3(int level);                     /* PC3 ВВ55 изменился (РУС/ЛАТ) */

/* Между кадрами: исполнить просьбу о сбросе, сохранить изменившиеся настройки. */
void bh_frame(void);

/* Смеситель rev5, порт 3Dh (hdl/mixer.v). Запись: разряды 6..4 источник, 3..0
 * громкость, разряд 7 -- только выбрать источник для чтения. */
int   bh_mix_in(void);
void  bh_mix_out(int v);
void  bh_mix_reset(void);                   /* после сброса машины: уровни пользователя */
float bh_mix_gain(int src);                 /* 0..1: источник 0 AY A .. 7 запас; 15 -- 1, ступень 3 дБ */
unsigned bh_mix_serial(void);               /* растёт при каждом изменении уровней */

/* Для проверок. */
int  bh_pending(void);
int  bh_setup_active(void);                 /* настройка идёт: КД1 заменён образом */

#ifdef __cplusplus
}
#endif

#endif
