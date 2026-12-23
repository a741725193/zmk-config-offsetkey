/*
 * Offsetkey right half, nRF52840. Run after ZMK has suspended PWM and
 * TWIM. Never arm GPIO SENSE while the normal GPIOTE IRQ can still run.
 * System OFF wake is a reboot, so the delayed cold-start path also runs
 * after touch wake.
 */
#include <zephyr/irq.h>
#include <zephyr/sys/poweroff.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <hal/nrf_gpio.h>
#include <zmk/activity.h>
#include "../../drivers/input/iqs5xx.h"

#define TP_NODE DT_NODELABEL(tps43)
#define RDY_PIN DT_GPIO_PIN(TP_NODE, rdy_gpios)
#define RESET_PIN DT_GPIO_PIN(TP_NODE, reset_gpios)
#define LDO_EN 27U /* P0.27, PWM0 channel 1, active high ME6231 CE */

BUILD_ASSERT(DT_SAME_NODE(DT_GPIO_CTLR(TP_NODE, rdy_gpios), DT_NODELABEL(gpio0)));
BUILD_ASSERT(DT_SAME_NODE(DT_GPIO_CTLR(TP_NODE, reset_gpios), DT_NODELABEL(gpio0)));
BUILD_ASSERT(DT_GPIO_FLAGS(TP_NODE, rdy_gpios) == GPIO_ACTIVE_HIGH);

FUNC_NORETURN void __real_sys_poweroff(void);
FUNC_NORETURN void __wrap_sys_poweroff(void);

FUNC_NORETURN void __wrap_sys_poweroff(void)
{
	const struct device *dev = DEVICE_DT_GET(TP_NODE);
	const struct iqs5xx_data *data = dev->data;

	(void)irq_lock();
	if (zmk_activity_get_state() == ZMK_ACTIVITY_SLEEP && data->wake_ready) {
		/* The sleep pinctrl state has already parked CE high. Verify
		 * RDY is idle before arming, so a stuck pin cannot reboot us
		 * repeatedly. Keep the matrix wake sources intact. */
		nrf_gpio_cfg_input(RDY_PIN, NRF_GPIO_PIN_NOPULL);
		if (!nrf_gpio_pin_read(RDY_PIN)) {
			nrf_gpio_cfg_sense_input(RDY_PIN, NRF_GPIO_PIN_NOPULL,
						 NRF_GPIO_PIN_SENSE_HIGH);
			__real_sys_poweroff();
		}
	}

	/* Explicit soft-off or unusable trackpad: avoid backfeeding NRST,
	 * disconnect RDY and drive CE low even without an external pull-down. */
	nrf_gpio_cfg_default(RDY_PIN);
	nrf_gpio_cfg_default(RESET_PIN);
	nrf_gpio_pin_clear(LDO_EN);
	nrf_gpio_cfg_output(LDO_EN);
	__real_sys_poweroff();
}
