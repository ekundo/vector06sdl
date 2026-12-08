#include <algorithm>
#include "8253.h"
#include "ay.h"
#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
#include "SDL.h"
#endif
#include "wav.h"
#include "options.h"
#include "sound.h"

#include "resampler.h"
#include "combolite/pcm_host.h"
#include "combolite/setuphost.h"
#include "i8080.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

// Проигрыватель PCM ComboLite (combolite.h): включён -- шагать его отсчёты по
// тактам 1,5 МГц, 44 092 раза в секунду времени «Вектора».
bool g_pcm_on = false;
static unsigned pcm_phase = 0;
static float pcm_value = 0.f;

static int print_driver_info()
{
#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
    /* Print available audio drivers */
    int n = SDL_GetNumAudioDrivers();
    if (n == 0) {
        SDL_Log("No built-in audio drivers\n\n");
    } else {
        int i;
        SDL_Log("Built-in audio drivers:\n");
        for (i = 0; i < n; ++i) {
            SDL_Log("  %d: %s\n", i, SDL_GetAudioDriver(i));
        }
        SDL_Log("Select a driver with the SDL_AUDIODRIVER environment variable.\n");
    }

    SDL_Log("Using audio driver: %s\n\n", SDL_GetCurrentAudioDriver());
#endif
    return 1;
}

void Soundnik::init(WavRecorder * _rec)
{
    this->rec = _rec;

    if (Options.nosound) {
        return;
    }
#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
    SDL_AudioSpec want, have;
    SDL_memset(&want, 0, sizeof(want));
    want.freq = 48000;
    want.format = AUDIO_F32;
    want.channels = 2;

    //if (!Options.vsync) {
        this->sound_frame_size = want.freq / 50;
    //}

    want.samples = this->sound_frame_size;
    want.callback = Soundnik::callback;
    want.userdata = (void *)this;

    SDL_Init(SDL_INIT_AUDIO);

    Options.log.audio && ::print_driver_info();

    if(!(SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO)) {
        fprintf(stderr, "SDL audio error: SDL_INIT_AUDIO not initialized\n");
        return;
    }

    if ((this->audiodev = SDL_OpenAudioDevice(NULL, 0, &want, &have,
            SDL_AUDIO_ALLOW_FORMAT_CHANGE)) == 0) {
        fprintf(stderr, "SDL audio error: %s", SDL_GetError());
        Options.nosound = true;
        return;
    };

    if (have.samples == this->sound_frame_size / 2) {
        // strange thing but we get a half buffer, try to get 2x
        SDL_CloseAudioDevice(this->audiodev);

        Options.log.audio &&
        fprintf(stderr, "SDL audio: retrying to open device with 2x buffer size\n");
        want.samples = this->sound_frame_size * 2;

        if ((this->audiodev = SDL_OpenAudioDevice(NULL, 0, &want, &have,
                        SDL_AUDIO_ALLOW_FORMAT_CHANGE)) == 0) {
            fprintf(stderr, "SDL audio error: %s", SDL_GetError());
            Options.nosound = true;
            return;
        };

        if (have.samples < this->sound_frame_size) {
            fprintf(stderr, "SDL audio cannot get the right buffer size, giving up\n");
            Options.nosound = true;
        }
    }

    this->sampleRate = have.freq;

    // one second = 50 frames
    // raster time in 12 MHz pixelclocks = 768 columns by 312 lines
    // timer clocks = pixel clock / 8
    int timer_cycles_per_second = 50*768*312/8; // 1497600
    // for 48000: 3120
    // for 44100: 3396, which gives 44098.9...
    this->sound_accu_top = (int)(0.5 + 100.0 * timer_cycles_per_second / this->sampleRate);

    Options.log.audio &&
    printf("SDL audio dev: %d, sample rate=%d "
            "have.samples=%d have.channels=%d have.format=%d have.size=%d\n",
            this->audiodev, this->sampleRate,
            have.samples, have.channels, have.format, have.size);

    // filters
    if (Options.nofilter) {
        resampler.set_passthrough(true);
    }
#else
    this->sampleRate = 48000;
    this->sound_frame_size = this->sampleRate / 50;
    int timer_cycles_per_second = 50*768*312/8; // 1497600
    this->sound_accu_top = (int)(0.5 + 100.0 * timer_cycles_per_second / this->sampleRate);
    // filters
    if (Options.nofilter) {
        resampler.set_passthrough(true);
    }
#endif
}

