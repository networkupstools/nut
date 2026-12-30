/* usb-common.c - common useful USB functions

   Copyright (C) 2008  Arnaud Quette <arnaud.quette@gmail.com>

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
*/

#include "config.h"	/* must be first */
#include "common.h"
#include "main.h"
#include "usb-common.h"
#include "state.h"

int is_usb_device_supported(usb_device_id_t *usb_device_id_list, USBDevice_t *device)
{
	int retval = NOT_SUPPORTED;
	usb_device_id_t *usbdev;

	upsdebugx(3, "%s: checking if this driver can support USB device VID:PID 0x%04X:0x%04X",
		__func__, (unsigned int)device->VendorID, (unsigned int)device->ProductID);

	for (
		usbdev = usb_device_id_list;
		(usbdev->vendorID != 0 || usbdev->productID != 0 || usbdev->fun != NULL);
		usbdev++
	) {
		upsdebugx(4, "%s: checking table entry for VID:PID 0x%04X:0x%04X "
			"(custom init handler is%s available)",
			__func__, (unsigned int)usbdev->vendorID,
			(unsigned int)usbdev->productID,
			(usbdev->fun == NULL ? " NOT" : ""));

		if (usbdev->vendorID != device->VendorID) {
			upsdebugx(4, "%s: NOT_SUPPORTED: vendor ID mismatch", __func__);
			continue;
		}

		/* flag as possibly supported if we see a known vendor */
		retval = POSSIBLY_SUPPORTED;

		upsdebugx(4, "%s: POSSIBLY_SUPPORTED: known vendor ID at least", __func__);
		if (usbdev->productID != device->ProductID) {
			continue;
		}

		/* call the specific handler, if it exists */
		if (usbdev->fun != NULL) {
			upsdebugx(4, "%s: call the custom init handler", __func__);
			(*usbdev->fun)(device);
		}

		upsdebugx(4, "%s: SUPPORTED: known vendor and product IDs", __func__);
		return SUPPORTED;
	}

	return retval;
}

/* ---------------------------------------------------------------------- */
/* matchers */

/* private callback function for exact matches
 */
static int match_function_exact(USBDevice_t *hd, void *privdata)
{
	USBDevice_t	*data = (USBDevice_t *)privdata;

	upsdebugx(3, "%s: matching a device...", __func__);

	if (hd->VendorID != data->VendorID) {
		upsdebugx(2, "%s: failed match of %s: %4x != %4x",
			__func__, "VendorID", hd->VendorID, data->VendorID);
		return 0;
	}

	if (hd->ProductID != data->ProductID) {
		upsdebugx(2, "%s: failed match of %s: %4x != %4x",
			__func__, "ProductID", hd->ProductID, data->ProductID);
		return 0;
	}

	if (strcmp_null(hd->Vendor, data->Vendor) != 0) {
		upsdebugx(2, "%s: failed match of %s: %s != %s",
			__func__, "Vendor", hd->Vendor, data->Vendor);
		return 0;
	}

	if (strcmp_null(hd->Product, data->Product) != 0) {
		upsdebugx(2, "%s: failed match of %s: %s != %s",
			__func__, "Product", hd->Product, data->Product);
		return 0;
	}

	if (strcmp_null(hd->Serial, data->Serial) != 0) {
		upsdebugx(2, "%s: failed match of %s: %s != %s",
			__func__, "Serial", hd->Serial, data->Serial);
		return 0;
	}
#ifdef DEBUG_EXACT_MATCH_BUS
	if (strcmp_null(hd->Bus, data->Bus) != 0) {
		upsdebugx(2, "%s: failed match of %s: %s != %s",
			__func__, "Bus", hd->Bus, data->Bus);
		return 0;
	}
#endif
#if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
# ifdef DEBUG_EXACT_MATCH_BUSPORT
	if (strcmp_null(hd->BusPort, data->BusPort) != 0) {
		upsdebugx(2, "%s: failed match of %s: %s != %s",
			__func__, "BusPort", hd->BusPort, data->BusPort);
		return 0;
	}
# endif
#endif
#ifdef DEBUG_EXACT_MATCH_DEVICE
	if (strcmp_null(hd->Device, data->Device) != 0) {
		upsdebugx(2, "%s: failed match of %s: %s != %s",
			__func__, "Device", hd->Device, data->Device);
		return 0;
	}
#endif
	return 1;
}

