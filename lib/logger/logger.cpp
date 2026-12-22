// Логер: кільцевий буфер (ring buffer) логів в EEPROM.
//
// Як лежать логи в пам'яті (приклад, коли пам'ять уже переповнювалась):
//
//   слот:    0     1     2   ...   40    41    42   ...  127
//   номер: #969  #970  #971 ...  #9   #10   #883 ...  #968
//                                      ↑      ↑
//                              найновіший   найстаріший (наступний запис піде сюди)
//
// Номер найновішого НЕ обов'язково найбільший (#10 < #968), бо номери йдуть по колу 0..999.
// Тому найновіший шукаємо як місце, де ланцюжок "N, N+1, N+2..." обривається.
#include "logger.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>

// Скільки разів пробувати операцію з EEPROM, перш ніж здатися.
// Одиночний збій на I2C (завада, поганий контакт) не повинен губити лог.
static constexpr int RETRIES = 3;

// ---------- Допоміжні ----------

int Logger::parseNumber(const uint8_t *raw)
{
    // Справжній лог: '#', 1..3 цифри, пробіл, і десь у межах 32 байт — '\0'.
    // Чиста EEPROM заповнена 0xFF → raw[0] != '#' → слот порожній.
    if (raw[0] != '#')
        return -1;

    int n = 0, i = 1;
    while (i <= 3 && isdigit(raw[i]))
        n = n * 10 + (raw[i++] - '0');

    if (i == 1 || raw[i] != ' ')                    // немає цифр або після них не пробіл
        return -1;
    if (memchr(raw, '\0', LOG_SIZE) == nullptr)     // немає кінця рядка — битий запис
        return -1;
    return n;
}

bool Logger::readSlot(int slot, uint8_t *raw)
{
    for (int t = 0; t < RETRIES; t++)
        if (ee_->read(slot * LOG_SIZE, raw, LOG_SIZE) == ESP_OK)
            return true;
    return false;
}

bool Logger::writeSlot(int slot, const uint8_t *raw)
{
    // Після кожного запису читаємо назад і порівнюємо (verify) —
    // так точно знаємо, що в EEPROM лежить саме те, що хотіли записати.
    for (int t = 0; t < RETRIES; t++)
    {
        uint8_t check[LOG_SIZE];
        if (ee_->writePage(slot * LOG_SIZE, raw, LOG_SIZE) == ESP_OK &&
            ee_->read(slot * LOG_SIZE, check, LOG_SIZE) == ESP_OK &&
            memcmp(check, raw, LOG_SIZE) == 0)
            return true;
        printf("[logger] slot %d write failed, attempt %d/%d\n", slot, t + 1, RETRIES);
    }
    return false;
}

int Logger::slotOfNumber(int number) const
{
    if (count_ == 0 || number < 0 || number >= MAX_NUMBER)
        return -1;

    // На скільки цей номер "новіший" за найстаріший (з урахуванням переходу через 0)
    int offset = back(number, firstNumber());
    if (offset >= count_)
        return -1;                                  // такого логу вже/ще немає

    int oldest_slot = (head_ - (count_ - 1) + SLOTS) % SLOTS;
    return (oldest_slot + offset) % SLOTS;
}

// ---------- Старт ----------

bool Logger::begin(AT24C32 &eeprom)
{
    ee_ = &eeprom;
    count_ = 0;
    head_ = -1;
    lastNum_ = -1;

    // 1) Перевірка зв'язку
    if (!ee_->isPresent())
    {
        printf("[logger] EEPROM AT24C32 not found on I2C\n");
        return false;
    }

    // 2) Читаємо номери з усіх 128 слотів
    int num[SLOTS];
    for (int s = 0; s < SLOTS; s++)
    {
        uint8_t raw[LOG_SIZE];
        if (!readSlot(s, raw))
        {
            printf("[logger] EEPROM read error at slot %d\n", s);
            return false;
        }
        num[s] = parseNumber(raw);
    }

    // 3) Найновіший: слот з логом, після якого ланцюжок обривається —
    //    наступний слот порожній або має номер не (N + 1). Для #999 наступний має бути #0.
    for (int s = 0; s < SLOTS && head_ < 0; s++)
    {
        int next = (s + 1) % SLOTS;
        if (num[s] >= 0 && num[next] != (num[s] + 1) % MAX_NUMBER)
        {
            head_ = s;
            lastNum_ = num[s];
        }
    }

    if (head_ < 0)
    {
        printf("[logger] EEPROM is empty, starting from #0, slot 0\n");
        return true;
    }

    // 4) Скільки логів: йдемо від найновішого назад, поки номери йдуть підряд
    count_ = 1;
    while (count_ < SLOTS && num[(head_ - count_ + SLOTS) % SLOTS] == back(lastNum_, count_))
        count_++;

    printf("[logger] restored: %d logs, last #%d in slot %d, next write -> slot %d\n",
           count_, lastNum_, head_, (head_ + 1) % SLOTS);
    return true;
}

