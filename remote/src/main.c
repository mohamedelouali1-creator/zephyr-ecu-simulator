/*
 * ECU Simulator — appcpu: PLANT (OpenAMP remote)
 *
 * Receives plant_cmd from the ECU on the procpu, runs the engine
 * physics (plant_engine) and replies with plant_telemetry.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/ipm.h>
#include <zephyr/device.h>
#include <zephyr/sys/sys_io.h>
#include <errno.h>
#include <string.h>

#include <openamp/open_amp.h>

#include "amp_common.h"
#include "plant_engine.h"

#define APP_TASK_STACK_SIZE (2048)
K_THREAD_STACK_DEFINE(thread_stack, APP_TASK_STACK_SIZE);
static struct k_thread thread_data;

K_THREAD_STACK_DEFINE(plant_stack, APP_TASK_STACK_SIZE);
static struct k_thread plant_thread_data;

static const struct device *const ipm_handle =
	DEVICE_DT_GET(DT_CHOSEN(zephyr_ipc));

static metal_phys_addr_t shm_physmap[] = { SHM_START_ADDR };

static struct plant_cmd cmd_rx;

static struct virtio_vring_info rvrings[2] = {
	[0] = {
		.info.align = VRING_ALIGNMENT,
	},
	[1] = {
		.info.align = VRING_ALIGNMENT,
	},
};
static struct virtio_device vdev;
static struct rpmsg_virtio_device rvdev;
static struct metal_io_region shm_io_data;
static struct metal_io_region *io = &shm_io_data;
static struct virtqueue *vqueue[2];

static unsigned char ipc_virtio_get_status(struct virtio_device *dev)
{
	return sys_read8(VDEV_STATUS_ADDR);
}

static uint32_t ipc_virtio_get_features(struct virtio_device *dev)
{
	return 1 << VIRTIO_RPMSG_F_NS;
}

static void ipc_virtio_notify(struct virtqueue *vq)
{
	uint32_t dummy_data = 0x00110011; /* Some data must be provided */
	int ret;

	ret = ipm_send(ipm_handle, 0, 0, &dummy_data, sizeof(dummy_data));
	if (ret != 0) {
		printk("[PLANT] DIAG: ipm_send failed: %d\n", ret);
	}
}

struct virtio_dispatch dispatch = {
	.get_status = ipc_virtio_get_status,
	.get_features = ipc_virtio_get_features,
	.notify = ipc_virtio_notify,
};

static K_SEM_DEFINE(data_sem, 0, 1);
static K_SEM_DEFINE(cmd_sem, 0, 1);

static void platform_ipm_callback(const struct device *dev, void *context,
				  uint32_t id, volatile void *data)
{
	k_sem_give(&data_sem);
}

int endpoint_cb(struct rpmsg_endpoint *ept, void *data,
		size_t len, uint32_t src, void *priv)
{
	if (len == sizeof(cmd_rx)) {
		cmd_rx = *((struct plant_cmd *) data);
		k_sem_give(&cmd_sem);
	}

	return RPMSG_SUCCESS;
}

static K_SEM_DEFINE(ept_sem, 0, 1);

struct rpmsg_endpoint my_ept;
struct rpmsg_endpoint *ep = &my_ept;

static void rpmsg_service_unbind(struct rpmsg_endpoint *ept)
{
	(void)ept;
	rpmsg_destroy_ept(ep);
}

static void receive_message(void)
{
	int status = k_sem_take(&data_sem, K_FOREVER);

	if (status == 0) {
		virtqueue_notification(vqueue[1]);
	}
}

static void plant_thread(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	struct plant_telemetry tel;
	struct plant_cmd cmd;

	while (1) {
		/* Attendre une commande du ECU puis répondre */
		k_sem_take(&cmd_sem, K_FOREVER);

		cmd = cmd_rx;
		plant_engine_tick(&cmd, &tel);

		if (rpmsg_send(ep, &tel, sizeof(tel)) < 0) {
			/* Perdu — le ECU renverra la prochaine commande */
		}
	}
}

#define HOST_READY_TIMEOUT_MS	5000
#define HOST_READY_POLL_MS	100