/* constructor: create an exact matcher that matches the device.
 * On success, return 0 and store the matcher in *matcher. On
 * error, return -1 with errno set
 */
int USBNewExactMatcher(USBDeviceMatcher_t **matcher, USBDevice_t *hd)
{
	USBDeviceMatcher_t	*m;
	USBDevice_t		*data;

	m = (USBDeviceMatcher_t*)malloc(sizeof(*m));
	if (!m) {
		return -1;
	}

	data = (USBDevice_t*)calloc(1, sizeof(*data));
	if (!data) {
		free(m);
		return -1;
	}

	m->match_function = &match_function_exact;
	m->privdata = (void *)data;
	m->next = NULL;

	data->VendorID = hd->VendorID;
	data->ProductID = hd->ProductID;
	data->Vendor = hd->Vendor ? strdup(hd->Vendor) : NULL;
	data->Product = hd->Product ? strdup(hd->Product) : NULL;
	data->Serial = hd->Serial ? strdup(hd->Serial) : NULL;
#ifdef DEBUG_EXACT_MATCH_BUS
	data->Bus = hd->Bus ? strdup(hd->Bus) : NULL;
#endif
#ifdef DEBUG_EXACT_MATCH_DEVICE
	data->Device = hd->Device ? strdup(hd->Device) : NULL;
#endif

	/* NOTE: Callers must pre-initialize to NULL! */
	if (matcher && *matcher) {
		free(*matcher);
		*matcher = NULL;
	}

	*matcher = m;

	return 0;
}

/* destructor: free matcher previously created with USBNewExactMatcher */
void USBFreeExactMatcher(USBDeviceMatcher_t *matcher)
{
	USBDevice_t	*data;

	if (!matcher) {
		return;
	}

	data = (USBDevice_t *)matcher->privdata;

	free(data->Vendor);
	free(data->Product);
	free(data->Serial);
#ifdef DEBUG_EXACT_MATCH_BUS
	free(data->Bus);
#endif
#ifdef DEBUG_EXACT_MATCH_DEVICE
	free(data->Device);
#endif
	free(data);
	free(matcher);
}

/* private data type: hold a set of compiled regular expressions. */
typedef struct regex_matcher_data_s {
	regex_t	*regex[USBMATCHER_REGEXP_ARRAY_LIMIT];
} regex_matcher_data_t;

