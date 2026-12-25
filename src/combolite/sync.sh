#!/bin/sh
# Взять код ESP платы ComboLite в эмулятор: канал «Вектор» <-> ESP и Wi-Fi
# модем работают здесь те же, что на плате.
#
#   src/combolite/sync.sh ~/src/v06c-combolite/fw
#
# Файлы копируются, а не ссылаются: эмулятор должен собираться и без
# репозитория платы рядом. Править -- там, сюда -- только этим скриптом.
set -e
FW=${1:?путь к fw/ репозитория ComboLite}
HERE=$(cd "$(dirname "$0")" && pwd)
for f in vchan.c vchan.h modem.c modem.h bbslist.c bbslist.h \
         inflate.c inflate.h fetch.h fetch_curl.c netcompat.h vchan_sim.c board.h combo.h \
         music.c music.h setup_img.c setup_img.h kv_store.c kv_store.h; do
    cp "$FW/$f" "$HERE/$f"
done
# папка «карты» на маке длиннее, чем /sd на плате
sed -i.bak -e 's/PATH_MAX_KV 96/PATH_MAX_KV 640/' "$HERE/kv_store.c"; rm -f "$HERE/kv_store.c.bak"
# vchan_sim.c считает вызовы setup_enter/setup_leave; здесь их настоящие версии (setuphost.c),
# поэтому счётчики делаем слабыми символами. music.c в vchan_sim.c включён, а не собирается отдельно.
sed -i.bak -e 's/^void setup_enter(void) {/__attribute__((weak)) void setup_enter(void) {/' \
           -e 's/^void setup_leave(void) {/__attribute__((weak)) void setup_leave(void) {/' \
           -e 's/^int  setup_enter_file(int slot) {/__attribute__((weak)) int  setup_enter_file(int slot) {/' "$HERE/vchan_sim.c"
rm -f "$HERE/vchan_sim.c.bak"
# SETUP.COM и подставной загрузчик BOOTSq.bin -- массивами в setup_blobs.c (setuphost.c)
ROOT=$(dirname "$FW")
if [ -f "$ROOT/sw/SETUP.COM" ] && [ -f "$ROOT/hdl/vendor/boots3/BOOTSq.bin" ]; then
    T=$(mktemp -d)
    cp "$ROOT/sw/SETUP.COM" "$T/bh_setup_com"
    cp "$ROOT/hdl/vendor/boots3/BOOTSq.bin" "$T/bh_bootsq"
    { echo "/* Сгенерировано sync.sh из sw/SETUP.COM, hdl/vendor/boots3/BOOTSq.bin и sw/TEST.COM платы. */"
      [ -f "$ROOT/sw/TEST.COM" ] && cp "$ROOT/sw/TEST.COM" "$T/bh_test_com"
      (cd "$T" && xxd -i bh_setup_com && xxd -i bh_bootsq && { [ -f bh_test_com ] && xxd -i bh_test_com; true; }) | sed -e 's/^unsigned char/const unsigned char/' -e 's/^unsigned int/const unsigned int/'
    } > "$HERE/setup_blobs.c"
    rm -rf "$T"
fi
git -C "$FW" log -1 --format='%H' > "$HERE/FW_VERSION" 2>/dev/null || true
# проигрыватель PCM (порт 3Ch) -- есть только в fw rev5 и новее; иначе остаётся прежний.
# pcm_host.c и pcm_host.h -- не отсюда: это модель ПЛИС и задачи ESP, общая с Emu80
if [ -f "$FW/pcm_play.c" ]; then
    for f in pcm_play.c pcm_play.h pcm_src.c pcm_src.h pcm_mp3.c pcm_mod.c cpy.c cpy.h; do
        cp "$FW/$f" "$HERE/$f"
    done
    mkdir -p "$HERE/vendor/minimp3" "$HERE/vendor/micromod"
    cp "$FW/vendor/minimp3/minimp3.h" "$FW/vendor/minimp3/LICENSE" "$HERE/vendor/minimp3/"
    cp "$FW/vendor/micromod/micromod.c" "$FW/vendor/micromod/micromod.h" "$FW/vendor/micromod/licence.txt" "$HERE/vendor/micromod/"
    git -C "$FW" log -1 --format='%H' > "$HERE/PCM_VERSION" 2>/dev/null || true
fi
echo "взято из $FW"
