/* Хранилище «ключ - значение» для программ «Вектора» (vchan 1Bh KV): файл на ключ,
 * <root>/пространство/ключ. Квазидиски и дискеты его не касаются: параметры программы
 * переживают перезаливку квазидиска по ВВОД+БЛК. Только stdio: проверяется на маке. */
#ifndef COMBO_KV_STORE_H
#define COMBO_KV_STORE_H
#include <stdint.h>

#define KV_NAME  31             /* знаков в «пространство/ключ»: столько несёт кадр канала */
#define KV_MAX   4096           /* байт в значении */

#define KV_ENAME (-1)           /* имя не годится */
#define KV_ENONE (-2)           /* такого ключа нет */
#define KV_EIO   (-3)           /* карта: чтение или запись не удались */

/* «пространство/ключ» (len байт) -> out (KV_NAME + 1): латиница, цифры, «_», «-» и точка внутри имени (не с
 * краю и не две подряд); заглавные — строчными. 0 или KV_ENAME. */
int kv_name(const char *s, int len, char *out);
/* name — от kv_name. Чтение: длина или ошибка. Запись — через «ключ~»: выключение посреди неё оставляет
 * прежнее или новое значение целиком. */
int kv_read(const char *root, const char *name, uint8_t *buf);
int kv_write(const char *root, const char *name, const uint8_t *buf, int len);
int kv_del(const char *root, const char *name);
#endif
