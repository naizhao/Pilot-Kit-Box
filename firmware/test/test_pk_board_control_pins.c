/* V5 boot leaves USB mux and RP_RUN to the board's external resistors.
 * cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -DPK_BOARD_GPIO_HOST_TEST \
 *    -DCONFIG_PK_BOARD_PROFILE_V5=1 -I firmware/test/host_stubs -I firmware/main \
 *    -o /tmp/test_pk_board_control_pins firmware/test/test_pk_board_control_pins.c -lm
 */
#include <assert.h>
#include <stdbool.h>
#include <setjmp.h>
#include "driver/gpio.h"

static int config_calls;
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
static gpio_config_t last_config;
static esp_err_t config_result;
static jmp_buf error_path;
static bool expect_error;

static esp_err_t capture_config(const gpio_config_t *cfg)
{
    last_config = *cfg;
    ++config_calls;
    return config_result;
}

#undef ESP_ERROR_CHECK
#define ESP_ERROR_CHECK(expr) do { \
    esp_err_t result_ = (expr); \
    if (result_ != ESP_OK) { assert(expect_error); longjmp(error_path, 1); } \
} while (0)
#define gpio_config capture_config
#else
#define gpio_config(...) (assert(!"V3/V4 must not configure control pins"), ESP_FAIL)
#endif
#define gpio_set_level(...) (assert(!"boot must not drive control pins"), ESP_FAIL)
#include "../main/pk_board.c"
#undef gpio_config
#undef gpio_set_level

int main(void)
{
    pk_board_init_control_pins();
#if defined(CONFIG_PK_BOARD_PROFILE_V5)
    assert(config_calls == 1);
    assert(last_config.pin_bit_mask == ((1ULL << 47) | (1ULL << 48)));
    assert(last_config.mode == GPIO_MODE_INPUT);
    assert(last_config.pull_up_en == GPIO_PULLUP_DISABLE);
    assert(last_config.pull_down_en == GPIO_PULLDOWN_DISABLE);
    assert(last_config.intr_type == GPIO_INTR_DISABLE);
    config_result = ESP_FAIL;
    expect_error = true;
    if (setjmp(error_path) == 0) {
        pk_board_init_control_pins();
        assert(!"GPIO configuration failure must be checked");
    }
    assert(config_calls == 2);
#else
    assert(config_calls == 0);
#endif
    return 0;
}
