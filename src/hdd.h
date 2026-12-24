// hdd.h -- НЖМД Вектора-06Ц для стенда: регистры ATA на портах 50h..58h.
//
// Винчестер в Векторе подключён как обычный IDE, только шина данных разобрана
// на два порта. Регистры ATA лежат подряд с 50h:
//
//      50h  данные, младший байт слова
//      51h  ошибка (чтение) / особенности (запись)
//      52h  счётчик секторов
//      53h  LBA[7..0]
//      54h  LBA[15..8]
//      55h  LBA[23..16]
//      56h  режим и LBA[27..24]
//      57h  состояние (чтение) / команда (запись)
//      58h  данные, старший байт слова
//
// Адрес -- LBA (разряд 6 регистра 56h, так работает T-72) или CHS: так читает
// загрузчик boots v3.0 (ПЗУ «Вектора» и встроенное в v06x), сектор в 53h с
// единицы, головка в 56h, цилиндр в 54h/55h. Геометрия CHS -- как у платы
// ComboLite (fw/hdd4.c, fw/hdd_emu.c): из сектора 0 образа (80h -- секторов на
// дорожку, 81h -- головок), иначе 63 x 16; команда 91h задаёт свою.
//
// Порядок обмена взят у самой T-72 (Source/_E200h.asm, L_D8C1 и L_D8CF):
// на чтении IN 50h отдаёт младший байт очередного слова, IN 58h -- старший;
// на записи сначала OUT 58h запоминает старший байт, а OUT 50h досылает
// младший, и слово уходит на диск. Команд система знает три: 20h -- читать
// сектор, 30h -- писать, 10h -- сброс на нулевой цилиндр.
//
// Признаки состояния нужны ровно те, что T-72 проверяет: после команды
// 40h (готов) и 08h (буфер ждёт данных), после обмена -- 50h (готов и
// позиционирован) и без 08h. Без образа порты молчат (0FFh), и система
// решает, что НЖМД нет, -- как и раньше.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

class Hdd
{
    FILE* file = nullptr;
    std::string path;
    long sectors = 0;           // сколько секторов в образе
    uint8_t buf[512];
    unsigned ptr = 512;         // сколько байт буфера уже отдано или принято
    uint8_t hi = 0;             // защёлка старшего байта слова
    uint8_t count = 1;          // сколько секторов осталось в операции
    uint8_t lba[4] = {0, 0, 0, 0xe0};
    uint8_t status = 0x50;      // готов, позиционирован, ошибок нет
    uint32_t cur = 0;           // сектор операции (LBA), считается при команде
    unsigned heads = 16, spt = 63;  // геометрия CHS
    bool writing = false;

    static const uint8_t ST_READY = 0x50;       // готов и позиционирован
    static const uint8_t ST_DATA = 0x58;        // ... и буфер ждёт данных
    static const uint8_t ST_ERR = 0x51;         // ... и ошибка

    bool lba_mode() const { return lba[3] & 0x40; }

    // адрес по регистрам при команде; false -- за пределами геометрии CHS
    bool address()
    {
        if (lba_mode()) {
            cur = ((uint32_t)(lba[3] & 0x0f) << 24) | ((uint32_t)lba[2] << 16) |
                  ((uint32_t)lba[1] << 8) | lba[0];
            return true;
        }
        unsigned cyl = (unsigned)lba[2] << 8 | lba[1], head = lba[3] & 0x0f;
        if (lba[0] == 0 || lba[0] > spt || head >= heads) return false;
        cur = (uint32_t)((cyl * heads + head) * spt + (lba[0] - 1u));
        return true;
    }

    uint32_t sector() const { return cur; }

    void next_sector()
    {
        ++cur;
        if (lba_mode()) {
            for (int i = 0; i < 3; ++i) {
                if (++lba[i]) break;
            }
        }
    }

    // За концом образа настоящий винчестер отвечает ошибкой, и так же отвечаем
    // мы: иначе обрезанный образ читался бы как заполненный нулями, и путь
    // обработки дисковой ошибки на стенде не показать вовсе.
    bool seek()
    {
        return file && (long)sector() < sectors &&
               fseek(file, (long)sector() * 512, SEEK_SET) == 0;
    }

