// Універсальний логер поверх EEPROM AT24C32.
// Кожен лог — рівно 32 байти (одна сторінка EEPROM), текст: "#15 Error: Failed to read memor\0".
// 128 слотів по колу (ring buffer), номери логів по колу 0..999.
#pragma once

#include <stdint.h>
#include "at24c32.h"

class Logger
{
public:
    static constexpr int LOG_SIZE   = AT24C32::PAGE_SIZE;   // 32 байти = одна сторінка
    static constexpr int SLOTS      = AT24C32::PAGES;       // 128 слотів
    static constexpr int MAX_NUMBER = 1000;                 // номери 0..999, потім знову 0

    // Перевірити зв'язок з EEPROM, просканувати всі слоти і знайти, де ми зупинились.
    bool begin(AT24C32 &eeprom);

    // Записати лог: write("Error", "Sensor %d timeout", 3) → "#16 Error: Sensor 3 timeout"
    bool write(const char *level, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

    int count() const { return count_; }          // скільки логів збережено (0..128)
    int firstNumber() const;                      // номер найстарішого (-1, якщо порожньо)
    int lastNumber() const { return lastNum_; }   // номер найновішого (-1, якщо порожньо)

    // Прочитати лог за номером. out — буфер на 32 байти. false — такого логу немає.
    bool readByNumber(int number, char *out);

    // Вивід через printf (у монітор порту)
    void printInfo();                     // кількість, перший і останній номер
    void printByNumber(int number);       // один лог
    void printRange(int from, int to);    // діапазон, можна через 0: printRange(995, 3)
    void printLast(int n);                // n найновіших
    void printAll();                      // усі збережені, від старого до нового

    bool clear();                         // стерти все (заповнити 0xFF)

    // Номер, менший на k, з урахуванням кола: back(2, 3) → 999
    static int back(int number, int k) { return ((number - k) % MAX_NUMBER + MAX_NUMBER) % MAX_NUMBER; }

private:
    static int parseNumber(const uint8_t *raw);    // "#123 ..." → 123, або -1 якщо слот порожній/битий
    bool readSlot(int slot, uint8_t *raw);          // прочитати слот (з повторами)
    bool writeSlot(int slot, const uint8_t *raw);   // записати слот і перевірити (з повторами)
    int slotOfNumber(int number) const;             // у якому слоті лежить лог з таким номером

    AT24C32 *ee_ = nullptr;
    int count_   = 0;     // скільки логів
    int head_    = -1;    // слот НАЙНОВІШОГО логу (-1 = порожньо)
    int lastNum_ = -1;    // номер найновішого логу
};