// ---------- Запис ----------

bool Logger::write(const char *level, const char *fmt, ...)
{
    if (ee_ == nullptr)
        return false;

    int slot   = (head_ + 1) % SLOTS;               // наступний слот по колу (з -1 → 0)
    int number = (lastNum_ + 1) % MAX_NUMBER;       // наступний номер по колу (з -1 → 0)

    // Рівно 32 байти: текст + нулі до кінця. Задовгий текст обрізається, '\0' завжди останній.
    char buf[LOG_SIZE] = {};
    int n = snprintf(buf, sizeof(buf), "#%d %s: ", number, level);
    if (n < LOG_SIZE)
    {
        va_list args;
        va_start(args, fmt);
        vsnprintf(buf + n, sizeof(buf) - n, fmt, args);
        va_end(args);
    }

    // Адреса slot * 32 завжди вирівняна на 32 → лог займає рівно одну сторінку
    if (!writeSlot(slot, (const uint8_t *)buf))
        return false;

    head_ = slot;
    lastNum_ = number;
    if (count_ < SLOTS)
        count_++;                                   // коли 128 — найстаріший просто перезаписали
    return true;
}

bool Logger::clear()
{
    uint8_t empty[LOG_SIZE];
    memset(empty, 0xFF, sizeof(empty));             // 0xFF = "чиста" EEPROM
    for (int s = 0; s < SLOTS; s++)
        if (!writeSlot(s, empty))
            return false;
    count_ = 0;
    head_ = -1;
    lastNum_ = -1;
    return true;
}

// ---------- Читання ----------

int Logger::firstNumber() const
{
    return count_ == 0 ? -1 : back(lastNum_, count_ - 1);
}

bool Logger::readByNumber(int number, char *out)
{
    int slot = slotOfNumber(number);
    if (slot < 0 || !readSlot(slot, (uint8_t *)out))
        return false;
    out[LOG_SIZE - 1] = '\0';                                  // про всяк випадок
    return parseNumber((const uint8_t *)out) == number;        // перевірка, що прочитали саме його
}

// ---------- Вивід ----------

void Logger::printInfo()
{
    if (count_ == 0)
    {
        printf("Logs: 0 (empty)\n");
        return;
    }
    printf("Logs: %d of %d | first #%d | last #%d%s\n",
           count_, SLOTS, firstNumber(), lastNum_,
           firstNumber() > lastNum_ ? " (numbering wrapped through #0)" : "");
}

void Logger::printByNumber(int number)
{
    char log[LOG_SIZE];
    if (readByNumber(number, log))
        printf("  %s\n", log);
    else
        printf("  #%d not found\n", number);
}

void Logger::printRange(int from, int to)
{
    if (count_ == 0)
    {
        printf("  (no logs)\n");
        return;
    }
    int first = firstNumber();
    int off_from = back(from, first);               // позиція від найстарішого
    int off_to   = back(to, first);

    if (off_from >= count_ || off_to >= count_ || off_from > off_to)
    {
        printf("  range #%d..#%d is not stored (have #%d..#%d)\n", from, to, first, lastNum_);
        return;
    }
    for (int off = off_from; off <= off_to; off++)
        printByNumber((first + off) % MAX_NUMBER);
}

void Logger::printLast(int n)
{
    if (n > count_)
        n = count_;
    if (n <= 0)
        printf("  (no logs)\n");
    else
        printRange(back(lastNum_, n - 1), lastNum_);
}

void Logger::printAll()
{
    printLast(count_);
}