/* private callback function for regex matches */
static int match_function_regex(USBDevice_t *hd, void *privdata)
{
	regex_matcher_data_t	*data = (regex_matcher_data_t *)privdata;
	int r;

	upsdebugx(3, "%s: matching a device...", __func__);

	/* NOTE: Here and below the "detailed" logging is commented away
	 * because data->regex[] elements are not strings anymore! */

	r = match_regex_hex(data->regex[0], hd->VendorID);
	if (r != 1) {
/*
		upsdebugx(2, "%s: failed match of %s: %4x !~ %s",
			__func__, "VendorID", hd->VendorID, data->regex[0]);
*/
		upsdebugx(2, "%s: failed match of %s: %4x",
			__func__, "VendorID", hd->VendorID);
		return r;
	}

	r = match_regex_hex(data->regex[1], hd->ProductID);
	if (r != 1) {
/*
		upsdebugx(2, "%s: failed match of %s: %4x !~ %s",
			__func__, "ProductID", hd->ProductID, data->regex[1]);
*/
		upsdebugx(2, "%s: failed match of %s: %4x",
			__func__, "ProductID", hd->ProductID);
		return r;
	}

	r = match_regex(data->regex[2], hd->Vendor);
	if (r != 1) {
/*
		upsdebugx(2, "%s: failed match of %s: %s !~ %s",
			__func__, "Vendor", hd->Vendor, data->regex[2]);
*/
		upsdebugx(2, "%s: failed match of %s: %s",
			__func__, "Vendor", hd->Vendor);
		return r;
	}

	r = match_regex(data->regex[3], hd->Product);
	if (r != 1) {
/*
		upsdebugx(2, "%s: failed match of %s: %s !~ %s",
			__func__, "Product", hd->Product, data->regex[3]);
*/
		upsdebugx(2, "%s: failed match of %s: %s",
			__func__, "Product", hd->Product);
		return r;
	}

	r = match_regex(data->regex[4], hd->Serial);
	if (r != 1) {
/*
		upsdebugx(2, "%s: failed match of %s: %s !~ %s",
			__func__, "Serial", hd->Serial, data->regex[4]);
*/
		upsdebugx(2, "%s: failed match of %s: %s",
			__func__, "Serial", hd->Serial);
		return r;
	}

	r = match_regex(data->regex[5], hd->Bus);
	if (r != 1) {
/*
		upsdebugx(2, "%s: failed match of %s: %s !~ %s",
			__func__, "Bus", hd->Bus, data->regex[5]);
*/
		upsdebugx(2, "%s: failed match of %s: %s",
			__func__, "Bus", hd->Bus);
		return r;
	}

	r = match_regex(data->regex[6], hd->Device);
	if (r != 1) {
/*
		upsdebugx(2, "%s: failed match of %s: %s !~ %s",
			__func__, "Device", hd->Device, data->regex[6]);
*/
		upsdebugx(2, "%s: failed match of %s: %s",
			__func__, "Device", hd->Device);
		return r;
	}

#if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
	r = match_regex(data->regex[7], hd->BusPort);
	if (r != 1) {
/*
		upsdebugx(2, "%s: failed match of %s: %s !~ %s",
			__func__, "Device", hd->Device, data->regex[6]);
*/
		upsdebugx(2, "%s: failed match of %s: %s",
			__func__, "Bus Port", hd->BusPort);
		return r;
	}
#endif
	return 1;
}

/* constructor: create a regular expression matcher. This matcher is
 * based on seven regular expression strings in regex_array[0..6],
 * corresponding to: vendorid, productid, vendor, product, serial,
 * bus, device. Any of these strings can be NULL, which matches
 * everything. Cflags are as in regcomp(3). Typical values for cflags
 * are REG_ICASE (case insensitive matching) and REG_EXTENDED (use
 * extended regular expressions).  On success, return 0 and store the
 * matcher in *matcher. On error, return -1 with errno set, or return
 * i=1--7 to indicate that the regular expression regex_array[i-1] was
 * ill-formed (an error message can then be retrieved with
 * regerror(3)).
 */
int USBNewRegexMatcher(USBDeviceMatcher_t **matcher, char **regex, int cflags)
{
	int	r, i;
	USBDeviceMatcher_t	*m;
	regex_matcher_data_t	*data;

	m = (USBDeviceMatcher_t*)malloc(sizeof(*m));
	if (!m) {
		return -1;
	}

	data = (regex_matcher_data_t*)calloc(1, sizeof(*data));
	if (!data) {
		free(m);
		return -1;
	}

	m->match_function = &match_function_regex;
	m->privdata = (void *)data;
	m->next = NULL;

	for (i=0; i < USBMATCHER_REGEXP_ARRAY_LIMIT; i++) {
		r = compile_regex(&data->regex[i], regex[i], cflags);
		if (r == -2) {
			r = i+1;
		}
		if (r) {
			USBFreeRegexMatcher(m);
			return r;
		}
	}

	/* NOTE: Callers must pre-initialize to NULL! */
	if (matcher && *matcher) {
		free(*matcher);
		*matcher = NULL;
	}

	*matcher = m;

	return 0;
}

