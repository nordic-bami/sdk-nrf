/*
 * Copyright (c) 2026, Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/ztest.h>
#include <zephyr/sys/cpu_load.h>
#include <zephyr/random/random.h>
#include <zephyr/drivers/counter.h>
#include <zephyr/ipc/ipc_service.h>

#if defined(CONFIG_SOC_NRF5340_CPUAPP)
#include <nrf53_cpunet_mgmt.h>
#endif

#define IPC_TIMEOUT_MS		       5000
#define TEST_TIMER_COUNT_TIME_LIMIT_MS 500
#define NUMBER_OF_IPC_MESSAGES_TO_TEST 5000
#define DEAD_TIME_MS		       100

const struct device *const ipc0_instance = DEVICE_DT_GET(DT_NODELABEL(ipc0));
const struct device *const tst_timer_dev = DEVICE_DT_GET(DT_ALIAS(tst_timer));

K_SEM_DEFINE(endpoint_bound_sem, 0, 1);
K_SEM_DEFINE(recv_data_ready_sem, 0, 1);

static uint8_t *rx_data;

struct ipc_performance_fixture {
	struct ipc_ept tst_endpoint;
};

void configure_test_timer(const struct device *timer_dev, uint32_t count_time_ms)
{
	struct counter_alarm_cfg counter_cfg;

	counter_cfg.flags = 0;
	counter_cfg.ticks = counter_us_to_ticks(timer_dev, (uint64_t)count_time_ms * 1000);
	counter_cfg.user_data = &counter_cfg;
}

static void ep_bound_callback(void *priv)
{
	k_sem_give(&endpoint_bound_sem);
}

static void ep_unbound_callback(void *priv)
{
	TC_PRINT("IPC endpoint unbounded\n");
}

static void ep_recv_callback(const void *data, size_t len, void *priv)
{
	memcpy(rx_data, data, len);
	k_sem_give(&recv_data_ready_sem);
}

static void ep_error_callback(const char *message, void *priv)
{
	TC_PRINT("IPC data error: %s\n", message);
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
	zassert_false((ret < 0) && (ret != -EALREADY), "IPC instance open failed\n");
	TC_PRINT("Instance opened\n");

	ret = ipc_service_register_endpoint(ipc0_instance, endpoint, &test_ep_cfg);
	zassert_ok(ret, "IPC endpoint register failed\n");
	TC_PRINT("Endpoint registered\n");

	TC_PRINT("Waiting for binding\n");
	ret = k_sem_take(&endpoint_bound_sem, K_MSEC(IPC_TIMEOUT_MS));
	TC_PRINT("ret = %d\n", ret);
	zassert_ok(ret, "IPC timeout occurred while waiting for endpoint bound\n");
	TC_PRINT("Binding done\n");

	k_msleep(10);
}

static void unconfigure_ipc(struct ipc_ept *endpoint)
{

	int ret;

	ret = ipc_service_deregister_endpoint(endpoint);
	if (ret) {
		TC_PRINT("Failed to deregister IPC endpoint: %d\n", ret);
	} else {
		TC_PRINT("IPC endpoint deregistered\n");
	}

	ret = ipc_service_close_instance(ipc0_instance);
	if (ret) {
		TC_PRINT("Failed to close IPC instance: %d\n", ret);
	} else {
		TC_PRINT("IPC instance closed\n");
	}
}

static void calculate_and_show_ipc_throughput(uint32_t measured_time_us, size_t bytes_sent)
{
	uint64_t throughput_milli_bps;

	if (measured_time_us == 0U) {
		TC_PRINT("IPC throughput [B/s]: invalid (measured time is 0)\n");
		return;
	}

	/*
	 * x2 - due to full duplex loop (send then recv the same size)
	 * B/s = total_bytes * 1000000 / measured_time_us
	 * Scale by 1000 for three fractional digits (fixed point, milli-B/s).
	 */
	throughput_milli_bps = (uint64_t)(2 * bytes_sent * 1000000000ULL) / measured_time_us;

	TC_PRINT("IPC %u bytes transceived over %u us\n", bytes_sent * 2, measured_time_us);
	TC_PRINT("IPC full duplex throughput [B/s]: %llu.%03llu\n", throughput_milli_bps / 1000ULL,
		 throughput_milli_bps % 1000ULL);
}