    void start_read(bool first = false)
    {
        if ((first && !address()) || !seek()) { status = ST_ERR; return; }
        size_t got = fread(buf, 1, sizeof(buf), file);
        for (size_t i = got; i < sizeof(buf); ++i) buf[i] = 0;
        ptr = 0;
        writing = false;
        status = ST_DATA;
    }

    void start_write(bool first = false)
    {
        if ((first && !address()) || !seek()) { status = ST_ERR; return; }
        ptr = 0;
        writing = true;
        status = ST_DATA;
    }

    void finish_sector()
    {
        if (writing) {
            if (!seek() || fwrite(buf, 1, sizeof(buf), file) != sizeof(buf)) {
                status = ST_ERR;
                return;
            }
            fflush(file);
        }
        next_sector();
        if (count > 1) {
            --count;
            if (writing) start_write(); else start_read();
        } else {
            count = 1;
            status = ST_READY;
        }
    }

public:
    ~Hdd() { if (file) fclose(file); }

    bool attached() const { return file != nullptr; }
    const std::string& name() const { return path; }

    // Образ открывается на запись: всё, что система на него положит, остаётся
    // в файле. Для проверок это и нужно -- прогон делается по копии.
    bool attach(const std::string& p)
    {
        if (file) { fclose(file); file = nullptr; }
        path = p;
        file = fopen(p.c_str(), "r+b");
        if (!file) file = fopen(p.c_str(), "rb");   // только чтение -- тоже годится
        if (file) {
            fseek(file, 0, SEEK_END);
            sectors = ftell(file) / 512;
            uint8_t s0[512];
            heads = 16; spt = 63;
            if (fseek(file, 0, SEEK_SET) == 0 && fread(s0, 1, sizeof(s0), file) == sizeof(s0) &&
                s0[0x80] && s0[0x81] && s0[0x81] <= 16) {
                spt = s0[0x80];
                heads = s0[0x81];
            }
        }
        return file != nullptr;
    }

    // Новая дискета в конце образа (NEWDISK канала ComboLite, как fw/hdd_fold.c): 1570 секторов
    // E5h с 82 + 1570*(N-1), метка (непустая) -- в секторе 1568 «HDLB» + 32 знака, число дискет в
    // заголовке (слово 84h) -- N. Возвращает N; -4 -- нет образа или не записалось.
    int add_disk(const uint8_t * label, int len)
    {
        uint8_t s0[512], sec[512];
        if (!file || fseek(file, 0, SEEK_SET) != 0 || fread(s0, 1, 512, file) != 512) return -4;
        unsigned n = (unsigned)(s0[0x84] | s0[0x85] << 8) + 1;
        long base = 82 + 1570L * (n - 1);
        memset(sec, 0xe5, sizeof(sec));
        for (long k = 0; k < 1570; ++k) {
            uint8_t * p = sec;
            uint8_t lab[512];
            if (k == 1568 && len > 0) {
                memset(lab, 0xe5, sizeof(lab));
                memcpy(lab, "HDLB", 4);
                memset(lab + 4, ' ', 32);
                memcpy(lab + 4, label, len > 32 ? 32 : len);
                p = lab;
            }
            if (fseek(file, (base + k) * 512, SEEK_SET) != 0 || fwrite(p, 1, 512, file) != 512) return -4;
        }
        s0[0x84] = (uint8_t)n;
        s0[0x85] = (uint8_t)(n >> 8);
        if (fseek(file, 0, SEEK_SET) != 0 || fwrite(s0, 1, 512, file) != 512) return -4;
        fflush(file);
        if (base + 1570 > sectors) sectors = base + 1570;
        return (int)n;
    }