void USBFreeRegexMatcher(USBDeviceMatcher_t *matcher)
{
	int	i;
	regex_matcher_data_t	*data;

	if (!matcher) {
		return;
	}

	data = (regex_matcher_data_t *)matcher->privdata;

	for (i = 0; i < USBMATCHER_REGEXP_ARRAY_LIMIT; i++) {
		if (!data->regex[i]) {
			continue;
		}

		regfree(data->regex[i]);
		free(data->regex[i]);
	}

	free(data);
	free(matcher);
}

void warn_if_bad_usb_port_filename(const char *fn) {
	/* USB drivers ignore the 'port' setting - log a notice
	 * if it is not "auto". Note: per se, ignoring the port
	 * (or internally the device_path variable from main.c)
	 * is currently not a bug and is actually documented at
	 * docs/config-notes.txt; however it is not something
	 * evident to users during troubleshooting a device.
	 * Documentation and common practice recommend port=auto
	 * so here we warn during driver start if it has some
	 * other value and users might think it is honoured.
	 */

	if (!fn) {
		upslogx(LOG_WARNING,
			"WARNING: %s(): port argument was not "
			"specified to the driver",
			__func__);
		return;
	}

	if (!strcmp(fn, "auto"))
		return;

	upslogx(LOG_WARNING,
		"WARNING: %s(): port argument specified to\n"
		"  the driver is \"%s\" but USB drivers do "
		"not use it and rely on\n"
		"  libusb walking all devices and matching "
		"their identification metadata.\n"
		"  NUT documentation recommends port=\"auto\" "
		"for USB devices to avoid confusion.",
		__func__, fn);
	return;
}

/* Retries were introduced for "Tripp Lite" devices, see
 * https://github.com/networkupstools/nut/issues/414
 */
#define MAX_STRING_DESC_TRIES 3

/* API neutral, handles retries.
 * Note for future development: a variant of this code is adapted into
 * tools/nut-scanner/scan_usb.c - please keep in sync if changing here.
 */
static int nut_usb_get_string_descriptor(
	usb_dev_handle *udev,
	int StringIdx,
	int langid,
	char *buf,
	size_t buflen)
{
	int ret = -1;
	int tries = MAX_STRING_DESC_TRIES;

	while (tries--) {
#if WITH_LIBUSB_0_1
		/* usb_get_string() as libusb-0.1 does it, but with the gap */
		ret = nut_usb_control_msg_with_gap(udev, USB_ENDPOINT_IN, USB_REQ_GET_DESCRIPTOR,
			(USB_DT_STRING << 8) + StringIdx, langid, buf, (int)buflen, 1000);
#else
		ret = usb_get_string(udev, (usb_ctrl_strindex)StringIdx, langid, (usb_ctrl_charbuf)buf, buflen);
#endif
		if (ret >= 0) {
			break;
		} else if (tries) {
			upsdebugx(1, "%s: string descriptor %d request failed, retrying...", __func__, StringIdx);
			usleep(50000);	/* 50 ms, might help in some cases */
		}
	}
	return ret;
}

/* API neutral, assumes en_US if langid descriptor is broken.
 * Note for future development: a variant of this code is adapted into
 * tools/nut-scanner/scan_usb.c - please keep in sync if changing here.
 */
