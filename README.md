# TM1637 Driver

An ESP-IDF component for the TM1637 4-digit, 7-segment LED display module. It talks to the chip over the TM1637's two-wire (CLK + DIO) interface, bit-banged on any two GPIOs, and is safe to call from more than one FreeRTOS task.

## Features

- Any two GPIOs for CLK and DIO. No peripheral is used up.
- Show a whole number (0 to 9999), with or without leading zeroes.
- Write a raw segment mask to any one digit, for custom characters.
- Brightness control, 8 levels (0 to 7).
- Handle-based, so you can drive several displays at once.
- Thread-safe: each display has its own FreeRTOS mutex.
- Every call returns an `esp_err_t`, including a timeout if the module does not acknowledge.

## Wiring

| TM1637 module | ESP32 |
| --- | --- |
| CLK | any GPIO (you pass it in `clk_pin`) |
| DIO | any GPIO (you pass it in `dio_pin`) |
| VCC | 3.3 V or 5 V, per your module's rating |
| GND | GND |

The driver sets CLK and DIO as open-drain outputs with the internal pull-ups on, so most modules work without extra resistors. If your module is on a long lead, add external pull-ups.

## Install

Copy `components/tm1637` into your project's `components/` folder, or point your project at this repo:

```cmake
set(EXTRA_COMPONENT_DIRS "path/to/TM1637-Driver/components")
```

Then add `tm1637` to your component's `REQUIRES` or `PRIV_REQUIRES`.

## Usage

```c
#include "tm1637.h"

tm1637_handle_t display;

const tm1637_config_t config = {
    .clk_pin = GPIO_NUM_18,
    .dio_pin = GPIO_NUM_19,
    .brightness = 4,            // 0 to 7
};

ESP_ERROR_CHECK(tm1637_init(&config, &display));
ESP_ERROR_CHECK(tm1637_set_number(display, 1234, false));
```

## API

| Function | What it does |
| --- | --- |
| `tm1637_init(config, &handle)` | Sets up the GPIOs and mutex, returns a handle |
| `tm1637_set_brightness(handle, level)` | Brightness 0 to 7 |
| `tm1637_set_number(handle, number, leading_zeroes)` | Shows 0 to 9999 across the four digits |
| `tm1637_set_segment_raw(handle, digit_index, mask)` | Writes an 8-bit segment mask to digit 0 to 3 |
| `tm1637_clear(handle)` | Blanks all four digits |
| `tm1637_deinit(handle)` | Frees the handle and mutex and resets the GPIOs |

Return codes: `ESP_OK`, `ESP_ERR_INVALID_ARG` (null handle or a value out of range), `ESP_ERR_NO_MEM` (init only), `ESP_ERR_TIMEOUT` (the module did not acknowledge). Full details are in the doc comments in [`tm1637.h`](components/tm1637/include/tm1637.h).

## How it works

The TM1637 uses a two-wire protocol that looks like I2C but has no device address. The driver bit-bangs start and stop conditions and clocks bytes out with a 5 µs delay between edges (roughly 200 kHz), checking for the module's acknowledge. It writes digits in fixed-address mode so each digit can be updated on its own.

## Requirements

- ESP-IDF, with the `driver` component. Nothing else.
- <!-- ADD: the ESP32 chip(s) you have tested it on -->

## Credits

Written by Joe Gould. Behaviour follows the TM1637 datasheet.
