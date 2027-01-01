#pragma once

// Minimal libgpiod 1.x surface for gpio_lock_test only. No hardware access.
extern "C" {
struct gpiod_chip;
struct gpiod_line;
gpiod_chip* gpiod_chip_open_by_name(const char*);
void gpiod_chip_close(gpiod_chip*);
gpiod_line* gpiod_chip_get_line(gpiod_chip*, unsigned);
int gpiod_line_request_output(gpiod_line*, const char*, int);
void gpiod_line_release(gpiod_line*);
int gpiod_line_set_value(gpiod_line*, int);
}
