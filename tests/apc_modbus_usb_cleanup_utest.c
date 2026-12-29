/* apc_modbus_usb_cleanup_utest.c - unit tests for apc_modbus USB memory cleanup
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

int main(void)
{
	static char vendor_other[] = "OtherVendor";
	static char product_other[] = "OtherDevice";
	static char serial_other[] = "OTHER000001";
	static char vendor_apc[] = "American Power Conversion";
	static char product_apc[] = "Smart-UPS 1500 FW:UPS 15.1 / ID=18";
	static char serial_apc[] = "AS0000000001";
	static char vendor_pattern[] = "051d";

	modbus_usb_device_t dev_non_apc;
	modbus_usb_device_t dev_apc;
	char *regex_array[USBMATCHER_REGEXP_ARRAY_LIMIT];
	int failures = 0;
	int r;

	init_mock_usb_device(&dev_non_apc, 0x1234, 0x5678,
		vendor_other, product_other, serial_other, 1, 2, 1);
	init_mock_usb_device(&dev_apc, APC_VENDORID, 0x0003,
		vendor_apc, product_apc, serial_apc, 1, 3, 2);

	/* Repeated rejected and accepted callbacks must not leak usbdevice strings */
	best_matcher = &apc_modbus_usb_device_matcher;

	failures += check(_apc_modbus_usb_callback(&dev_non_apc) == -1,
		"non-APC device should be rejected");
	failures += check(
		usbdevice.Vendor == NULL && usbdevice.Product == NULL && usbdevice.Serial == NULL,
		"rejected callback should release usbdevice strings");

	failures += check(_apc_modbus_usb_callback(&dev_apc) == 0,
		"supported APC device should match");
	failures += check(
		usbdevice.Vendor != NULL && usbdevice.Product != NULL && usbdevice.Serial != NULL,
		"matched callback should retain usbdevice strings for reopen matcher");

	/* Re-entering callback (e.g. during reconnect) must free prior strings */
	failures += check(_apc_modbus_usb_callback(&dev_apc) == 0,
		"repeated matching callback should succeed without leaking");

	/* Allocate both reopen_matcher and regex_matcher (including slot 0 and slot 4)
	 * and verify upsdrv_cleanup() frees both with the matching destructors. */
	_apc_modbus_create_reopen_matcher();

	memset(regex_array, 0, sizeof(regex_array));
	regex_array[0] = vendor_pattern;
	regex_array[4] = serial_apc;

	regex_matcher = NULL;
	r = USBNewRegexMatcher(&regex_matcher, regex_array, REG_ICASE | REG_EXTENDED);
	failures += check(r == 0 && regex_matcher != NULL,
		"USBNewRegexMatcher should compile vendorid and serial filters");

	upsdrv_cleanup();
	dstate_free();

	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
