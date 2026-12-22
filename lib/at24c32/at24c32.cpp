// Драйвер AT24C32. Усе — з даташиту AT24C32 (розділи "Write Operations" і "Read Operations").
#include "at24c32.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "at24c32";          // тег для ESP_LOGx — видно, звідки повідомлення
static constexpr int TIMEOUT_MS = 100;       // скільки чекати на одну I2C-передачу
static constexpr int WRITE_CYCLE_MAX_US = 20000;  // за даташитом запис ≤ 10 мс, беремо із запасом

esp_err_t AT24C32::begin(i2c_master_bus_handle_t bus, uint8_t address)
{
    bus_ = bus;
    address_ = address;

    // Під час ACK polling мікросхема навмисно не відповідає, а драйвер ESP-IDF
    // друкує на кожну таку спробу помилку "probe device timeout". Для нас це норма — вимикаємо.
    esp_log_level_set("i2c.master", ESP_LOG_NONE);

    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;  // звичайна 7-бітна адреса
    cfg.device_address  = address;             // 0x50
    cfg.scl_speed_hz    = 100000;              // 100 кГц: AT24C32 вміє і 400, але так надійніше
    return i2c_master_bus_add_device(bus_, &cfg, &dev_);
}

bool AT24C32::isPresent()
{
    // probe = START + адреса + перевірка ACK + STOP (як наш сканер на STM)
    return i2c_master_probe(bus_, address_, TIMEOUT_MS) == ESP_OK;
}

esp_err_t AT24C32::read(uint16_t addr, uint8_t *data, size_t len)
{
    if (len == 0 || addr + len > SIZE)
        return ESP_ERR_INVALID_ARG;

    // Адреса комірки — 12 біт (0..4095), тому шлемо її ДВОМА байтами:
    // спершу старший, потім молодший. (У DS1307 вистачало одного байта.)
    uint8_t a[2] = { (uint8_t)(addr >> 8), (uint8_t)(addr & 0xFF) };

    // "Записати адресу, потім читати" — з repeated START між ними, однією транзакцією.
    // Після кожного байта мікросхема сама збільшує адресу, тож читати можна скільки завгодно підряд.
    esp_err_t err = i2c_master_transmit_receive(dev_, a, sizeof(a), data, len, TIMEOUT_MS);
    if (err != ESP_OK)
        ESP_LOGW(TAG, "read @%u failed: %s", addr, esp_err_to_name(err));
    return err;
}

esp_err_t AT24C32::writePage(uint16_t addr, const uint8_t *data, size_t len)
{
    // Всередині сторінки адреса "загортається" по колу: почнемо з адреси 30 і запишемо 4 байти —
    // байти 3 і 4 потраплять в 0 і 1 ТІЄЇ Ж сторінки, а не в наступну. Тому таке забороняємо.
    if (len == 0 || len > PAGE_SIZE || (addr % PAGE_SIZE) + len > PAGE_SIZE || addr + len > SIZE)
        return ESP_ERR_INVALID_ARG;

    uint8_t buf[2 + PAGE_SIZE];
    buf[0] = (uint8_t)(addr >> 8);              // адреса: старший байт
    buf[1] = (uint8_t)(addr & 0xFF);            //         молодший байт
    memcpy(&buf[2], data, len);                 // далі — самі дані

    esp_err_t err = i2c_master_transmit(dev_, buf, 2 + len, TIMEOUT_MS);
    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "write @%u failed: %s", addr, esp_err_to_name(err));
        return err;
    }

    // Після STOP мікросхема ще ~5 мс "пропалює" дані у свою пам'ять (internal write cycle).
    // Весь цей час вона НЕ відповідає на свою адресу. Чекаємо, поки знову відповість.
    return waitReady();
}

esp_err_t AT24C32::waitReady()
{
    // "ACK polling": стукаємо на адресу, доки не отримаємо ACK.
    // Швидше і правильніше, ніж просто чекати 10 мс "про запас".
    int64_t start = esp_timer_get_time();       // мікросекунди від старту
    while (esp_timer_get_time() - start < WRITE_CYCLE_MAX_US)
    {
        if (i2c_master_probe(bus_, address_, 10) == ESP_OK)
            return ESP_OK;
        vTaskDelay(1);                          // віддати процесор іншим задачам
    }
    ESP_LOGW(TAG, "no ACK after write cycle (%d us)", WRITE_CYCLE_MAX_US);
    return ESP_ERR_TIMEOUT;
}