int nut_usb_get_string(
	usb_dev_handle *udev,
	int StringIdx,
	char *buf,
	size_t buflen)
{
	int ret;
	char buffer[255];
	int langid;
	int len;
	int i;

	if (!udev || StringIdx < 1 || StringIdx > 255) {
		return -1;
	}

	/* request langid descriptor */
	ret = nut_usb_get_string_descriptor(udev, 0, 0, buffer, 4);
	if (ret < 0)
		return ret;

	if (ret == 4 && buffer[0] >= 4 && buffer[1] == USB_DT_STRING) {
		langid = buffer[2] | (buffer[3] << 8);
	} else {
		upsdebugx(1, "%s: Broken language identifier, assuming en_US", __func__);
		langid = 0x0409;
	}

	/* retrieve string in preferred language */
	ret = nut_usb_get_string_descriptor(udev, StringIdx, langid, buffer, sizeof(buffer));
	if (ret < 0) {
#ifdef WIN32
		/* only for libusb0 ? */
		errno = -ret;
#endif	/* WIN32 */
		return ret;
	}

	upsdebugx(6, "%s: from nut_usb_get_string_descriptor() got %d useful bytes", __func__, ret);
	upsdebug_hex(6, "...into buffer, presumably in simple UTF-16LE encoding",
		buffer, ((size_t)ret < sizeof(buffer) ? (size_t)ret : sizeof(buffer)));

	/* translate simple UTF-16LE to 8-bit */
	len = ret / 2 - 1;	/* 16-bit characters, without header */
	if ((int)buflen - 1 < len) {
		upsdebugx(1, "%s: buflen %" PRIuSIZE " is too short for USB str desc len %d, returned string will be truncated", __func__, buflen, ret);
		len = (int)buflen - 1;	/* reserve 1 byte for null terminator */
	}
	for (i = 0; i < len; i++) {
		if (buffer[2 + i * 2 + 1] == 0)
			buf[i] = buffer[2 + i * 2];
		else
			buf[i] = '?';	/* not decoded */
	}
	buf[i] = '\0';

	/* "data bytes" because we have null terminator on top */
	upsdebugx(6, "%s: converted into %d data bytes as: [%s]", __func__, len, buf);
	upsdebug_hex(6, "...should be in 8-bit encoding", buf,
		(len >= 0 && (size_t)len < buflen ? (size_t)len : buflen));

	return len;
}

/* See usb_request_min_gap_us in usb-common.h */
static long	usb_request_min_gap_conf = -1;	/* -1: not set in ups.conf */
static long	usb_request_min_gap_us = 0;
static st_tree_timespec_t	usb_request_last_end;
static int	usb_request_have_last_end = 0;

/* See usb_interrupt_min_gap_us in usb-common.h */
static long	usb_interrupt_min_gap_conf = -1;	/* -1: not set in ups.conf */
static long	usb_interrupt_min_gap_us = 0;
static st_tree_timespec_t	usb_interrupt_last_end;
static int	usb_interrupt_have_last_end = 0;

/* This many refused requests in a row, the first sent sooner than this after
 * the previous answer, look like the failure the gap prevents: log a hint */
#define USB_REQUEST_REFUSED_HINT_RUN	10
#define USB_REQUEST_REFUSED_HINT_GAP_US	1000.0

void nut_usb_set_request_min_gap(const char *val)
{
	long	l = 0;

	if (!str_to_long(val, &l, 10) || l < 0) {
		fatalx(EXIT_FAILURE, "%s: could not parse usb_request_min_gap_us '%s'",
			__func__, val);
	}

	if (l > USB_REQUEST_MIN_GAP_US_MAX) {
		upslogx(LOG_WARNING, "%s: usb_request_min_gap_us %ld is too large, using %ld",
			__func__, l, USB_REQUEST_MIN_GAP_US_MAX);
		l = USB_REQUEST_MIN_GAP_US_MAX;
	}

	usb_request_min_gap_conf = l;
	usb_request_min_gap_us = l;
}

long nut_usb_set_request_min_gap_default(long usec)
{
	if (usb_request_min_gap_conf >= 0) {
		return -1;
	}

	usb_request_min_gap_us = usec;
	return usec;
}