static int wait_host_ready(void)
{
	int elapsed = 0;

	printk("[PLANT] waiting for host DRIVER_OK...\n");
	while (elapsed < HOST_READY_TIMEOUT_MS) {
		if (sys_read8(VDEV_STATUS_ADDR) & VIRTIO_CONFIG_STATUS_DRIVER_OK) {
			printk("[PLANT] host DRIVER_OK seen after %d ms\n", elapsed);
			return 0;
		}
		k_msleep(HOST_READY_POLL_MS);
		elapsed += HOST_READY_POLL_MS;
	}

	return -ETIMEDOUT;
}

void app_task(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	int status = 0;
	struct rpmsg_device *rdev;
	struct metal_init_params metal_params = METAL_INIT_DEFAULTS;

	printk("[PLANT] app_task starting on appcpu\n");

	status = metal_init(&metal_params);
	if (status != 0) {
		printk("[PLANT] metal_init failed: %d\n", status);
		return;
	}

	/* declare shared memory region */
	metal_io_init(io, (void *)SHM_START_ADDR, shm_physmap, SHM_SIZE, -1, 0, NULL);

	/* setup IPM */
	if (!device_is_ready(ipm_handle)) {
		printk("[PLANT] IPM device is not ready\n");
		return;
	}

	ipm_register_callback(ipm_handle, platform_ipm_callback, NULL);

	status = ipm_set_enabled(ipm_handle, 1);
	if (status != 0) {
		printk("[PLANT] ipm_set_enabled failed: %d\n", status);
		return;
	}

	/* setup vdev */
	vqueue[0] = virtqueue_allocate(VRING_SIZE);
	if (vqueue[0] == NULL) {
		printk("[PLANT] virtqueue_allocate vq0 failed\n");
		return;
	}
	vqueue[1] = virtqueue_allocate(VRING_SIZE);
	if (vqueue[1] == NULL) {
		printk("[PLANT] virtqueue_allocate vq1 failed\n");
		return;
	}

	vdev.role = RPMSG_REMOTE;
	vdev.vrings_num = VRING_COUNT;
	vdev.func = &dispatch;
	rvrings[0].io = io;
	rvrings[0].info.vaddr = (void *)VRING_TX_ADDRESS;
	rvrings[0].info.num_descs = VRING_SIZE;
	rvrings[0].info.align = VRING_ALIGNMENT;
	rvrings[0].vq = vqueue[0];

	rvrings[1].io = io;
	rvrings[1].info.vaddr = (void *)VRING_RX_ADDRESS;
	rvrings[1].info.num_descs = VRING_SIZE;
	rvrings[1].info.align = VRING_ALIGNMENT;
	rvrings[1].vq = vqueue[1];

	vdev.vrings_info = &rvrings[0];

	/* setup rvdev */
	printk("[PLANT] about to call rpmsg_init_vdev...\n");
	status = wait_host_ready();
	if (status != 0) {
		printk("[PLANT] host DRIVER_OK not seen after %d ms, aborting\n",
		       HOST_READY_TIMEOUT_MS);
		return;
	}

	status = rpmsg_init_vdev(&rvdev, &vdev, NULL, io, NULL);
	if (status != 0) {
		printk("[PLANT] rpmsg_init_vdev failed: %d\n", status);
		return;
	}

	rdev = rpmsg_virtio_get_rpmsg_device(&rvdev);

	printk("[PLANT] creating NS endpoint '%s'...\n", PLANT_EPT_NAME);
	status = rpmsg_create_ept(ep, rdev, PLANT_EPT_NAME, RPMSG_ADDR_ANY,
			RPMSG_ADDR_ANY, endpoint_cb, rpmsg_service_unbind);
	if (status != 0) {
		printk("[PLANT] rpmsg_create_ept failed: %d\n", status);
		return;
	}
	printk("[PLANT] NS endpoint announced, link up\n");

	/* Annonce le nom-service au ECU puis lance le thread plant */
	k_thread_create(&plant_thread_data, plant_stack,
			K_THREAD_STACK_SIZEOF(plant_stack),
			plant_thread,
			NULL, NULL, NULL, K_PRIO_COOP(7), 0, K_NO_WAIT);

	/* PLANT main loop: attendre les notifications IPM, les traiter */
	while (1) {
		receive_message();
	}
}

int main(void)
{
	k_thread_create(&thread_data, thread_stack, K_THREAD_STACK_SIZEOF(thread_stack),
			app_task,
			NULL, NULL, NULL, K_PRIO_COOP(7), 0, K_NO_WAIT);
	return 0;
}