// a hack for GCC6
#if defined(__GNUC__) && (__GNUC__ < 7)
namespace std {
    float clamp(float v, float lo, float hi) {
        return v < lo ? lo : v > hi ? hi : v;
    }
}
#endif

// V06X_WAV=путь: выход звука в WAV (float 48 кГц моно) без звукового устройства -- для
// прогонов без окна; заголовок дописывается при выходе
static FILE * wav_f = nullptr;
static long wav_n = 0;
static void wav_close()
{
    if (!wav_f) return;
    uint32_t data = (uint32_t)(wav_n * 4), riff = 36 + data;
    uint8_t h[44] = {'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,3,0,1,0,
                     0x80,0xbb,0,0,0,0xee,2,0,4,0,32,0,'d','a','t','a',0,0,0,0};
    memcpy(h + 4, &riff, 4); memcpy(h + 40, &data, 4);
    fseek(wav_f, 0, SEEK_SET); fwrite(h, 1, 44, wav_f); fclose(wav_f); wav_f = nullptr;
}
static bool wavdump()
{
    static int state = -1;
    if (state < 0) {
        const char * p = getenv("V06X_WAV");
        state = 0;
        if (p && *p && (wav_f = fopen(p, "wb"))) { uint8_t z[44] = {0}; fwrite(z, 1, 44, wav_f); atexit(wav_close); state = 1; }
    }
    return state > 0;
}
static void wavdump_put(float v)
{
    fwrite(&v, 4, 1, wav_f); ++wav_n;
    if ((wav_n & 0xffff) == 0) { long pos = ftell(wav_f); uint32_t d = (uint32_t)(wav_n * 4), r = 36 + d;
        fseek(wav_f, 4, SEEK_SET); fwrite(&r, 4, 1, wav_f); fseek(wav_f, 40, SEEK_SET); fwrite(&d, 4, 1, wav_f); fseek(wav_f, pos, SEEK_SET); }
}

// Уровень выхода как у платы ComboLite (hdl/audio.v): один источник на полной
// шкале (PCM, канал ВИ53, PC0, канал AY) -- 1020 из 2047, то есть размах 1,0
// из 2,0 (-6 дБ). При умолчаниях (PCM 0,05, общая 1,5) без множителя он давал
// размах 0,15 (-22,5 дБ); 6,67 -- это +16,5 дБ. Баланс источников не меняется.
static const float OUT_GAIN = 6.67f;

// Мягкий потолок, как загиб суммы на плате: до 0,75 линейно, выше наклон 1/4.
static float out_limit(float x)
{
    float a = std::fabs(x);
    if (a > 0.75f) a = 0.75f + (a - 0.75f) * 0.25f;
    return std::copysign(std::min(a, 1.f), x);
}

unsigned long long g_clk1m5 = 0;               // такты 1,5 МГц с запуска (метки времени отладочных журналов)

