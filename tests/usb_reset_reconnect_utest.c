/*  usb_reset_reconnect_utest.c - unit tests for opt-in usb_reset_on_reconnect
 *  recovery in usb-common.c and libusb1.c against a simulated libusb-1.0 layer.
 *
 *  Copyright (C)
 *	2026		Artifaxx
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#ifndef WIN32
# include <sys/wait.h>
#endif

#include "common.h"
#include "main.h"
#include "state.h"

#define DRIVER_NAME	"USB reset reconnect unit test"
#define DRIVER_VERSION	"0.01"

upsdrv_info_t upsdrv_info = {
	DRIVER_NAME,
	DRIVER_VERSION,
	"Artifaxx",
	DRV_EXPERIMENTAL,
	{ NULL }
};

void upsdrv_cleanup(void) {}
void upsdrv_shutdown(void) {}
void upsdrv_initups(void) {}
void upsdrv_initinfo(void) {}
void upsdrv_makevartable(void) {}
void upsdrv_tweak_prognames(void) {}
void upsdrv_updateinfo(void) {}
void upsdrv_help(void) {}

static int	sim_state_get_timestamp(st_tree_timespec_t *now);
static unsigned int	sim_sleep(unsigned int seconds);

#undef sleep
#define state_get_timestamp	sim_state_get_timestamp
#define sleep	sim_sleep

#define libusb_init	sim_libusb_init
#define libusb_exit	sim_libusb_exit
#define libusb_get_device_list	sim_libusb_get_device_list
#define libusb_free_device_list	sim_libusb_free_device_list
#define libusb_get_device_descriptor	sim_libusb_get_device_descriptor
#define libusb_get_bus_number	sim_libusb_get_bus_number
#define libusb_get_device_address	sim_libusb_get_device_address
#define libusb_get_port_number	sim_libusb_get_port_number
#define libusb_get_port_numbers	sim_libusb_get_port_numbers
#define libusb_open	sim_libusb_open
#define libusb_close	sim_libusb_close
#define libusb_get_config_descriptor	sim_libusb_get_config_descriptor
#define libusb_free_config_descriptor	sim_libusb_free_config_descriptor
#define libusb_kernel_driver_active	sim_libusb_kernel_driver_active
#define libusb_set_auto_detach_kernel_driver	sim_libusb_set_auto_detach_kernel_driver
#define libusb_detach_kernel_driver	sim_libusb_detach_kernel_driver
#define libusb_detach_kernel_driver_np	sim_libusb_detach_kernel_driver_np
#define libusb_set_configuration	sim_libusb_set_configuration
#define libusb_claim_interface	sim_libusb_claim_interface
#define libusb_set_interface_alt_setting	sim_libusb_set_interface_alt_setting
#define libusb_control_transfer	sim_libusb_control_transfer
#define libusb_reset_device	sim_libusb_reset_device

#include "usb-common.c"
#include "libusb1.c"

#undef sleep
#undef state_get_timestamp

#define SIM_MAX_DEVS	4
#define SIM_MAX_HANDLES	16

typedef struct {
	int		present;
	uint16_t	vid, pid;
	uint8_t		bus, addr;
	uint8_t		port_path[4];
	int		port_path_len;
	const char	*vendor, *product, *serial;
	int		stalled, vendor_err, serial_err;
	int		claim_err, detach_err, reset_ret;
	int		reset_count, reenumerate_addr_on_reset;
} sim_dev_t;

typedef struct {
	int	in_use;
	int	dev_idx;
} sim_handle_t;

static long	sim_clock_sec = 1000;
static int	sim_clock_fail = 0;
static unsigned int	sim_sleep_total = 0;
static int	sim_sleep_set_exit_flag = 0;
static sim_dev_t	sim_devs[SIM_MAX_DEVS];
static int	sim_dev_count = 0;
static sim_handle_t	sim_handles[SIM_MAX_HANDLES];
static struct libusb_config_descriptor	sim_conf;
static struct libusb_interface	sim_iface;
static struct libusb_interface_descriptor	sim_alt;
static int	sim_ctx_storage;
static int	sim_open_total = 0, sim_close_total = 0, sim_double_closes = 0;
static int	sim_conf_allocs = 0, sim_conf_frees = 0;
static int	sim_devlist_allocs = 0, sim_devlist_frees = 0;
static int	sim_total_resets = 0, sim_detach_calls = 0;
static int	sim_exit_0_on_reset = 0, sim_devlist_err = 0;
static USBDeviceMatcher_t	*sim_callback_matcher = NULL;

static void sim_reset_world(void)
{
	memset(sim_devs, 0, sizeof(sim_devs));
	memset(sim_handles, 0, sizeof(sim_handles));
	memset(&sim_conf, 0, sizeof(sim_conf));
	memset(&sim_iface, 0, sizeof(sim_iface));
	memset(&sim_alt, 0, sizeof(sim_alt));
	sim_iface.altsetting = &sim_alt;
	sim_iface.num_altsetting = 1;
	sim_conf.interface = &sim_iface;
	sim_conf.bNumInterfaces = 1;

	sim_dev_count = 0;
	sim_clock_sec = 1000;
	sim_clock_fail = 0;
	sim_sleep_total = 0;
	sim_sleep_set_exit_flag = 0;
	sim_open_total = sim_close_total = sim_double_closes = 0;
	sim_conf_allocs = sim_conf_frees = 0;
	sim_devlist_allocs = sim_devlist_frees = 0;
	sim_total_resets = sim_detach_calls = 0;
	sim_exit_0_on_reset = sim_devlist_err = 0;
	sim_callback_matcher = NULL;

	exit_flag = 0;
	usb_reset_on_reconnect = 0;
	usb_reset_cooldown_sec = USB_RESET_COOLDOWN_SEC_DEFAULT;
	usb_reset_have_last_time = 0;
	usb_reset_timestamp_pending = 0;
	usb_reset_pending_settle = 0;
	usb_reconnect_reset_context = 0;
	memset(&usb_reset_last_time, 0, sizeof(usb_reset_last_time));
	memset(&established_dev, 0, sizeof(established_dev));
	nut_libusb_subdriver_defaults(&usb_subdriver);
}

static void sim_add_psi5(int idx, uint8_t bus, uint8_t addr, uint8_t port, const char *serial)
{
	sim_dev_t	*d = &sim_devs[idx];

	memset(d, 0, sizeof(*d));
	d->present = 1;
	d->vid = 0x10af;
	d->pid = 0x0002;
	d->bus = bus;
	d->addr = addr;
	d->port_path[0] = 1;
	d->port_path[1] = port;
	d->port_path_len = (port > 0) ? 2 : 0;
	d->vendor = "Vertiv Co.";
	d->product = "Liebert PSI5";
	d->serial = serial;
	d->reset_ret = LIBUSB_SUCCESS;
	if (idx + 1 > sim_dev_count) {
		sim_dev_count = idx + 1;
	}
}

static void sim_free_curdevice(USBDevice_t *hd)
{
	free(hd->Vendor);
	free(hd->Product);
	free(hd->Serial);
	free(hd->Bus);
	free(hd->Device);
#if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
	free(hd->BusPort);
#endif
	memset(hd, 0, sizeof(*hd));
}

static int sim_dev_index(libusb_device *dev)
{
	uintptr_t	v = (uintptr_t)dev;

	if (v < 1 || v > (uintptr_t)sim_dev_count) {
		fprintf(stderr, "FAIL: invalid sim libusb_device %p\n", (void *)dev);
		exit(EXIT_FAILURE);
	}
	return (int)(v - 1);
}

static int sim_handle_index(libusb_device_handle *h)
{
	sim_handle_t	*sh = (sim_handle_t *)(void *)h;

	if (sh < &sim_handles[0] || sh >= &sim_handles[SIM_MAX_HANDLES]) {
		fprintf(stderr, "FAIL: invalid sim libusb_device_handle %p\n", (void *)h);
		exit(EXIT_FAILURE);
	}
	return (int)(sh - &sim_handles[0]);
}

static int sim_state_get_timestamp(st_tree_timespec_t *now)
{
	if (sim_clock_fail || !now) {
		return -1;
	}
#if defined(HAVE_CLOCK_GETTIME) && defined(HAVE_CLOCK_MONOTONIC) && HAVE_CLOCK_GETTIME && HAVE_CLOCK_MONOTONIC
	now->tv_sec = (time_t)sim_clock_sec;
	now->tv_nsec = 0;
#else
	now->tv_sec = (time_t)sim_clock_sec;
	now->tv_usec = 0;
#endif
	return 0;
}

static unsigned int sim_sleep(unsigned int seconds)
{
	sim_sleep_total += seconds;
	sim_clock_sec += (long)seconds;
	if (sim_sleep_set_exit_flag) {
		exit_flag = 15;
	}
	return 0;
}

int LIBUSB_CALL sim_libusb_init(libusb_context **ctx)
{
	if (ctx) {
		*ctx = (libusb_context *)(void *)&sim_ctx_storage;
	}
	return LIBUSB_SUCCESS;
}

void LIBUSB_CALL sim_libusb_exit(libusb_context *ctx) { NUT_UNUSED_VARIABLE(ctx); }

ssize_t LIBUSB_CALL sim_libusb_get_device_list(libusb_context *ctx, libusb_device ***list)
{
	libusb_device	**arr;
	ssize_t	n = 0;
	int	i;

	NUT_UNUSED_VARIABLE(ctx);
	if (sim_devlist_err < 0) {
		return sim_devlist_err;
	}
	arr = (libusb_device **)calloc((size_t)(SIM_MAX_DEVS + 1), sizeof(libusb_device *));
	if (!arr) {
		return LIBUSB_ERROR_NO_MEM;
	}
	for (i = 0; i < sim_dev_count; i++) {
		if (sim_devs[i].present) {
			arr[n++] = (libusb_device *)(uintptr_t)(i + 1);
		}
	}
	*list = arr;
	sim_devlist_allocs++;
	return n;
}

void LIBUSB_CALL sim_libusb_free_device_list(libusb_device **list, int unref_devices)
{
	NUT_UNUSED_VARIABLE(unref_devices);
	if (list) {
		free(list);
		sim_devlist_frees++;
	}
}

int LIBUSB_CALL sim_libusb_get_device_descriptor(
	libusb_device *dev, struct libusb_device_descriptor *desc)
{
	sim_dev_t	*d = &sim_devs[sim_dev_index(dev)];

	memset(desc, 0, sizeof(*desc));
	desc->bLength = sizeof(*desc);
	desc->bDescriptorType = LIBUSB_DT_DEVICE;
	desc->idVendor = d->vid;
	desc->idProduct = d->pid;
	desc->bcdDevice = 0x0100;
	desc->iManufacturer = d->vendor ? 1 : 0;
	desc->iProduct = d->product ? 2 : 0;
	desc->iSerialNumber = d->serial ? 3 : 0;
	desc->bNumConfigurations = 1;
	return LIBUSB_SUCCESS;
}

uint8_t LIBUSB_CALL sim_libusb_get_bus_number(libusb_device *dev)
{
	return sim_devs[sim_dev_index(dev)].bus;
}

uint8_t LIBUSB_CALL sim_libusb_get_device_address(libusb_device *dev)
{
	return sim_devs[sim_dev_index(dev)].addr;
}

#if (defined HAVE_LIBUSB_GET_PORT_NUMBER) && HAVE_LIBUSB_GET_PORT_NUMBER
uint8_t LIBUSB_CALL sim_libusb_get_port_number(libusb_device *dev)
{
	sim_dev_t	*d = &sim_devs[sim_dev_index(dev)];

	return d->port_path_len > 0 ? d->port_path[d->port_path_len - 1] : 0;
}
#endif

#if (defined HAVE_LIBUSB_GET_PORT_NUMBERS) && HAVE_LIBUSB_GET_PORT_NUMBERS
int LIBUSB_CALL sim_libusb_get_port_numbers(
	libusb_device *dev, uint8_t *port_numbers, int port_numbers_len)
{
	sim_dev_t	*d = &sim_devs[sim_dev_index(dev)];

	if (d->port_path_len <= 0) {
		return 0;
	}
	if (d->port_path_len > port_numbers_len) {
		return LIBUSB_ERROR_OVERFLOW;
	}
	memcpy(port_numbers, d->port_path, (size_t)d->port_path_len);
	return d->port_path_len;
}
#endif

int LIBUSB_CALL sim_libusb_open(libusb_device *dev, libusb_device_handle **dev_handle)
{
	int	idx = sim_dev_index(dev);
	int	i;

	for (i = 0; i < SIM_MAX_HANDLES; i++) {
		if (!sim_handles[i].in_use) {
			sim_handles[i].in_use = 1;
			sim_handles[i].dev_idx = idx;
			sim_open_total++;
			*dev_handle = (libusb_device_handle *)(void *)&sim_handles[i];
			return LIBUSB_SUCCESS;
		}
	}
	return LIBUSB_ERROR_NO_MEM;
}

void LIBUSB_CALL sim_libusb_close(libusb_device_handle *dev_handle)
{
	int	hi;

	if (!dev_handle) {
		return;
	}
	hi = sim_handle_index(dev_handle);
	if (!sim_handles[hi].in_use) {
		sim_double_closes++;
		return;
	}
	sim_handles[hi].in_use = 0;
	sim_close_total++;
}

int LIBUSB_CALL sim_libusb_get_config_descriptor(
	libusb_device *dev, uint8_t config_index,
	struct libusb_config_descriptor **config)
{
	NUT_UNUSED_VARIABLE(dev);
	NUT_UNUSED_VARIABLE(config_index);
	*config = &sim_conf;
	sim_conf_allocs++;
	return LIBUSB_SUCCESS;
}

void LIBUSB_CALL sim_libusb_free_config_descriptor(struct libusb_config_descriptor *config)
{
	NUT_UNUSED_VARIABLE(config);
	sim_conf_frees++;
}

int LIBUSB_CALL sim_libusb_kernel_driver_active(libusb_device_handle *h, int iface)
{
	NUT_UNUSED_VARIABLE(h);
	NUT_UNUSED_VARIABLE(iface);
	return 0;
}

#ifdef HAVE_LIBUSB_SET_AUTO_DETACH_KERNEL_DRIVER
int LIBUSB_CALL sim_libusb_set_auto_detach_kernel_driver(libusb_device_handle *h, int enable)
{
	NUT_UNUSED_VARIABLE(h);
	NUT_UNUSED_VARIABLE(enable);
	return LIBUSB_SUCCESS;
}
#endif

int LIBUSB_CALL sim_libusb_detach_kernel_driver(libusb_device_handle *h, int iface)
{
	int	hi = sim_handle_index(h);

	NUT_UNUSED_VARIABLE(iface);
	sim_detach_calls++;
	return sim_devs[sim_handles[hi].dev_idx].detach_err;
}

#ifdef HAVE_LIBUSB_DETACH_KERNEL_DRIVER_NP
int LIBUSB_CALL sim_libusb_detach_kernel_driver_np(libusb_device_handle *h, int iface)
{
	return sim_libusb_detach_kernel_driver(h, iface);
}
#endif

int LIBUSB_CALL sim_libusb_set_configuration(libusb_device_handle *h, int cfg)
{
	NUT_UNUSED_VARIABLE(h);
	NUT_UNUSED_VARIABLE(cfg);
	return LIBUSB_SUCCESS;
}

int LIBUSB_CALL sim_libusb_claim_interface(libusb_device_handle *h, int iface)
{
	int	hi = sim_handle_index(h);

	NUT_UNUSED_VARIABLE(iface);
	return sim_devs[sim_handles[hi].dev_idx].claim_err;
}

int LIBUSB_CALL sim_libusb_set_interface_alt_setting(libusb_device_handle *h, int iface, int alt)
{
	NUT_UNUSED_VARIABLE(h);
	NUT_UNUSED_VARIABLE(iface);
	NUT_UNUSED_VARIABLE(alt);
	return LIBUSB_SUCCESS;
}

static int sim_encode_utf16(const char *s, unsigned char *data, uint16_t wLength)
{
	size_t	len = strlen(s);
	size_t	total = 2 + len * 2;
	size_t	i;

	if (total > (size_t)wLength) {
		total = (size_t)wLength;
	}
	data[0] = (unsigned char)total;
	data[1] = LIBUSB_DT_STRING;
	for (i = 0; i < len && (2 + i * 2 + 1) < total; i++) {
		data[2 + i * 2] = (unsigned char)s[i];
		data[2 + i * 2 + 1] = 0;
	}
	return (int)total;
}

int LIBUSB_CALL sim_libusb_control_transfer(
	libusb_device_handle *h,
	uint8_t bmRequestType, uint8_t bRequest,
	uint16_t wValue, uint16_t wIndex,
	unsigned char *data, uint16_t wLength, unsigned int timeout)
{
	sim_dev_t	*d = &sim_devs[sim_handles[sim_handle_index(h)].dev_idx];
	uint8_t	dtype = (uint8_t)(wValue >> 8);
	uint8_t	idx = (uint8_t)(wValue & 0xFF);

	NUT_UNUSED_VARIABLE(bmRequestType);
	NUT_UNUSED_VARIABLE(wIndex);
	NUT_UNUSED_VARIABLE(timeout);

	if (d->stalled) {
		return LIBUSB_ERROR_IO;
	}
	if (bRequest != LIBUSB_REQUEST_GET_DESCRIPTOR) {
		return LIBUSB_ERROR_NOT_SUPPORTED;
	}
	if (dtype == LIBUSB_DT_HID && wLength >= 9) {
		memset(data, 0, 9);
		data[0] = 9;
		data[1] = LIBUSB_DT_HID;
		data[7] = 16;
		return 9;
	}
	if (dtype == LIBUSB_DT_REPORT && wLength >= 16) {
		memset(data, 0, 16);
		return 16;
	}
	if (dtype == LIBUSB_DT_STRING) {
		if (idx == 0 && wLength >= 4) {
			data[0] = 4;
			data[1] = LIBUSB_DT_STRING;
			data[2] = 0x09;
			data[3] = 0x04;
			return 4;
		}
		if (idx == 1 && d->vendor_err < 0) {
			return d->vendor_err;
		}
		if (idx == 3 && d->serial_err < 0) {
			return d->serial_err;
		}
		if (idx == 1 && d->vendor) {
			return sim_encode_utf16(d->vendor, data, wLength);
		}
		if (idx == 2 && d->product) {
			return sim_encode_utf16(d->product, data, wLength);
		}
		if (idx == 3 && d->serial) {
			return sim_encode_utf16(d->serial, data, wLength);
		}
		return LIBUSB_ERROR_PIPE;
	}
	return LIBUSB_ERROR_NOT_SUPPORTED;
}

int LIBUSB_CALL sim_libusb_reset_device(libusb_device_handle *h)
{
	sim_dev_t	*d = &sim_devs[sim_handles[sim_handle_index(h)].dev_idx];

	sim_total_resets++;
	d->reset_count++;
	if (sim_exit_0_on_reset) {
		_exit(0);
	}
	if (d->reset_ret == LIBUSB_SUCCESS || d->reset_ret == LIBUSB_ERROR_NOT_FOUND) {
		d->stalled = 0;
		if (d->reenumerate_addr_on_reset) {
			d->addr = (uint8_t)(d->addr + 1);
		}
	}
	return d->reset_ret;
}

static int sim_mutating_callback(
	libusb_device_handle *udev, USBDevice_t *hd,
	usb_ctrl_charbuf rdbuf, usb_ctrl_charbufsize rdlen)
{
	NUT_UNUSED_VARIABLE(udev);
	NUT_UNUSED_VARIABLE(rdbuf);
	NUT_UNUSED_VARIABLE(rdlen);
	if (USBNewExactMatcher(&sim_callback_matcher, hd) != 0) {
		return -1;
	}
	free(hd->Product);
	hd->Product = strdup("Formatted Model");
	free(hd->Serial);
	hd->Serial = strdup("HID-SER");
	return 1;
}

#define CHECK(cond, msg) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__); \
		return 1; \
	} \
} while (0)

#define CHECK_HYGIENE() do { \
	CHECK(sim_double_closes == 0, "no double closes"); \
	CHECK(sim_open_total == sim_close_total, "open/close balanced"); \
	CHECK(sim_conf_allocs == sim_conf_frees, "conf_desc balanced"); \
	CHECK(sim_devlist_allocs == sim_devlist_frees, "devlist balanced"); \
} while (0)

static int expect_fatal_child(void (*fn)(void))
{
#ifndef WIN32
	pid_t	pid;
	int	status = 0;

	fflush(stdout);
	fflush(stderr);
	pid = fork();
	if (pid < 0) {
		return 0;
	}
	if (pid == 0) {
		if (freopen("/dev/null", "w", stderr) == NULL) {
			perror("freopen");
		}
		if (freopen("/dev/null", "w", stdout) == NULL) {
			perror("freopen");
		}
		fn();
		_exit(0);
	}
	if (waitpid(pid, &status, 0) != pid) {
		return 0;
	}
	return (WIFEXITED(status) && WEXITSTATUS(status) != 0) ? 1 : 0;
#else
	NUT_UNUSED_VARIABLE(fn);
	fprintf(stderr, "SKIP: fatal child assertion not supported on WIN32\n");
	return 1;
#endif
}

static void child_invalid_alpha(void) { nut_usb_set_reset_cooldown_sec("abc"); }
static void child_invalid_neg(void) { nut_usb_set_reset_cooldown_sec("-5"); }

static void child_busy_claim_fatal(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	memset(&cur, 0, sizeof(cur));
	sim_reset_world();
	sim_add_psi5(0, 1, 5, 1, "SER1");
	nut_usb_set_reset_on_reconnect(1);
	if (nut_libusb_open(&h, &cur, NULL, NULL) <= 0) {
		return;
	}
	USBNewExactMatcher(&m, &cur);
	nut_libusb_close(h);
	h = NULL;
	sim_devs[0].claim_err = LIBUSB_ERROR_BUSY;
	sim_exit_0_on_reset = 1;
	nut_usb_set_reconnect_reset_context(1);
	nut_libusb_open(&h, &cur, m, NULL);
}

static int sim_open_established_psi5(
	libusb_device_handle **hp,
	USBDevice_t *cur,
	USBDeviceMatcher_t **mp,
	const char *serial)
{
	sim_reset_world();
	memset(cur, 0, sizeof(*cur));
	sim_add_psi5(0, 1, 5, 1, serial);
	nut_usb_set_reset_on_reconnect(1);
	CHECK(nut_libusb_open(hp, cur, NULL, NULL) == 1, "initial open OK");
	CHECK(USBNewExactMatcher(mp, cur) == 0, "exact matcher OK");
	return 0;
}

static int test_basic_disabled_and_reenumerate(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	sim_reset_world();
	memset(&cur, 0, sizeof(cur));
	sim_add_psi5(0, 1, 5, 1, "SER1");
	sim_devs[0].reenumerate_addr_on_reset = 1;
	CHECK(nut_libusb_open(&h, &cur, NULL, NULL) == 1, "initial open OK");
	CHECK(USBNewExactMatcher(&m, &cur) == 0, "exact matcher OK");
	CHECK(nut_usb_try_reset_and_close(&h) == 0 && h != NULL,
		"disabled skips without closing");

	nut_usb_set_reset_on_reconnect(1);
	sim_devs[0].stalled = 1;
	sim_devs[0].reset_ret = LIBUSB_ERROR_NOT_FOUND;
	CHECK(nut_usb_try_reset_and_close(&h) == 1 && h == NULL,
		"NOT_FOUND resets and closes");
	CHECK(!nut_usb_reset_cooldown_ready(), "NOT_FOUND starts cooldown");
	CHECK(nut_usb_take_reset_pending_settle() == 1, "reset marks pending settle");
	CHECK(sim_devs[0].addr == 6, "address changed");
	CHECK(nut_libusb_open(&h, &cur, m, NULL) == 1, "reopen after addr change OK");

	nut_libusb_close(h);
	USBFreeExactMatcher(m);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_second_stall_cooldown_no_probe_and_recover(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	if (sim_open_established_psi5(&h, &cur, &m, "SER1") != 0) {
		return 1;
	}

	sim_devs[0].stalled = 1;
	CHECK(nut_usb_try_reset_and_close(&h) == 1 && h == NULL, "first reset OK");
	CHECK(nut_usb_take_reset_pending_settle() == 1, "pending settle set");
	CHECK(nut_libusb_open(&h, &cur, m, NULL) == 1, "reopen OK");

	sim_clock_sec += 10;
	sim_devs[0].stalled = 1;
	nut_libusb_close(h);
	h = NULL;
	nut_usb_set_reconnect_reset_context(1);
	sim_devs[0].claim_err = LIBUSB_ERROR_BUSY;
	CHECK(nut_libusb_open(&h, &cur, m, NULL) < 0, "fails on cooldown");
	sim_devs[0].claim_err = 0;
	CHECK(sim_total_resets == 1, "no reset on cooldown");
	CHECK(sim_detach_calls == 0, "no detach probe on cooldown");

	sim_clock_sec += 55;
	CHECK(nut_libusb_open(&h, &cur, m, NULL) < 0, "reset returns -1 for settle");
	CHECK(nut_usb_take_reset_pending_settle() == 1, "pending settle set after stalled reset");
	CHECK(nut_libusb_open(&h, &cur, m, NULL) == 1, "recovers on next open");
	nut_usb_set_reconnect_reset_context(0);
	CHECK(sim_total_resets == 2, "second reset executed");

	nut_libusb_close(h);
	USBFreeExactMatcher(m);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_serialless_reversed_enumeration_skips_healthy_peer(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	sim_reset_world();
	memset(&cur, 0, sizeof(cur));
	sim_add_psi5(0, 1, 5, 1, NULL);
	sim_add_psi5(1, 1, 6, 2, NULL);
	nut_usb_set_reset_on_reconnect(1);
	CHECK(nut_libusb_open(&h, &cur, NULL, NULL) == 1, "open [1, 1] OK");
	CHECK(USBNewExactMatcher(&m, &cur) == 0, "matcher OK");
	nut_libusb_close(h);
	h = NULL;

	sim_add_psi5(0, 1, 6, 2, NULL);
	sim_add_psi5(1, 1, 5, 1, NULL);
	sim_devs[1].stalled = 1;
	nut_usb_set_reconnect_reset_context(1);
	CHECK(nut_libusb_open(&h, &cur, m, NULL) < 0, "skips healthy [1, 2], resets [1, 1]");
	CHECK(nut_usb_take_reset_pending_settle() == 1, "pending settle set");
	CHECK(sim_devs[0].reset_count == 0 && sim_devs[1].reset_count == 1, "only [1, 1] reset");
	CHECK(nut_libusb_open(&h, &cur, m, NULL) == 1, "reopens [1, 1]");
	CHECK(sim_handles[sim_handle_index(h)].dev_idx == 1, "reopened original device idx 1");
	nut_usb_set_reconnect_reset_context(0);
	nut_libusb_close(h);
	USBFreeExactMatcher(m);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_serialless_addr_change_reconnects_when_old_absent(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	sim_reset_world();
	memset(&cur, 0, sizeof(cur));
	sim_add_psi5(0, 1, 5, 0, NULL);
	nut_usb_set_reset_on_reconnect(1);
	CHECK(nut_libusb_open(&h, &cur, NULL, NULL) == 1, "open addr-only serial-less OK");
	CHECK(USBNewExactMatcher(&m, &cur) == 0, "matcher OK (addr-only)");
	nut_libusb_close(h);
	h = NULL;
	sim_devs[0].addr = 9;
	nut_usb_set_reconnect_reset_context(1);
	CHECK(nut_libusb_open(&h, &cur, m, NULL) == 1, "reconnects after addr change when old absent");
	nut_usb_set_reconnect_reset_context(0);
	CHECK(established_dev.device_addr == 9, "established_dev updated to new addr");
	nut_libusb_close(h);
	USBFreeExactMatcher(m);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_busy_claim_exits_fatal_without_reset(void)
{
	CHECK(expect_fatal_child(child_busy_claim_fatal), "BUSY claim exits fatal without reset");
	return 0;
}

static int test_callback_string_mutation_preserves_raw_snapshot(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;

	sim_reset_world();
	memset(&cur, 0, sizeof(cur));
	sim_add_psi5(0, 1, 5, 1, NULL);
	nut_usb_set_reset_on_reconnect(1);
	CHECK(nut_libusb_open(&h, &cur, NULL, sim_mutating_callback) > 0, "open with callback OK");
	CHECK(sim_callback_matcher != NULL, "callback built raw matcher");
	nut_libusb_close(h);
	h = NULL;

	sim_devs[0].stalled = 1;
	nut_usb_set_reconnect_reset_context(1);
	CHECK(nut_libusb_open(&h, &cur, sim_callback_matcher, NULL) < 0,
		"stalled reset triggers despite callback mutation");
	CHECK(nut_usb_take_reset_pending_settle() == 1, "pending settle set");
	CHECK(sim_total_resets == 1, "one reset performed");
	CHECK(nut_libusb_open(&h, &cur, sim_callback_matcher, NULL) == 1, "reopens after reset");
	nut_usb_set_reconnect_reset_context(0);

	nut_libusb_close(h);
	USBFreeExactMatcher(sim_callback_matcher);
	sim_callback_matcher = NULL;
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_claim_io_cooldown_and_ready(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	if (sim_open_established_psi5(&h, &cur, &m, "SER1") != 0) {
		return 1;
	}
	nut_libusb_close(h);
	h = NULL;

	nut_usb_record_reset_done();
	sim_devs[0].claim_err = LIBUSB_ERROR_IO;
	sim_devs[0].detach_err = LIBUSB_ERROR_NOT_FOUND;
	nut_usb_set_reconnect_reset_context(1);
	CHECK(nut_libusb_open(&h, &cur, m, NULL) < 0, "claim IO on cooldown returns retryable -1");
	CHECK(sim_total_resets == 0, "no reset while on cooldown");

	sim_clock_sec += 61;
	CHECK(nut_libusb_open(&h, &cur, m, NULL) < 0, "claim IO ready returns -1");
	nut_usb_set_reconnect_reset_context(0);
	CHECK(sim_total_resets == 1, "claim IO ready performed one reset");
	CHECK(nut_usb_take_reset_pending_settle() == 1, "pending settle set");

	USBFreeExactMatcher(m);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_stalled_strings_busy_claim_no_reset(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	if (sim_open_established_psi5(&h, &cur, &m, "SER1") != 0) {
		return 1;
	}
	nut_libusb_close(h);
	h = NULL;
	sim_devs[0].stalled = 1;
	sim_devs[0].claim_err = LIBUSB_ERROR_BUSY;
	sim_devs[0].detach_err = LIBUSB_ERROR_NOT_FOUND;
	nut_usb_set_reconnect_reset_context(1);
	CHECK(nut_libusb_open(&h, &cur, m, NULL) < 0, "busy stalled returns -1");
	CHECK(sim_total_resets == 0, "busy stalled does not reset");
	nut_usb_set_reconnect_reset_context(0);
	USBFreeExactMatcher(m);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_partial_stall_conflicting_serial_no_reset(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	if (sim_open_established_psi5(&h, &cur, &m, "SER1") != 0) {
		return 1;
	}
	nut_libusb_close(h);
	h = NULL;
	sim_devs[0].vendor_err = LIBUSB_ERROR_IO;
	sim_devs[0].serial = "SER2";
	nut_usb_set_reconnect_reset_context(1);
	CHECK(nut_libusb_open(&h, &cur, m, NULL) < 0, "swapped serial returns -1");
	CHECK(sim_total_resets == 0, "swapped serial does not reset");
	nut_usb_set_reconnect_reset_context(0);
	USBFreeExactMatcher(m);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_mixed_io_and_access_string_errors_no_reset(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;
	USBDeviceMatcher_t	*m = NULL;

	if (sim_open_established_psi5(&h, &cur, &m, "SER1") != 0) {
		return 1;
	}
	nut_libusb_close(h);
	h = NULL;
	sim_devs[0].vendor_err = LIBUSB_ERROR_IO;
	sim_devs[0].serial_err = LIBUSB_ERROR_ACCESS;
	nut_usb_set_reconnect_reset_context(1);
	CHECK(nut_libusb_open(&h, &cur, m, NULL) < 0, "mixed IO+ACCESS returns -1");
	CHECK(sim_total_resets == 0, "mixed IO+ACCESS does not reset");
	nut_usb_set_reconnect_reset_context(0);
	USBFreeExactMatcher(m);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_no_device_preserves_cooldown_and_skips_settle(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;

	sim_reset_world();
	memset(&cur, 0, sizeof(cur));
	sim_add_psi5(0, 1, 5, 1, "SER1");
	nut_usb_set_reset_on_reconnect(1);
	CHECK(nut_libusb_open(&h, &cur, NULL, NULL) == 1, "open OK (NO_DEVICE)");
	sim_devs[0].reset_ret = LIBUSB_ERROR_NO_DEVICE;
	CHECK(nut_usb_try_reset_and_close(&h) == 1 && h == NULL,
		"NO_DEVICE closes handle");
	CHECK(nut_usb_take_reset_pending_settle() == 0, "NO_DEVICE skips settle");
	CHECK(nut_usb_reset_cooldown_ready(), "cooldown not started on NO_DEVICE");
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_exit_flag_skips_reset(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;

	sim_reset_world();
	memset(&cur, 0, sizeof(cur));
	sim_add_psi5(0, 1, 5, 1, "SER1");
	nut_usb_set_reset_on_reconnect(1);
	CHECK(nut_libusb_open(&h, &cur, NULL, NULL) == 1, "open OK (exit_flag)");
	exit_flag = 15;
	CHECK(nut_usb_try_reset_and_close(&h) == 0 && h != NULL, "exit_flag skips reset");
	nut_libusb_close(h);
	sim_free_curdevice(&cur);
	CHECK_HYGIENE();
	return 0;
}

static int test_devlist_error_returns_error(void)
{
	libusb_device_handle	*h = NULL;
	USBDevice_t	cur;

	sim_reset_world();
	memset(&cur, 0, sizeof(cur));
	sim_devlist_err = LIBUSB_ERROR_IO;
	CHECK(nut_libusb_open(&h, &cur, NULL, NULL) < 0 && h == NULL, "devlist error returns -1");
	CHECK_HYGIENE();
	return 0;
}

static int test_cooldown_cap_and_invalid_values(void)
{
	sim_reset_world();
	nut_usb_set_reset_on_reconnect(1);
	nut_usb_set_reset_cooldown_sec("99999");
	CHECK(usb_reset_cooldown_sec == USB_RESET_COOLDOWN_SEC_MAX, "cooldown capped at max");
	CHECK(expect_fatal_child(child_invalid_alpha), "alpha cooldown fatal");
	CHECK(expect_fatal_child(child_invalid_neg), "negative cooldown fatal");
	return 0;
}

static int test_cooldown_clock_backstep_and_record_failure(void)
{
	sim_reset_world();
	nut_usb_set_reset_on_reconnect(1);
	nut_usb_set_reset_cooldown_sec("60");
	sim_clock_sec = 500;
	nut_usb_record_reset_done();
	sim_clock_sec = 400;
	CHECK(!nut_usb_reset_cooldown_ready(), "clock backstep defers reset");
	sim_clock_sec = 460;
	CHECK(nut_usb_reset_cooldown_ready(), "expires 60s after re-anchor");

	sim_clock_fail = 1;
	usb_reset_have_last_time = 0;
	nut_usb_record_reset_done();
	CHECK(usb_reset_timestamp_pending == 1 && !nut_usb_reset_cooldown_ready(),
		"failed first record blocks resets");
	sim_clock_fail = 0;
	sim_clock_sec = 700;
	CHECK(!nut_usb_reset_cooldown_ready(), "anchors fresh cooldown on clock recovery");
	sim_clock_sec = 760;
	CHECK(nut_usb_reset_cooldown_ready(), "fresh cooldown expires at +60s");
	return 0;
}

static int test_wait_settle_stops_on_exit_flag(void)
{
	sim_reset_world();
	sim_sleep_set_exit_flag = 1;
	CHECK(nut_usb_reset_wait_settle(5) == -1 && sim_sleep_total == 1,
		"wait_settle stops on exit_flag");
	return 0;
}

int main(void)
{
	int	failed = 0;

	failed += test_basic_disabled_and_reenumerate();
	failed += test_second_stall_cooldown_no_probe_and_recover();
	failed += test_serialless_reversed_enumeration_skips_healthy_peer();
	failed += test_serialless_addr_change_reconnects_when_old_absent();
	failed += test_busy_claim_exits_fatal_without_reset();
	failed += test_callback_string_mutation_preserves_raw_snapshot();
	failed += test_claim_io_cooldown_and_ready();
	failed += test_stalled_strings_busy_claim_no_reset();
	failed += test_partial_stall_conflicting_serial_no_reset();
	failed += test_mixed_io_and_access_string_errors_no_reset();
	failed += test_no_device_preserves_cooldown_and_skips_settle();
	failed += test_exit_flag_skips_reset();
	failed += test_devlist_error_returns_error();
	failed += test_cooldown_cap_and_invalid_values();
	failed += test_cooldown_clock_backstep_and_record_failure();
	failed += test_wait_settle_stops_on_exit_flag();

	if (failed) {
		fprintf(stderr, "%d test(s) failed\n", failed);
		return EXIT_FAILURE;
	}
	printf("All 16 usb_reset_reconnect_utest tests passed\n");
	return EXIT_SUCCESS;
}
