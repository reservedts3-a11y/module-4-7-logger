// Модуль 4.7 — Універсальний логер. Тестова програма.
// ESP32-S3 + EEPROM AT24C32 (плата HW-111): SDA → GPIO8, SCL → GPIO9, VCC → 3V3, GND → GND.
//
// Що робить:
//  1) при старті знаходить у EEPROM останній лог і продовжує нумерацію;
//  2) пише лог "Boot" і кілька тестових (температура, тиск, помилка);
//  3) показує: кількість, перший/останній, лог за номером, діапазон;
//  4) далі кожні 10 с пише "температуру". Натисни RESET — нумерація продовжиться, логи не зникнуть.
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_random.h"
#include "at24c32.h"
#include "logger.h"

// 1 = один раз записати 1000 логів, щоб побачити перехід #999 → #0 і перезапис по колу
#define DEMO_FILL_1000  0

static constexpr gpio_num_t PIN_SDA = GPIO_NUM_8;
static constexpr gpio_num_t PIN_SCL = GPIO_NUM_9;

static AT24C32 eeprom;
static Logger logger;

// Записати лог і повідомити, якщо не вдалося (а не мовчати)
#define LOG(level, ...)                                              \
    do {                                                             \
        if (!logger.write(level, __VA_ARGS__))                       \
            printf("!! log write FAILED (EEPROM/I2C error)\n");      \
    } while (0)

// Створити шину I2C (на ESP32 спершу "шина", потім до неї додаються пристрої)
static i2c_master_bus_handle_t i2c_bus_init()
{
    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = -1;                              // -1 = вибрати вільний I2C-контролер автоматично
    cfg.sda_io_num = PIN_SDA;
    cfg.scl_io_num = PIN_SCL;
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.glitch_ignore_cnt = 7;                      // фільтр коротких завад на лініях
    cfg.flags.enable_internal_pullup = 1;           // внутрішня підтяжка (на HW-111 є і своя)

    i2c_master_bus_handle_t bus = nullptr;
    ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &bus)); // помилка тут = невірні піни, програма зупиниться
    return bus;
}

// Імітація датчиків, щоб було що записувати
static int fake_temp()     { return 20 + (int)(esp_random() % 80) / 10; }   // 20..27 °C
static int fake_pressure() { return 1000 + (int)(esp_random() % 30); }      // 1000..1029 гПа

extern "C" void app_main(void)   // extern "C": ESP-IDF шукає функцію з C-іменем, а файл у нас .cpp
{
    vTaskDelay(pdMS_TO_TICKS(2000));                // дати час відкрити монітор порту
    printf("\n===== Module 4.7: EEPROM logger =====\n");

    i2c_master_bus_handle_t bus = i2c_bus_init();
    ESP_ERROR_CHECK(eeprom.begin(bus, 0x50));

    // --- 1. Старт: знайти останній лог ---
    if (!logger.begin(eeprom))
    {
        printf("Logger init failed. Check wiring: SDA=GPIO8, SCL=GPIO9, VCC=3V3.\n");
        return;
    }
    logger.printInfo();

#if DEMO_FILL_1000
    printf("Writing 1000 logs (~10 s)...\n");
    for (int i = 0; i < 1000; i++)
        LOG("Info", "fill %d", i);
    logger.printInfo();
#endif

    // --- 2. Запис кількох логів ---
    LOG("Info", "Boot");
    LOG("Info", "Temp %dC", fake_temp());
    LOG("Info", "Pressure %d hPa", fake_pressure());
    LOG("Error", "Failed to read memory block");   // задовге — обріжеться до 32 байт

    // --- 3. Вивід ---
    printf("\n-- info --\n");
    logger.printInfo();

    int last = logger.lastNumber();
    int from = (last - 3 + 1000) % 1000;            // на 3 менше, з переходом через 0: 1 → 998
    printf("\n-- last 4 (range #%d..#%d) --\n", from, last);
    logger.printRange(from, last);

    printf("\n-- by number: first (#%d) --\n", logger.firstNumber());
    logger.printByNumber(logger.firstNumber());

    printf("\n-- by number: not existing (#%d) --\n", (last + 1) % 1000);
    logger.printByNumber((last + 1) % 1000);

    // --- 4. Далі — "температура" кожні 10 с ---
    printf("\n-- every 10 s: new log --\n");
    while (true)
    {
        vTaskDelay(pdMS_TO_TICKS(10000));
        LOG("Info", "Temp %dC", fake_temp());
        logger.printByNumber(logger.lastNumber());
    }
}