    // Виртуальный дисковод ComboLite: на плате .fdd из папки fdd и дискета винчестера - один файл, здесь
    // образы разные. fdd_base -- где в образе винта дискета файла NNNN_Метка.fdd (NNNN -- 16-ричный номер):
    // 1560 секторов с каталога, в .fdd они за 8 системными дорожками (40960 байт). -1 -- такой нет.
    static const long FDD_SYS = 40960, FDD_LEN = 1560L * 512;
    long fdd_base(const std::string & path)
    {
        size_t s = path.find_last_of('/');
        std::string nm = s == std::string::npos ? path : path.substr(s + 1);
        if (!file || nm.size() < 4) return -1;
        char * e;
        std::string d = nm.substr(0, 4);
        long n = strtol(d.c_str(), &e, 16);
        long base = 82 + 1570L * (n - 1);
        return *e || n < 1 || base + 1570 > sectors ? -1 : base * 512;
    }
    // дискета винта -> файл path (перед подключением к дисководу)
    void to_fdd(const std::string & path)
    {
        long base = fdd_base(path);
        if (base < 0) return;
        FILE * f = fopen(path.c_str(), "r+b");
        if (!f) return;
        fseek(f, FDD_SYS, SEEK_SET);
        fseek(file, base, SEEK_SET);
        for (long k = 0; k < 1560; ++k) {
            uint8_t b[512];
            if (fread(b, 1, 512, file) != 512 || fwrite(b, 1, 512, f) != 512) break;
        }
        fclose(f);
    }
    // байт off файла .fdd записан дисководом -- и в дискету винта (base -- из fdd_base)
    void from_fdd(long base, long off, uint8_t v)
    {
        off -= FDD_SYS;
        if (!file || base < 0 || off < 0 || off >= FDD_LEN) return;
        if (fseek(file, base + off, SEEK_SET) == 0) fputc(v, file);
    }
    void sync() { if (file) fflush(file); }

    // Сектор образа для копировщика платы (порт 3Eh): мимо регистров ATA, позицию файла каждая
    // операция ATA задаёт сама (seek), так что чтение в середине обмена его не портит.
    // 0 -- прочитан, -1 -- нет образа или сектор за концом.
    int read_sector(uint32_t lba, uint8_t * out)
    {
        if (!file || (long)lba >= sectors || fseek(file, (long)lba * 512, SEEK_SET) != 0) return -1;
        return fread(out, 1, 512, file) == 512 ? 0 : -1;
    }

    uint8_t read(int reg)
    {
        if (!file) return 0xff;
        switch (reg) {
            case 0:                             // данные, младший байт
                if (ptr + 1 < sizeof(buf)) {
                    uint8_t lo = buf[ptr];
                    hi = buf[ptr + 1];
                    ptr += 2;
                    if (ptr >= sizeof(buf)) finish_sector();
                    return lo;
                }
                return 0;
            case 8:                             // данные, старший байт
                return hi;
            case 1: return status == ST_ERR ? 0x04 : 0x00;
            case 2: return count;
            case 3: case 4: case 5: case 6: return lba[reg - 3];
            case 7: return status;
            default: return 0xff;
        }
    }

    void write(int reg, uint8_t v)
    {
        if (!file) return;
        switch (reg) {
            case 8:                             // защёлка старшего байта
                hi = v;
                break;
            case 0:                             // ... и досылка младшего
                if (writing && ptr + 1 < sizeof(buf)) {
                    buf[ptr] = v;
                    buf[ptr + 1] = hi;
                    ptr += 2;
                    if (ptr >= sizeof(buf)) finish_sector();
                }
                break;
            case 2: count = v ? v : 1; break;
            case 3: case 4: case 5: case 6: lba[reg - 3] = v; break;
            case 7:
                switch (v) {
                    case 0x20: case 0x21: start_read(true); break;
                    case 0x30: case 0x31: start_write(true); break;
                    case 0x91:                  // геометрия CHS: головок, секторов на дорожку
                        if (count) { heads = (lba[3] & 0x0f) + 1u; spt = count; status = ST_READY; }
                        else status = ST_ERR;
                        break;
                    case 0x10:                  // сброс на нулевой цилиндр
                        ptr = sizeof(buf);
                        status = ST_READY;
                        break;
                    default:
                        status = ST_ERR;
                        break;
                }
                break;
            default:
                break;
        }
    }
};