void nut_usb_set_interrupt_min_gap(const char *val)
{
	long	l = 0;

	if (!str_to_long(val, &l, 10) || l < 0) {
		fatalx(EXIT_FAILURE, "%s: could not parse usb_interrupt_min_gap_us '%s'",
			__func__, val);
	}

	if (l > USB_INTERRUPT_MIN_GAP_US_MAX) {
		upslogx(LOG_WARNING, "%s: usb_interrupt_min_gap_us %ld is too large, using %ld",
			__func__, l, USB_INTERRUPT_MIN_GAP_US_MAX);
		l = USB_INTERRUPT_MIN_GAP_US_MAX;
	}

	usb_interrupt_min_gap_conf = l;
	usb_interrupt_min_gap_us = l;
}

long nut_usb_set_interrupt_min_gap_default(long usec)
{
	if (usb_interrupt_min_gap_conf >= 0) {
		return -1;
	}

	usb_interrupt_min_gap_us = usec;
	return usec;
}

void nut_usb_interrupt_done(void)
{
	state_get_timestamp(&usb_interrupt_last_end);
	usb_interrupt_have_last_end = 1;
}

/* Wait for what is left of the gaps since the previous request ended and
 * since the last interrupt transfer delivered data; returns the time since
 * the previous request in microseconds, or -1 for the first one */
double nut_usb_request_gap_wait(void)
{
	st_tree_timespec_t	now;
	double	gap_us = -1, intr_us, wait_us = 0;

	if (!usb_request_have_last_end && !usb_interrupt_have_last_end) {
		return -1;
	}

	state_get_timestamp(&now);
	if (usb_request_have_last_end) {
		gap_us = difftime_st_tree_timespec(now, usb_request_last_end) * 1000000.0;
		if (gap_us >= 0 && gap_us < usb_request_min_gap_us) {
			wait_us = usb_request_min_gap_us - gap_us;
		}
	}
	if (usb_interrupt_have_last_end) {
		double	intr_gap_us = (double)usb_interrupt_min_gap_us;

		intr_us = difftime_st_tree_timespec(now, usb_interrupt_last_end) * 1000000.0;
		if (intr_us >= 0 && intr_us < intr_gap_us
		&&  intr_gap_us - intr_us > wait_us
		) {
			wait_us = intr_gap_us - intr_us;
		}
	}

	if (wait_us > 0) {
		usleep((useconds_t)wait_us);
		if (usb_request_have_last_end) {
			state_get_timestamp(&now);
			gap_us = difftime_st_tree_timespec(now, usb_request_last_end) * 1000000.0;
		}
	}

	return gap_us;
}

void nut_usb_request_gap_done(int ret, double gap_us)
{
	static int	refused = 0, hinted = 0;
	static double	first_gap_us = -1;

	state_get_timestamp(&usb_request_last_end);
	usb_request_have_last_end = 1;

	/* A device refusing a request stalls it: a pipe error, or an
	 * overflow from some host controllers */
	if (ret != LIBUSB_ERROR_PIPE && ret != LIBUSB_ERROR_OVERFLOW) {
		refused = 0;
		return;
	}

	if (refused == 0) {
		first_gap_us = gap_us;
	}
	refused++;

	if (refused == USB_REQUEST_REFUSED_HINT_RUN && !hinted
	&&  first_gap_us >= 0 && first_gap_us < USB_REQUEST_REFUSED_HINT_GAP_US
	) {
		upslogx(LOG_WARNING, "%s: device refused %d requests in a row, the first "
			"sent %.1f us after the previous answer; if this repeats, try "
			"usb_request_min_gap_us = %ld",
			__func__, refused, first_gap_us,
			usb_request_min_gap_us > 0 ? 2 * usb_request_min_gap_us : 100);
		hinted = 1;
	}
}

