// Драйвер AT24C32. Усе — з даташиту AT24C32 (розділи "Write Operations" і "Read Operations").
#include "at24c32.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"
#include <stdio.h>

static constexpr int TIMEOUT_MS = 100;   // скільки чекати на одну I2C-передачу

esp_err_t AT24C32::begin(i2c_master_bus_handle_t bus, uint8_t address)
{
    bus_ = bus;
    address_ = address;

    // Під час ACK polling мікросхема навмисно не відповідає, а драйвер ESP-IDF
    // друкує на кожну таку спробу червону помилку "probe device timeout". Для нас це норма — вимикаємо.
    esp_log_level_set("i2c.master", ESP_LOG_NONE);

    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;  // звичайна 7-бітна адреса
    cfg.device_address  = address;             // 0x50
    cfg.scl_speed_hz    = 100000;              // 100 кГц: на 3.3 В AT24C32 вміє і 400, але так надійніше
    return i2c_master_bus_add_device(bus_, &cfg, &dev_);
}

bool AT24C32::isPresent()
{
    // probe = START + адреса + перевірка ACK + STOP (як наш сканер на STM)
    return i2c_master_probe(bus_, address_, TIMEOUT_MS) == ESP_OK;
}

esp_err_t AT24C32::read(uint16_t addr, uint8_t *data, size_t len)
{
    // У AT24C32 адреса комірки — 12 біт (0..4095), тому шлемо її ДВОМА байтами:
    // спершу старший, потім молодший. (У DS1307 вистачало одного байта.)
    uint8_t a[2] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xFF) };

    // "Записати адресу, потім читати" — з repeated START між ними, однією транзакцією.
    // Після кожного прочитаного байта мікросхема сама збільшує адресу,
    // тому можна читати хоч усі 4096 байт підряд.
    esp_err_t err = i2c_master_transmit_receive(dev_, a, sizeof(a), data, len, TIMEOUT_MS);
    if (err != ESP_OK)
        printf("[at24c32] read @%u failed: %s\n", addr, esp_err_to_name(err));   // діагностика
    return err;
}

esp_err_t AT24C32::writePage(uint16_t addr, const uint8_t *data, size_t len)
{
    // Перевірка межі сторінки: всередині сторінки адреса "загортається" по колу.
    // Якщо почати з адреси 30 і записати 4 байти — байти 3 і 4 потраплять у 0 і 1
    // ТІЄЇ Ж сторінки, а не в наступну. Тому таке просто забороняємо.
    if (len == 0 || len > PAGE_SIZE || (addr % PAGE_SIZE) + len > PAGE_SIZE || addr + len > SIZE)
        return ESP_ERR_INVALID_ARG;

    uint8_t buf[2 + PAGE_SIZE];
    buf[0] = (uint8_t)(addr >> 8);              // адреса: старший байт
    buf[1] = (uint8_t)(addr & 0xFF);            //         молодший байт
    memcpy(&buf[2], data, len);                 // далі — самі дані

    esp_err_t err = i2c_master_transmit(dev_, buf, 2 + len, TIMEOUT_MS);
    if (err != ESP_OK)
    {
        printf("[at24c32] write @%u: transmit failed: %s\n", addr, esp_err_to_name(err));   // діагностика
        return err;
    }

    // Після STOP мікросхема ще ~5 мс "пропалює" дані у свою пам'ять (internal write cycle).
    // Весь цей час вона НЕ відповідає на свою адресу. Чекаємо, поки знову відповість.
    return waitReady();
}

esp_err_t AT24C32::waitReady()
{
    // "ACK polling": стукаємо на адресу, доки не отримаємо ACK.
    // Це швидше і правильніше, ніж просто чекати 10 мс "про запас".
    int64_t start = esp_timer_get_time();       // мікросекунди від старту
    esp_err_t last = ESP_FAIL;
    int tries = 0;
    while (esp_timer_get_time() - start < 20000) // максимум 20 мс (за даташитом цикл запису ≤ 10 мс)
    {
        tries++;
        last = i2c_master_probe(bus_, address_, 10);
        if (last == ESP_OK)
            return ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    printf("[at24c32] waitReady: no ACK after %d tries, last: %s\n", tries, esp_err_to_name(last));   // діагностика
    return ESP_ERR_TIMEOUT;
}
