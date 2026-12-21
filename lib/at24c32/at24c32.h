// Низькорівневий драйвер EEPROM AT24C32 (I2C).
// Вміє тільки одне: читати і писати байти за адресою. Про логи він нічого не знає.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

class AT24C32
{
public:
    static constexpr uint16_t SIZE      = 4096;  // 32 Кбіт = 4096 байт
    static constexpr uint16_t PAGE_SIZE = 32;    // сторінка: за один запис — не більше 32 байт
    static constexpr uint16_t PAGES     = SIZE / PAGE_SIZE;  // 128 сторінок

    // Підключити мікросхему до вже створеної шини I2C. Адреса 0x50 (A0=A1=A2=0 на платі HW-111).
    esp_err_t begin(i2c_master_bus_handle_t bus, uint8_t address = 0x50);

    // Чи відповідає мікросхема (ACK на своїй адресі)
    bool isPresent();

    // Прочитати len байт починаючи з addr. Читати можна скільки завгодно підряд.
    esp_err_t read(uint16_t addr, uint8_t *data, size_t len);

    // Записати до 32 байт в ОДНУ сторінку. Запис не може перетинати межу сторінки.
    esp_err_t writePage(uint16_t addr, const uint8_t *data, size_t len);

private:
    esp_err_t waitReady();          // дочекатися кінця внутрішнього запису (до ~5 мс)

    i2c_master_bus_handle_t bus_ = nullptr;
    i2c_master_dev_handle_t dev_ = nullptr;
    uint8_t address_ = 0x50;
};