static void benchmark_ipc_transmission(struct ipc_performance_fixture *fixture, size_t message_size)
{
	int ret;
	int32_t cpu_load;
	uint32_t tst_timer_value;
	uint32_t bytes_sent = 0;
	uint32_t measured_time_us = 0;
	uint8_t *test_data = (uint8_t *)k_malloc(message_size);

	rx_data = (uint8_t *)k_malloc(message_size);

	TC_PRINT("*********************************************\n");
	TC_PRINT("IPC message size [B]: %u\n", message_size);
	TC_PRINT("Number of IPC messages: %u\n", NUMBER_OF_IPC_MESSAGES_TO_TEST);

	zassert_not_null(test_data, "Failed to allocate TX buffer\n");
	zassert_not_null(rx_data, "Failed to allocate RX buffer\n");

	(void)cpu_load_get(true);
	counter_reset(tst_timer_dev);
	counter_start(tst_timer_dev);

	for (uint32_t i = 0; i < NUMBER_OF_IPC_MESSAGES_TO_TEST; i++) {
		memset(test_data, sys_rand8_get(), message_size);
		memset(rx_data, 0xFF, message_size);

		ret = ipc_service_send(&fixture->tst_endpoint, test_data, message_size);
		if (ret > 0) {
			bytes_sent += ret;
			zassert_ok(k_sem_take(&recv_data_ready_sem, K_MSEC(IPC_TIMEOUT_MS)));
		} else if (ret == -EBUSY) {
			/* Skip this round */
			TC_PRINT("BUSY, round skipped\n");
			continue;
		} else {
			zassert_ok(ret, "Failed to send message over IPC: %d\n", ret);
		}

		zassert_mem_equal(test_data, rx_data, message_size, "TX data != RX data\n");
	}

	counter_get_value(tst_timer_dev, &tst_timer_value);
	counter_stop(tst_timer_dev);

	measured_time_us = counter_ticks_to_us(tst_timer_dev, tst_timer_value);
	cpu_load = cpu_load_get(true);

	TC_PRINT("Measured average IPC round-trip (ping-pong) delay [us]: %u\n",
		 measured_time_us / NUMBER_OF_IPC_MESSAGES_TO_TEST);
	calculate_and_show_ipc_throughput(measured_time_us, bytes_sent);

	if (cpu_load > 0) {
		TC_PRINT("Measured CPU load %d,%d%%\n", cpu_load / 10, cpu_load % 10);
	} else {
		TC_PRINT("CPU load measurement failed: %d\n", cpu_load);
	}

	TC_PRINT("*********************************************\n");

	k_free(test_data);
	k_free(rx_data);
	k_msleep(DEAD_TIME_MS);
}

void *test_setup(void)
{
	static struct ipc_performance_fixture fixture;

	TC_PRINT("Start\n");
	k_msleep(DEAD_TIME_MS);

	configure_test_timer(tst_timer_dev, TEST_TIMER_COUNT_TIME_LIMIT_MS);
	configure_ipc(&fixture.tst_endpoint);

	return &fixture;
}

ZTEST_F(ipc_performance, test_ipc_reconnection_time)
{
	uint32_t tst_timer_value;
	uint32_t measured_time_us = 0;

	if (!DT_NODE_HAS_COMPAT(DT_NODELABEL(ipc0), zephyr_ipc_icmsg)) {
		ztest_test_skip();
	}

	TC_PRINT("*********************************************\n");
	TC_PRINT("Test IPC reconnect time\n");

	counter_reset(tst_timer_dev);
	counter_start(tst_timer_dev);
	unconfigure_ipc(&fixture->tst_endpoint);
	configure_ipc(&fixture->tst_endpoint);
	counter_get_value(tst_timer_dev, &tst_timer_value);
	counter_stop(tst_timer_dev);

	measured_time_us = counter_ticks_to_us(tst_timer_dev, tst_timer_value);

	TC_PRINT("IPC reconnect time [us]: %u\n", measured_time_us);
	TC_PRINT("*********************************************\n");
}

ZTEST_F(ipc_performance, test_ipc_throughput_and_delay)
{
	benchmark_ipc_transmission(fixture, 1);
	benchmark_ipc_transmission(fixture, 8);
	benchmark_ipc_transmission(fixture, 32);
	benchmark_ipc_transmission(fixture, 64);
	benchmark_ipc_transmission(fixture, 128);
}

ZTEST_SUITE(ipc_performance, NULL, test_setup, NULL, NULL, NULL);