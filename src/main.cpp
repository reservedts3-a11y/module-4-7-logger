// Модуль 4.7 — Універсальний логер. Тестова програма.
// ESP32-S3 + EEPROM AT24C32 (плата HW-111): SDA → GPIO8, SCL → GPIO9, VCC → 3V3, GND → GND.
//
// Що робить:
//  1) при старті знаходить у EEPROM останній лог і продовжує нумерацію;
//  2) пише лог "Boot" і кілька тестових (температура, тиск, помилка) і показує їх;
//  3) кожні 10 с пише "температуру";
//  4) приймає команди з монітора порту: help, info, show, range, last, all, add, clear.
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_random.h"
#include "at24c32.h"
#include "logger.h"

// 1 = при старті записати 1000 логів, щоб побачити перехід #999 → #0 і перезапис по колу
#define DEMO_FILL_1000  0

static constexpr gpio_num_t PIN_SDA = GPIO_NUM_8;
static constexpr gpio_num_t PIN_SCL = GPIO_NUM_9;
static constexpr uint32_t TEMP_PERIOD_MS = 10000;    // як часто писати "температуру"

static AT24C32 eeprom;
static Logger logger;

// Записати лог і повідомити, якщо не вдалося (а не мовчати)
#define LOG(level, ...)                                              \
    do {                                                             \
        if (!logger.write(level, __VA_ARGS__))                       \
            printf("!! log write FAILED (EEPROM/I2C error)\n");      \
    } while (0)

// Імітація датчиків, щоб було що записувати
static int fake_temp()     { return 20 + (int)(esp_random() % 8); }      // 20..27 °C
static int fake_pressure() { return 1000 + (int)(esp_random() % 30); }   // 1000..1029 гПа

// ---------- I2C ----------

// На ESP32 спершу створюється "шина", потім до неї додаються пристрої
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

// ---------- Консоль (команди з монітора порту) ----------

static void console_init()
{
    // Повноцінний драйвер UART0, щоб можна було не лише писати (printf), а й ЧИТАТИ
    uart_driver_install(UART_NUM_0, 256, 0, 0, nullptr, 0);
    uart_vfs_dev_use_driver(UART_NUM_0);            // printf тепер теж іде через цей драйвер
}

// Збирає символи в рядок. Повертає true, коли натиснули Enter (рядок — у buf). Не блокує надовго.
static bool console_read_line(char *buf, int size, int *len)
{
    uint8_t c;
    while (uart_read_bytes(UART_NUM_0, &c, 1, pdMS_TO_TICKS(20)) == 1)
    {
        if (c == '\r' || c == '\n')
        {
            if (*len == 0)
                continue;                           // порожній Enter ігноруємо
            buf[*len] = '\0';
            *len = 0;
            printf("\n");
            return true;
        }
        if ((c == 8 || c == 127) && *len > 0)      // Backspace
        {
            (*len)--;
            printf("\b \b");
        }
        else if (c >= 0x20 && c < 0x7F && *len < size - 1)
        {
            buf[(*len)++] = (char)c;
            printf("%c", c);                        // "ехо": монітор сам не показує, що ти друкуєш
        }
        fflush(stdout);
    }
    return false;
}

static void print_prompt()
{
    printf("> ");
    fflush(stdout);
}

static void print_help()
{
    printf("Commands:\n"
           "  info        - count, first and last number\n"
           "  show N      - log #N\n"
           "  range A B   - logs #A..#B (can wrap: range 995 3)\n"
           "  last N      - last N logs\n"
           "  all         - all stored logs\n"
           "  add TEXT    - write your own log (Info)\n"
           "  clear       - erase EEPROM\n");
}

static void handle_command(const char *cmd)
{
    int a, b;
    if (strcmp(cmd, "help") == 0)
        print_help();
    else if (strcmp(cmd, "info") == 0)
        logger.printInfo();
    else if (sscanf(cmd, "show %d", &a) == 1)
        logger.printByNumber(a);
    else if (sscanf(cmd, "range %d %d", &a, &b) == 2)
        logger.printRange(a, b);
    else if (sscanf(cmd, "last %d", &a) == 1)
        logger.printLast(a);
    else if (strcmp(cmd, "all") == 0)
        logger.printAll();
    else if (strncmp(cmd, "add ", 4) == 0)
    {
        LOG("Info", "%s", cmd + 4);
        logger.printLast(1);
    }
    else if (strcmp(cmd, "clear") == 0)
        printf(logger.clear() ? "EEPROM cleared\n" : "clear FAILED\n");
    else
        printf("Unknown command. Type: help\n");
}

// ---------- Демонстрація ----------

static void write_demo_logs()
{
#if DEMO_FILL_1000
    printf("Writing 1000 logs (~15 s)...\n");
    for (int i = 0; i < 1000; i++)
        LOG("Info", "fill %d", i);
    logger.printInfo();
#endif

    LOG("Info", "Boot");
    LOG("Info", "Temp %dC", fake_temp());
    LOG("Info", "Pressure %d hPa", fake_pressure());
    LOG("Error", "Failed to read memory block");    // задовге — обріжеться до 32 байт

    printf("\n-- last 4 --\n");
    logger.printLast(4);
    printf("\n");
    logger.printInfo();
}

extern "C" void app_main(void)   // extern "C": ESP-IDF шукає функцію з C-іменем, а файл у нас .cpp
{
    vTaskDelay(pdMS_TO_TICKS(2000));                // дати час відкрити монітор порту
    console_init();
    printf("\n===== Module 4.7: EEPROM logger =====\n");

    i2c_master_bus_handle_t bus = i2c_bus_init();
    ESP_ERROR_CHECK(eeprom.begin(bus, 0x50));

    if (!logger.begin(eeprom))                      // знайти останній лог і продовжити з нього
    {
        printf("Logger init failed. Check wiring: SDA=GPIO8, SCL=GPIO9, VCC=3V3.\n");
        return;
    }
    logger.printInfo();

    write_demo_logs();

    printf("\n");
    print_help();
    print_prompt();

    // Головний цикл: команди з терміналу + "температура" кожні 10 с
    char line[64];
    int len = 0;
    TickType_t next_temp = xTaskGetTickCount() + pdMS_TO_TICKS(TEMP_PERIOD_MS);

    while (true)
    {
        if (console_read_line(line, sizeof(line), &len))
        {
            handle_command(line);
            print_prompt();
        }

        // (int32_t)(a - b) >= 0 — порівняння часу, яке не ламається при переповненні лічильника
        if ((int32_t)(xTaskGetTickCount() - next_temp) >= 0)
        {
            next_temp += pdMS_TO_TICKS(TEMP_PERIOD_MS);
            LOG("Info", "Temp %dC", fake_temp());   // тихо, щоб не заважати набирати команди
        }
    }
}
