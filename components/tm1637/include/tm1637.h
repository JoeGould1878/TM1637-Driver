#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Opaque handle for the TM1637 device instance.
 * Utilising a handle allows multiple displays to be instantiated
 * and ensures thread-safe access via internal FreeRTOS mutexes.
 */
typedef struct tm1637_context_t* tm1637_handle_t;

/**
 * @brief Brightness boundaries.
 * The TM1637 supports pulse width modulation duty cycles from 1/16 up to 14/16.
 */
#define TM1637_BRIGHTNESS_MIN 0
#define TM1637_BRIGHTNESS_MAX 7

/**
 * @brief TM1637 hardware configuration structure.
 */
typedef struct {
    gpio_num_t clk_pin; /*!< GPIO pin connected to TM1637 CLK */
    gpio_num_t dio_pin; /*!< GPIO pin connected to TM1637 DIO */
    uint8_t brightness; /*!< Initial brightness level (0 to 7) */
} tm1637_config_t;

/**
 * @brief Initialise the TM1637 hardware and driver context.
 * 
 * This function allocates memory for the device context, configures the 
 * defined GPIOs as open-drain outputs with internal pull-ups, and instantiates 
 * the FreeRTOS mutex required for thread-safe operation.
 * 
 * @param[in]  config     Pointer to the configuration structure.
 * @param[out] handle_out Pointer to the handle to be populated.
 * @return 
 *      - ESP_OK: Initialisation successful.
 *      - ESP_ERR_INVALID_ARG: Null pointer passed or invalid GPIO.
 *      - ESP_ERR_NO_MEM: Failed to allocate context or mutex.
 */
esp_err_t tm1637_init(const tm1637_config_t *config, tm1637_handle_t *handle_out);

/**
 * @brief Set the display brightness.
 * 
 * @param[in] handle TM1637 device handle.
 * @param[in] level  Brightness level (0 to 7).
 * @return 
 *      - ESP_OK: Command acknowledged by TM1637.
 *      - ESP_ERR_INVALID_ARG: Handle is null or brightness out of bounds.
 *      - ESP_ERR_TIMEOUT: Device failed to ACK the command.
 */
esp_err_t tm1637_set_brightness(tm1637_handle_t handle, uint8_t level);

/**
 * @brief Write raw hexadecimal data to a specific digit segment.
 * 
 * @param[in] handle      TM1637 device handle.
 * @param[in] digit_index Target digit position (0 to 3).
 * @param[in] hex_val     8-bit segment mask to write.
 * @return 
 *      - ESP_OK: Command acknowledged.
 *      - ESP_ERR_INVALID_ARG: Handle is null or index out of bounds.
 *      - ESP_ERR_TIMEOUT: Device failed to ACK the data.
 */
esp_err_t tm1637_set_segment_raw(tm1637_handle_t handle, uint8_t digit_index, uint8_t hex_val);

/**
 * @brief Render a base-10 integer across the display.
 * 
 * @param[in] handle         TM1637 device handle.
 * @param[in] number         Integer to display (0 to 9999).
 * @param[in] leading_zeroes If true, pads the number with leading zeroes.
 * @return 
 *      - ESP_OK: Command acknowledged.
 *      - ESP_ERR_INVALID_ARG: Handle is null or number exceeds 9999.
 *      - ESP_ERR_TIMEOUT: Device failed to ACK the data.
 */
esp_err_t tm1637_set_number(tm1637_handle_t handle, uint16_t number, bool leading_zeroes);

/**
 * @brief Clear all display segments.
 * 
 * @param[in] handle TM1637 device handle.
 * @return esp_err_t 
 */
esp_err_t tm1637_clear(tm1637_handle_t handle);

/**
 * @brief De-initialise the TM1637 driver and free resources.
 * 
 * Resets GPIO configurations, deletes the FreeRTOS mutex, and frees the 
 * memory allocated for the device context.
 * 
 * @param[in] handle TM1637 device handle.
 * @return esp_err_t 
 */
esp_err_t tm1637_deinit(tm1637_handle_t handle);

#ifdef __cplusplus
}
#endif