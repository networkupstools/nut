/* apc_modbus_usb_match_utest.c - unit tests for apc_modbus USB matcher chain
 *
 * Copyright (C) 2026 Network UPS Tools contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 */

#include "config.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apc_modbus.c"
#include "apc_common.c"

static int check(int cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		return 1;
	}
	return 0;
}

static void reset_test_usbdevice(void)
{
	free(usbdevice.Vendor);
	free(usbdevice.Product);
	free(usbdevice.Serial);
	memset(&usbdevice, 0, sizeof(usbdevice));
}

static void init_mock_usb_device(
	modbus_usb_device_t *dev,
	uint16_t vid,
	uint16_t pid,
	char *vendor_str,
	char *product_str,
	char *serial_str,
	uint8_t bus,
	uint8_t device_address,
	uint8_t bus_port)
{
	memset(dev, 0, sizeof(*dev));
	dev->vid = vid;
	dev->pid = pid;
	dev->vendor_str = vendor_str;
	dev->product_str = product_str;
	dev->serial_str = serial_str;
	dev->bcd_device = 0x0106;
	dev->bus = bus;
	dev->device_address = device_address;
#if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
	dev->bus_port = bus_port;
#else
	NUT_UNUSED_VARIABLE(bus_port);
#endif
}

static int mock_status_matcher_fn(USBDevice_t *hd, void *privdata)
{
	int status = *(int *)privdata;

	NUT_UNUSED_VARIABLE(hd);

	if (status == -1) {
		errno = EIO;
	}

	return status;
}

int main(void)
{
	static char vendor_other[] = "OtherVendor";
	static char product_other[] = "OtherDevice";
	static char vendor_apc[] = "American Power Conversion";
	static char product_3000[] = "Smart-UPS 3000 FW:UPS 15.1 / ID=18";
	static char product_1500[] = "Smart-UPS 1500 FW:UPS 15.1 / ID=18";
	static char serial_target[] = "AS0000000001";
	static char serial_other[] = "AS0000000002";

	modbus_usb_device_t dev_non_apc;
	modbus_usb_device_t dev_apc_other;
	modbus_usb_device_t dev_apc_target;
	char *regex_array[USBMATCHER_REGEXP_ARRAY_LIMIT];
	USBDeviceMatcher_t status_matcher;
	int status_code;
	int failures = 0;
	int r;

	init_mock_usb_device(&dev_non_apc, 0x1234, 0x5678,
		vendor_other, product_other, serial_target, 1, 2, 1);
	init_mock_usb_device(&dev_apc_other, APC_VENDORID, 0x0003,
		vendor_apc, product_3000, serial_other, 1, 3, 2);
	init_mock_usb_device(&dev_apc_target, APC_VENDORID, 0x0003,
		vendor_apc, product_1500, serial_target, 1, 4, 3);

	/* Test 1: Multi-UPS serial regex chained in front of device table matcher */
	memset(regex_array, 0, sizeof(regex_array));
	regex_array[4] = serial_target;

	regex_matcher = NULL;
	r = USBNewRegexMatcher(&regex_matcher, regex_array, REG_ICASE | REG_EXTENDED);
	failures += check(r == 0 && regex_matcher != NULL,
		"USBNewRegexMatcher should compile serial filter");
	if (failures) {
		goto cleanup;
	}

	regex_matcher->next = &apc_modbus_usb_device_matcher;
	best_matcher = regex_matcher;

	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_non_apc) == -1,
		"non-APC device with matching serial must be rejected by device table matcher");

	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_apc_other) == -1,
		"APC device with non-matching serial must be rejected by regex matcher");

	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_apc_target) == 0,
		"APC device matching both regex and device table matchers must succeed");

	/* Test 2: Reconnect chain (reopen_matcher -> regex_matcher -> device table matcher) */
	_apc_modbus_create_reopen_matcher();

	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_non_apc) == -1,
		"reconnect chain must reject non-APC device");

	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_apc_other) == -1,
		"reconnect chain must reject other APC UPS");

	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_apc_target) == 0,
		"reconnect chain must match exact target APC UPS");

	/* Test 3: Matcher error and unexpected return codes must reject */
	status_matcher.match_function = mock_status_matcher_fn;
	status_matcher.privdata = &status_code;
	status_matcher.next = best_matcher;
	best_matcher = &status_matcher;

	status_code = -1;
	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_apc_target) == -1,
		"matcher returning -1 must reject device");

	status_code = -2;
	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_apc_target) == -1,
		"matcher returning -2 must reject device");

	status_code = 2;
	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_apc_target) == -1,
		"matcher returning unexpected status must reject device");

	best_matcher = status_matcher.next;

	/* Test 4: Single-UPS mode without regex_matcher */
	best_matcher = &apc_modbus_usb_device_matcher;

	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_non_apc) == -1,
		"device table matcher alone must reject non-APC device");

	reset_test_usbdevice();
	failures += check(_apc_modbus_usb_callback(&dev_apc_other) == 0,
		"device table matcher alone must accept supported APC device");

cleanup:
	reset_test_usbdevice();
	USBFreeExactMatcher(reopen_matcher);
	reopen_matcher = NULL;
	USBFreeRegexMatcher(regex_matcher);
	regex_matcher = NULL;
	best_matcher = NULL;
	dstate_free();

	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