static int	usb_reset_on_reconnect = 0;
static long	usb_reset_cooldown_sec = USB_RESET_COOLDOWN_SEC_DEFAULT;
static st_tree_timespec_t	usb_reset_last_time;
static int	usb_reset_have_last_time = 0;
static int	usb_reset_timestamp_pending = 0;
static int	usb_reset_pending_settle = 0;
static int	usb_reconnect_reset_context = 0;

void nut_usb_set_reset_on_reconnect(int enabled)
{
	usb_reset_on_reconnect = enabled ? 1 : 0;
}

void nut_usb_set_reset_cooldown_sec(const char *val)
{
	long	l = 0;

	if (!str_to_long(val, &l, 10) || l < 0) {
		fatalx(EXIT_FAILURE,
			"%s: could not parse usb_reset_cooldown_sec '%s'",
			__func__, val);
	}

	if (l > USB_RESET_COOLDOWN_SEC_MAX) {
		upslogx(LOG_WARNING,
			"%s: usb_reset_cooldown_sec %ld is too large, using %ld",
			__func__, l, USB_RESET_COOLDOWN_SEC_MAX);
		l = USB_RESET_COOLDOWN_SEC_MAX;
	}

	usb_reset_cooldown_sec = l;
}

int nut_usb_reset_cooldown_ready(void)
{
	st_tree_timespec_t	now;
	double	elapsed;

	if (!usb_reset_on_reconnect || exit_flag != 0) {
		return 0;
	}

	if (usb_reset_cooldown_sec <= 0) {
		return 1;
	}

	if (usb_reset_timestamp_pending) {
		if (state_get_timestamp(&now) == 0) {
			usb_reset_last_time = now;
			usb_reset_have_last_time = 1;
			usb_reset_timestamp_pending = 0;
		}
		upsdebugx(2, "%s: previous USB reset timestamp pending; deferring reset",
			__func__);
		return 0;
	}

	if (!usb_reset_have_last_time) {
		return 1;
	}

	if (state_get_timestamp(&now) != 0) {
		upsdebugx(2, "%s: failed to read timestamp; deferring USB reset",
			__func__);
		return 0;
	}

	elapsed = difftime_st_tree_timespec(now, usb_reset_last_time);
	if (elapsed < 0) {
		upsdebugx(2, "%s: timestamp moved backward (%.1fs); re-anchoring USB reset cooldown",
			__func__, elapsed);
		usb_reset_last_time = now;
		return 0;
	}

	if (elapsed < (double)usb_reset_cooldown_sec) {
		upsdebugx(2, "%s: USB reset on cooldown (%.1fs remaining of %lds)",
			__func__, (double)usb_reset_cooldown_sec - elapsed,
			usb_reset_cooldown_sec);
		return 0;
	}

	return 1;
}

void nut_usb_record_reset_done(void)
{
	if (state_get_timestamp(&usb_reset_last_time) == 0) {
		usb_reset_have_last_time = 1;
		usb_reset_timestamp_pending = 0;
	} else {
		usb_reset_timestamp_pending = 1;
		upsdebugx(2, "%s: failed to record USB reset timestamp; deferring next reset until timestamp succeeds",
			__func__);
	}
}

void nut_usb_set_reconnect_reset_context(int active)
{
	usb_reconnect_reset_context = active ? 1 : 0;
}

int nut_usb_is_reconnect_reset_context(void)
{
	return (usb_reset_on_reconnect && usb_reconnect_reset_context) ? 1 : 0;
}

void nut_usb_mark_reset_pending_settle(void)
{
	usb_reset_pending_settle = 1;
}

int nut_usb_take_reset_pending_settle(void)
{
	int	pending = usb_reset_pending_settle;

	usb_reset_pending_settle = 0;
	return pending;
}

int nut_usb_reset_wait_settle(int seconds)
{
	int	i;

	for (i = 0; i < seconds; i++) {
		if (exit_flag != 0) {
			return -1;
		}
		sleep(1);
	}

	return (exit_flag != 0) ? -1 : 0;
}
