//
// GPIO functions for the C# app's P/Invokes (App/Program.cs). The SDK's gpio_set_dir, gpio_put
// and gpio_get are static inline, so C# has nothing to bind to without these. gpio_init is a
// real function, so the app calls it directly.
//

#include "pico/stdlib.h"

uint32_t app_gpio_led_pin(void)
{
    return PICO_DEFAULT_LED_PIN;
}

void app_gpio_set_dir(uint32_t gpio, uint32_t out)
{
    gpio_set_dir(gpio, out != 0);
}

void app_gpio_put(uint32_t gpio, uint32_t value)
{
    gpio_put(gpio, value != 0);
}

uint32_t app_gpio_get(uint32_t gpio)
{
    return gpio_get(gpio);
}
