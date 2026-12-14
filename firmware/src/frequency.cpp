#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "frequency.h"

#define FREQ_PIN GPIO_NUM_39

float frequency;
gpio_mode_t mode = GPIO_MODE_INPUT;
constexpr size_t RMT_RX_SYMBOLS = 128;
constexpr uint32_t RMT_RESOLUTION_HZ = 2000000;

rmt_channel_handle_t rx_channel;
rmt_symbol_word_t rx_symbols[RMT_RX_SYMBOLS];
TaskHandle_t rx_task_handle;
TimerHandle_t rmt_timer;

static void rmt_timer_callback(TimerHandle_t xTimer) {
    if (mode == GPIO_MODE_DISABLE) {
        // Callback never happened :(
        mode = GPIO_MODE_INPUT;
        frequency = 0;
    } else {
        mode = GPIO_MODE_DISABLE;
    }
    gpio_set_direction(FREQ_PIN, mode);
}

bool rmt_rx_done_callback(rmt_channel_handle_t, const rmt_rx_done_event_data_t *event_data, void *) {
    BaseType_t higher_priority_task_woken = pdFALSE;
    xTaskNotifyFromISR(rx_task_handle, static_cast<uint32_t>(event_data->num_symbols), eSetValueWithOverwrite, &higher_priority_task_woken);
    return higher_priority_task_woken == pdTRUE;
}

void rmt_rx_task(void *arg) {
    const rmt_receive_config_t receive_config = {
        .signal_range_min_ns = 100000, // 200 ticks at 2MHz
        .signal_range_max_ns = 20000000, // 20ms idle threshold
    };

    ESP_ERROR_CHECK(rmt_receive(rx_channel, rx_symbols, sizeof(rx_symbols), &receive_config));

    while (true) {
        uint32_t num_items = 0;
        xTaskNotifyWait(0, UINT32_MAX, &num_items, portMAX_DELAY);
        float newFreq = 0;
        if (num_items > 2) {
            size_t count = num_items - 2;
            double mult = (RMT_RESOLUTION_HZ * 1.0) / count;
            for (size_t i = 0; i < count; i++) {
                const rmt_symbol_word_t *symbol = &rx_symbols[i + 1];
                uint32_t duration = symbol->duration0 + symbol->duration1;
                if (duration > 0) {
                    newFreq += mult / duration;
                }
            }

            frequency = newFreq;
        }

        mode = GPIO_MODE_INPUT;
        gpio_set_direction(FREQ_PIN, mode);

        ESP_ERROR_CHECK(rmt_receive(rx_channel, rx_symbols, sizeof(rx_symbols), &receive_config));
    }
}

void Frequency::init() {
  const rmt_rx_channel_config_t rx_channel_config = {
    .gpio_num = FREQ_PIN,
    .clk_src = RMT_CLK_SRC_DEFAULT,
    .resolution_hz = RMT_RESOLUTION_HZ,
    .mem_block_symbols = RMT_RX_SYMBOLS,
  };
  ESP_ERROR_CHECK(rmt_new_rx_channel(&rx_channel_config, &rx_channel));

  const rmt_rx_event_callbacks_t callbacks = {
    .on_recv_done = rmt_rx_done_callback,
  };
  ESP_ERROR_CHECK(rmt_rx_register_event_callbacks(rx_channel, &callbacks, NULL));
  ESP_ERROR_CHECK(rmt_enable(rx_channel));

  // Clear stale readings after two seconds without received data.
  rmt_timer = xTimerCreate("rmt_timer", 1000 / portTICK_PERIOD_MS, true, NULL, rmt_timer_callback);
  xTimerStart(rmt_timer, 0);

  xTaskCreate(rmt_rx_task, "rmt_rx_task", 4096, NULL, 10, &rx_task_handle);
}

float Frequency::getFrequency() {
  return frequency;
}

Frequency freq;
