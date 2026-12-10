/*
 * Copyright (c) 2025, Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/ipc/ipc_service.h>
#include <zephyr/sys/cpu_load.h>
#include <zephyr/sys/atomic.h>

#define BOUND_TIMEOUT_MS 5000

static volatile int32_t ipc_send_error;

/* loop_ms = busy_ms + sleep_ms; load% = 100 * busy_ms / loop_ms */
#define BUSY_WAIT_TIME_US                                                                          \
	((CONFIG_TEST_ACTIVE_SLEEP_LOOP_TIME_MS * CONFIG_TEST_REQUESTED_CPU_LOAD * 1000) / 100)
#define SLEEP_TIME_MS                                                                              \
	((CONFIG_TEST_ACTIVE_SLEEP_LOOP_TIME_MS * (100 - CONFIG_TEST_REQUESTED_CPU_LOAD)) / 100)

const struct device *ipc0_instance = DEVICE_DT_GET(DT_NODELABEL(ipc0));
static struct ipc_ept test_endpoint;

K_SEM_DEFINE(endpoint_bound_sem, 0, 1);
K_SEM_DEFINE(endpoint_unbound_sem, 0, 1);

static void ep_bound_callback(void *priv)
{
	k_sem_give(&endpoint_bound_sem);
}

static void ep_unbound_callback(void *priv)
{
	k_sem_give(&endpoint_unbound_sem);
}

static void ep_recv_callback(const void *data, size_t len, void *priv)
{
	ipc_send_error = ipc_service_send(&test_endpoint, data, len);
}

static void ep_error_callback(const char *message, void *priv)
{
	printk("IPC data error: %s\n", message);
}

static struct ipc_ept_cfg test_ep_cfg = {
	.name = "ep0",
	.cb =
		{
			.bound = ep_bound_callback,
			.unbound = ep_unbound_callback,
			.received = ep_recv_callback,
			.error = ep_error_callback,
		},
};

static void configure_ipc(struct ipc_ept *endpoint)
{
	int ret;

	ret = ipc_service_open_instance(ipc0_instance);
	if ((ret < 0) && (ret != -EALREADY)) {
		printk("IPC instance open failed\n");
	} else {
		printk("Instance opened\n");
	}

	ret = ipc_service_register_endpoint(ipc0_instance, endpoint, &test_ep_cfg);
	if (ret) {
		printk("IPC endpoint register failed\n");
	} else {
		printk("Endpoint registered\n");
	}

	printk("Waiting for binding\n");
	ret = k_sem_take(&endpoint_bound_sem, K_MSEC(BOUND_TIMEOUT_MS));
	if (ret) {
		printk("IPC timeout occurred while waiting for endpoint bound\n");
	} else {
		printk("IPC endpoint bound\n");
	}
}

/*
 * Spin on the cycle counter instead of using k_busy_wait(),
 * which on VPR cores stalls the CPU in hardware
 * and delays interrupt handling.
 */
static void busy_wait_us(uint32_t time_us)
{
	uint32_t start = k_cycle_get_32();
	uint32_t cycles = k_us_to_cyc_ceil32(time_us);

	while ((k_cycle_get_32() - start) < cycles) {
	}
}

int main(void)
{
	int32_t cpu_load;

	printk("Start\n");
	configure_ipc(&test_endpoint);

	(void)cpu_load_get(true);
	while (1) {
		if (k_sem_take(&endpoint_unbound_sem, K_NO_WAIT) == 0) {
			printk("Endpoint unbounded\n");
			printk("Reconnecting\n");
			configure_ipc(&test_endpoint);
		}

		if (ipc_send_error < 0) {
			printk("IPC data send error: %d\n", ipc_send_error);
		}

		busy_wait_us(BUSY_WAIT_TIME_US);
		k_msleep(SLEEP_TIME_MS);

		if (IS_ENABLED(CONFIG_CPU_LOAD)) {
			cpu_load = cpu_load_get(true);
			if (cpu_load > 0) {
				printk("Measured CPU load %d,%d%%\n", cpu_load / 10, cpu_load % 10);
			} else {
				printk("CPU load measurement failed: %d\n", cpu_load);
			}
		}
	}

	return 0;
}