void Soundnik::soundSteps(int nclk1m5, int tapeout, int covox, int tapein)
{
    g_clk1m5 += nclk1m5;
    covox = covox - 255;
    int ech0 = Options.enable.timer_ch0,
        ech1 = Options.enable.timer_ch1, 
        ech2 = Options.enable.timer_ch2;
    // громкость источников смесителя платы (порт 3Dh и настройка SETUP.COM): 15 -- полная, ступень 3 дБ
    static unsigned mixseen = ~0u;
    static float mixg[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
    if (bh_active() && mixseen != bh_mix_serial()) {
        mixseen = bh_mix_serial();
        for (int i = 0; i < 8; ++i) mixg[i] = bh_mix_gain(i);
    }
    float aych0 = Options.enable.ay_ch0 * mixg[0],
          aych1 = Options.enable.ay_ch1 * mixg[1],
          aych2 = Options.enable.ay_ch2 * mixg[2];

    for (int clk = 0; clk < nclk1m5; ++clk) {
        float ay = this->aywrapper.step2(2, aych0, aych1, aych2);

        /* timerwrapper does the stepping of 8253, it must always be called */
        /* с ComboLite звук идёт из смесителя платы (hdl/audio.v): канал ВИ53,
         * PC0, канал AY и полная шкала PCM там равны (rev4-fb-69, решение
         * владельца 14.11.2026; до того ВИ53 и PC0 были 63 против 510 у канала
         * AY); вход магнитофона плата не смешивает */
        const float bw = 1.f;
        float soundf = (this->timerwrapper.singlestep(ech0, ech1, ech2)) * Options.volume.timer * bw * mixg[3]
            + (tapeout * bw * mixg[4] + tapein) * Options.volume.beeper
            + Options.volume.covox * (covox/256.0f) * mixg[7]
            + Options.volume.ay * ay;

        {   // V06X_SPKLOG=путь: каждое изменение сигнала динамика -- выходы счётчиков ВИ53 (разряды 0..2) и PC0 (разряд 3)
            static FILE * f = nullptr; static int st = -1, last = -1;
            if (st < 0) { const char * p = getenv("V06X_SPKLOG"); st = p && *p && (f = fopen(p, "w")); }
            if (f) { int v = this->timerwrapper.outs | (tapeout ? 8 : 0);
                if (v != last) { fprintf(f, "%.4f %X %04X\n", (g_clk1m5 - nclk1m5 + clk) / 1500.0, v, i8080cpu::i8080_pc()); fflush(f); last = v; } }
        }
        if (g_pcm_on) {
            pcm_phase += PCM_HOST_RATE;
            if (pcm_phase >= 1500000) {
                int16_t l, r;
                pcm_phase -= 1500000;
                pcm_host_step(&l, &r);
                pcm_value = (l * mixg[5] + r * mixg[6]) / 65536.f;   // выход моно: среднее каналов, у каждого своя громкость
            }
            soundf += Options.volume.pcm * pcm_value;
        }

        bool dump = wavdump();                      // V06X_WAV: отладочная запись выхода, 48 кГц моно
        if (dump || !Options.nosound) {
            float w = this->resampler.sample(soundf);
            if (resampler.egg) {
                resampler.egg = false;
                w = out_limit(dc_block(w) * Options.volume.global * OUT_GAIN);
                if (dump) wavdump_put(w);
                else this->sample(w);
            }
        }
    }
}

void Soundnik::pause(int pause)
{
    if (!Options.nosound) {
#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
        SDL_PauseAudioDevice(this->audiodev, pause);
#endif
    }
    this->wrptr = 0;
    this->rdbuf = 0;
    this->wrbuf = 0;
}

// in godot called by Emulator::export_audio_frame()
void Soundnik::callback(void * userdata, uint8_t * stream, int len)
{
    Soundnik * that = (Soundnik *)userdata;
    float * fstream = (float *)stream;

    if (that->rdbuf == that->wrbuf) {
        memcpy(stream, that->buffer[that->rdbuf], that->wrptr * sizeof(float));
        for (int i = that->wrptr, end = that->sound_frame_size * 2; i < end; ++i) {
            fstream[i] = that->last_value;
        }
        Options.log.audio &&
            fprintf(stderr, "starve rdbuf=%d wrbuf=%d en manque=%d\n",
                    that->rdbuf, that->wrbuf, that->sound_frame_size - that->wrptr/2);
        that->wrptr = 0;
    } else
    {
        memcpy(stream, that->buffer[that->rdbuf], len);
        if (++that->rdbuf == Soundnik::NBUFFERS) {
            that->rdbuf = 0;
        }
    }

    that->rec &&
        that->rec->record_buffer(fstream, that->sound_frame_size * 2);

#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
    /* sound callback is also our frame interrupt source */
    if (!(Options.vsync && Options.vsync_enable)) {
        extern uint32_t timer_callback(uint32_t interval, void * param);
        timer_callback(0, 0);
        DBG_QUEUE(putchar('s'); fflush(stdout););
    }
#endif
}

void Soundnik::sample(float samp)
{
    if (!Options.nosound) {
#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
        SDL_LockAudioDevice(this->audiodev);
#endif
        this->last_value = samp;
        this->buffer[this->wrbuf][this->wrptr++] = samp;
        this->buffer[this->wrbuf][this->wrptr++] = samp;
        if (this->wrptr >= this->sound_frame_size * 2) {
            this->wrptr = 0;
            if (++this->wrbuf == Soundnik::NBUFFERS) {
                this->wrbuf = 0;
            }
        }
#if !defined(__ANDROID_NDK__) && !defined(__GODOT__)
        SDL_UnlockAudioDevice(this->audiodev);
#endif
    }
}

void Soundnik::reset()
{
    this->timerwrapper.reset();
    this->aywrapper.reset();
}
