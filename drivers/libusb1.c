/*!
 * @file libusb1.c
 * @brief Generic USB communication backend (using libusb 1.0)
 *
 * @author Copyright (C) 2016 Eaton
 *         Copyright (C) 2016 Arnaud Quette <aquette.dev@gmail.com>
 *         Copyright (C) 2021-2024 Jim Klimov <jimklimov+nut@gmail.com>
 *
 *      The logic of this file is ripped from mge-shut driver (also from
 *      Arnaud Quette), which is a "HID over serial link" UPS driver for
 *      Network UPS Tools <https://www.networkupstools.org/>
 *
 *      This program is free software; you can redistribute it and/or modify
 *      it under the terms of the GNU General Public License as published by
 *      the Free Software Foundation; either version 2 of the License, or
 *      (at your option) any later version.
 *
 *      This program is distributed in the hope that it will be useful,
 *      but WITHOUT ANY WARRANTY; without even the implied warranty of
 *      MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *      GNU General Public License for more details.
 *
 *      You should have received a copy of the GNU General Public License
 *      along with this program; if not, write to the Free Software
 *      Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 * -------------------------------------------------------------------------- */

#include "config.h" /* for HAVE_LIBUSB_DETACH_KERNEL_DRIVER flag */

#if (defined ENABLE_SHARED_PRIVATE_LIBS) && ENABLE_SHARED_PRIVATE_LIBS
# if (defined BUILD_FOR_SHARED_PRIVATE_LIBS) && BUILD_FOR_SHARED_PRIVATE_LIBS
#  define suggest_NDE_conflict          LIBNUTPRIVATE_suggest_NDE_conflict
/* else: would need to pass method pointer like in main.c, too much
 * hassle for a mixed-dynamicity build that might never happen */
# endif
#endif

#include "common.h" /* for xmalloc, upsdebugx prototypes */
#include "usb-common.h"
#include "nut_libusb.h"
#include "nut_stdint.h"
#include "nut_bool.h"

#ifndef WIN32
# include <signal.h>	/* sigaction(), SIGALRM for the atexit watchdog */
#endif

#define USB_DRIVER_NAME		"USB communication driver (libusb 1.0)"
#define USB_DRIVER_VERSION	"0.58"

/* driver description structure */
upsdrv_info_t comm_upsdrv_info = {
	USB_DRIVER_NAME,
	USB_DRIVER_VERSION,
	NULL,
	0,
	{ NULL }
};

#define MAX_REPORT_SIZE         0x1800

/* Explicit libusb context, initialized once on the first call to
 * nut_libusb_open() and released exactly once at process shutdown via
 * the atexit handler below.
 *
 * Background: the original code called libusb_init(NULL) on every open and
 * libusb_exit(NULL) on every close, bumping/decrementing the default
 * context's refcount. That pattern violates the documented contract for
 * libusb_exit (which "should be called after closing all open devices and
 * before your application terminates"), and on certain firmware can wedge
 * indefinitely: when libusb_exit hits the 1->0 transition it tears the
 * context down, which waits on its internal sync primitives for URBs to
 * drain -- but URBs orphaned by libusb_reset_device or by an unexpected
 * USB device disconnect never drain, so the wait never returns. That
 * deadlock has been observed on the 0665:5161 Cypress USB-serial bridge
 * family (Salicru SPS, Ippon, ViewPower, various Voltronic Power UPSes;
 * see NUT issues #598, #993, #2453) but the underlying bug class is
 * generic and reachable via any reconnect path.
 *
 * The fix is to use an explicit context that we own end-to-end:
 * initialize it once at first open, never call libusb_exit during runtime
 * (close_dev no longer does), and release it exactly once at process
 * shutdown via atexit. A SIGALRM-bounded timeout on the atexit libusb_exit
 * keeps a deadlock-prone teardown from wedging supervisor shutdowns
 * (e.g. systemctl stop) if it ever happens at exit time. Generalizes the
 * 2018 partial fix in commit 4f84b7f92 ("don't libusb_exit() when closing
 * a previously opened device").
 */
static libusb_context	*nut_usb_ctx = NULL;
static nut_bool_t	 nut_usb_ctx_initialized = false;

#ifndef WIN32
__attribute__((noreturn))
static void nut_libusb_cleanup_alarm(int sig)
{
	NUT_UNUSED_VARIABLE(sig);
	/* libusb_exit is taking too long, almost certainly waiting on URBs
	 * orphaned by a recent device reset / disconnect that will never
	 * drain. Force the process down so supervisor shutdown isn't blocked.
	 */
	_exit(0);
}
#endif	/* !WIN32 */

/* Release the libusb context that nut_libusb_open() initialized.
 * Bounded by a SIGALRM (POSIX) so deadlock-prone teardown can't wedge
 * process shutdown indefinitely.
 */
static void nut_libusb_cleanup_atexit(void)
{
	if (!nut_usb_ctx_initialized || !nut_usb_ctx) {
		return;
	}
#ifndef WIN32
	{
		struct sigaction	sa, prev;
		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = nut_libusb_cleanup_alarm;
		sigemptyset(&sa.sa_mask);
		sigaction(SIGALRM, &sa, &prev);
		alarm(2);	/* sub-ms on healthy context; 2s is generous */
		libusb_exit(nut_usb_ctx);
		alarm(0);
		sigaction(SIGALRM, &prev, NULL);
	}
#else	/* WIN32 */
	libusb_exit(nut_usb_ctx);
#endif	/* !WIN32 */
	nut_usb_ctx = NULL;
	nut_usb_ctx_initialized = false;
}

/* Accessor for the libusb context this backend owns, so callers that need
 * to submit/manage their own async transfers against an already-open
 * usb_dev_handle (e.g. a driver-specific always-outstanding interrupt-IN
 * read) can pump its event loop with the correct context instead of
 * guessing at libusb's implicit default one. Returns NULL before the first
 * nut_libusb_open() call. */
libusb_context *nut_libusb_get_context(void)
{
	return nut_usb_ctx_initialized ? nut_usb_ctx : NULL;
}

static void nut_libusb_close(libusb_device_handle *udev);
static void nut_libusb_subdriver_defaults(usb_communication_subdriver_t *subdriver);

#define NUT_USB_MAX_PORT_PATH	8

typedef struct {
	int		valid;
	uint16_t	vendor_id;
	uint16_t	product_id;
	uint8_t		bus_num;
	uint8_t		device_addr;
#if (defined HAVE_LIBUSB_GET_PORT_NUMBERS) && HAVE_LIBUSB_GET_PORT_NUMBERS
	int		port_path_len;
	uint8_t		port_path[NUT_USB_MAX_PORT_PATH];
#endif
	int		has_vendor;
	int		has_product;
	int		has_serial;
	char		vendor[256];
	char		product[256];
	char		serial[256];
} nut_libusb_established_dev_t;

static nut_libusb_established_dev_t	established_dev;

static void nut_libusb_snapshot_raw_usb_identity(
	nut_libusb_established_dev_t *dst,
	libusb_device *device,
	const struct libusb_device_descriptor *dev_desc,
	const USBDevice_t *curDevice)
{
	memset(dst, 0, sizeof(*dst));
	if (!device || !dev_desc) {
		return;
	}

	dst->vendor_id = dev_desc->idVendor;
	dst->product_id = dev_desc->idProduct;
	dst->bus_num = libusb_get_bus_number(device);
	dst->device_addr = libusb_get_device_address(device);
	if (curDevice && curDevice->Vendor) {
		snprintf(dst->vendor, sizeof(dst->vendor),
			"%s", curDevice->Vendor);
		dst->has_vendor = 1;
	}
	if (curDevice && curDevice->Product) {
		snprintf(dst->product, sizeof(dst->product),
			"%s", curDevice->Product);
		dst->has_product = 1;
	}
	if (curDevice && curDevice->Serial) {
		snprintf(dst->serial, sizeof(dst->serial),
			"%s", curDevice->Serial);
		dst->has_serial = 1;
	}
#if (defined HAVE_LIBUSB_GET_PORT_NUMBERS) && HAVE_LIBUSB_GET_PORT_NUMBERS
	{
		int	n = libusb_get_port_numbers(device,
			dst->port_path,
			(int)sizeof(dst->port_path));
		if (n > 0) {
			dst->port_path_len = n;
		}
	}
	if (dst->port_path_len > 0 || dst->device_addr > 0) {
		dst->valid = 1;
	}
#else
	if (dst->device_addr > 0) {
		dst->valid = 1;
	}
#endif
}

static int nut_libusb_matches_established_device(
	libusb_device *device,
	const struct libusb_device_descriptor *dev_desc)
{
	if (!established_dev.valid || !device || !dev_desc) {
		return 0;
	}

	if (dev_desc->idVendor != established_dev.vendor_id
	||  dev_desc->idProduct != established_dev.product_id
	||  libusb_get_bus_number(device) != established_dev.bus_num
	) {
		return 0;
	}

#if (defined HAVE_LIBUSB_GET_PORT_NUMBERS) && HAVE_LIBUSB_GET_PORT_NUMBERS
	if (established_dev.port_path_len > 0) {
		uint8_t	port_path[NUT_USB_MAX_PORT_PATH];
		int	n = libusb_get_port_numbers(device, port_path, (int)sizeof(port_path));
		if (n != established_dev.port_path_len) {
			return 0;
		}
		return (memcmp(port_path, established_dev.port_path, (size_t)n) == 0) ? 1 : 0;
	}
#endif

	return (established_dev.device_addr > 0
		&& libusb_get_device_address(device) == established_dev.device_addr) ? 1 : 0;
}

static int nut_libusb_established_device_present(libusb_device **devlist, ssize_t devcount)
{
	ssize_t	k;
	struct libusb_device_descriptor	d;

	for (k = 0; k < devcount; k++) {
		if (libusb_get_device_descriptor(devlist[k], &d) == LIBUSB_SUCCESS
		&&  nut_libusb_matches_established_device(devlist[k], &d)
		) {
			return 1;
		}
	}
	return 0;
}

static int nut_libusb_is_recoverable_reset_error(int err)
{
	switch (err) {
	case LIBUSB_ERROR_IO:
	case LIBUSB_ERROR_TIMEOUT:
	case LIBUSB_ERROR_PIPE:
	case LIBUSB_ERROR_OVERFLOW:
	case LIBUSB_ERROR_OTHER:
		return 1;
	default:
		return 0;
	}
}

static int nut_libusb_established_strings_stalled(
	const USBDevice_t *curDevice,
	int vendor_err, int product_err, int serial_err)
{
	if (!curDevice) {
		return 0;
	}
	if (!nut_libusb_is_recoverable_reset_error(vendor_err)
	&&  !nut_libusb_is_recoverable_reset_error(product_err)
	&&  !nut_libusb_is_recoverable_reset_error(serial_err)
	) {
		return 0;
	}
	if (curDevice->Vendor
	&& (!established_dev.has_vendor || strcmp(curDevice->Vendor, established_dev.vendor) != 0)
	) {
		return 0;
	}
	if (curDevice->Product
	&& (!established_dev.has_product || strcmp(curDevice->Product, established_dev.product) != 0)
	) {
		return 0;
	}
	if (curDevice->Serial
	&& (!established_dev.has_serial || strcmp(curDevice->Serial, established_dev.serial) != 0)
	) {
		return 0;
	}
	if ((!curDevice->Vendor && established_dev.has_vendor && !nut_libusb_is_recoverable_reset_error(vendor_err))
	||  (!curDevice->Product && established_dev.has_product && !nut_libusb_is_recoverable_reset_error(product_err))
	||  (!curDevice->Serial && established_dev.has_serial && !nut_libusb_is_recoverable_reset_error(serial_err))
	) {
		return 0;
	}
	return 1;
}

static int nut_libusb_probe_claim_for_reset(libusb_device_handle *udev)
{
	int	claim_ret;
#if (defined HAVE_LIBUSB_DETACH_KERNEL_DRIVER) || (defined HAVE_LIBUSB_DETACH_KERNEL_DRIVER_NP)
	int	retries = 3;
	int	det_ret;

	while ((claim_ret = libusb_claim_interface(udev, usb_subdriver.hid_rep_index)) != LIBUSB_SUCCESS) {
		if (claim_ret == LIBUSB_ERROR_ACCESS
		||  claim_ret == LIBUSB_ERROR_NO_DEVICE
		||  claim_ret == LIBUSB_ERROR_NOT_FOUND
		) {
			break;
		}
# ifdef HAVE_LIBUSB_DETACH_KERNEL_DRIVER
		det_ret = libusb_detach_kernel_driver(udev, usb_subdriver.hid_rep_index);
# else
		det_ret = libusb_detach_kernel_driver_np(udev, usb_subdriver.hid_rep_index);
# endif
		NUT_UNUSED_VARIABLE(det_ret);
		if (retries-- <= 0) {
			break;
		}
	}
#else
	claim_ret = libusb_claim_interface(udev, usb_subdriver.hid_rep_index);
#endif
	return claim_ret;
}

static int nut_libusb_handle_reconnect_claim_failure(
	libusb_device *device,
	const struct libusb_device_descriptor *dev_desc,
	const USBDevice_t *curDevice,
	libusb_device_handle **udevp,
	struct libusb_config_descriptor **conf_descp,
	libusb_device **devlist,
	int is_reconnect,
	int claim_ret)
{
	if (!is_reconnect
	||  !nut_usb_is_reconnect_reset_context()
	||  claim_ret == LIBUSB_ERROR_BUSY
	||  claim_ret == LIBUSB_ERROR_ACCESS
	) {
		return 0;
	}

	if (nut_libusb_is_recoverable_reset_error(claim_ret)
	&&  nut_usb_reset_cooldown_ready()
	&&  nut_libusb_matches_established_device(device, dev_desc)
	) {
		upslogx(LOG_NOTICE,
			"Can't claim matched USB device [%04x:%04x] on reconnect (%s), attempting USB reset",
			curDevice->VendorID, curDevice->ProductID,
			libusb_strerror((enum libusb_error)claim_ret));
		if (!nut_usb_try_reset_and_close(udevp)) {
			nut_libusb_close(*udevp);
			*udevp = NULL;
		}
	} else {
		upsdebugx(1,
			"Can't claim USB device [%04x:%04x]@%d/%d/%d during reconnect (%s); will retry",
			curDevice->VendorID, curDevice->ProductID,
			usb_subdriver.usb_config_index,
			usb_subdriver.hid_rep_index,
			usb_subdriver.hid_desc_index,
			libusb_strerror((enum libusb_error)claim_ret));
		nut_libusb_close(*udevp);
		*udevp = NULL;
	}

	if (conf_descp && *conf_descp) {
		libusb_free_config_descriptor(*conf_descp);
		*conf_descp = NULL;
	}
	nut_libusb_subdriver_defaults(&usb_subdriver);
	libusb_free_device_list(devlist, 1);
	return 1;
}

/*! Add USB-related driver variables with addvar() and dstate_setinfo().
 * This removes some code duplication across the USB drivers.
 */
void nut_usb_addvars(void)
{
#if (defined HAVE_LIBUSB_GET_VERSION) && HAVE_LIBUSB_GET_VERSION
	const struct libusb_version	*v = libusb_get_version();
#endif

	/* allow -x vendor=X, vendorid=X, product=X, productid=X, serial=X */
	addvar(VAR_VALUE, "vendor", "Regular expression to match UPS Manufacturer string");
	addvar(VAR_VALUE, "product", "Regular expression to match UPS Product string");
	addvar(VAR_VALUE, "serial", "Regular expression to match UPS Serial number");

	addvar(VAR_VALUE, "vendorid", "Regular expression to match UPS Manufacturer numerical ID (4 digits hexadecimal)");
	addvar(VAR_VALUE, "productid", "Regular expression to match UPS Product numerical ID (4 digits hexadecimal)");

	addvar(VAR_VALUE, "bus", "Regular expression to match USB bus name");
	addvar(VAR_VALUE, "device", "Regular expression to match USB device name");
	addvar(VAR_VALUE, "busport", "Regular expression to match USB bus port name"
#if (!defined WITH_USB_BUSPORT) || (!WITH_USB_BUSPORT)
		/* Not supported by this version of libusb1,
		 * but let's not crash config parsing on
		 * unknown keywords due to such nuances! :)
		 */
		" (tolerated but ignored in this build)"
#endif
	);

	/* Warning: this feature is inherently non-deterministic!
	 * If you only care to know that at least one of your no-name UPSes is online,
	 * this option can help. If you must really know which one, it will not!
	 */
	addvar(VAR_FLAG, "allow_duplicates",
		"If you have several UPS devices which may not be uniquely "
		"identified by options above, allow each driver instance with this "
		"option to take the first match if available, or try another "
		"(association of driver to device may vary between runs)");

	addvar(VAR_VALUE, "usb_set_altinterface", "Force redundant call to usb_set_altinterface() (value=bAlternateSetting; default=0)");

	addvar(VAR_VALUE, "usb_config_index",	"Deeper tuning of USB communications for complex devices");
	addvar(VAR_VALUE, "usb_hid_rep_index",	"Deeper tuning of USB communications for complex devices");
	addvar(VAR_VALUE, "usb_hid_desc_index",	"Deeper tuning of USB communications for complex devices");
	addvar(VAR_VALUE, "usb_hid_ep_in",	"Deeper tuning of USB communications for complex devices");
	addvar(VAR_VALUE, "usb_hid_ep_out",	"Deeper tuning of USB communications for complex devices");

	addvar(VAR_VALUE, "usb_request_min_gap_us",
		"Minimum time in microseconds from the end of one USB control request "
		"to the start of the next, for devices that refuse requests sent too "
		"soon (default 0: off)");

	addvar(VAR_VALUE, "usb_interrupt_min_gap_us",
		"Minimum time in microseconds from the end of an interrupt transfer "
		"which delivered data to the start of the next USB control request, "
		"for devices that do not answer requests sent right after one "
		"(default 0: off)");

#if (defined HAVE_LIBUSB_GET_VERSION) && HAVE_LIBUSB_GET_VERSION
# ifdef LIBUSB_API_VERSION
	dstate_setinfo("driver.version.usb", "libusb-%u.%u.%u (API: 0x%08X)", v->major, v->minor, v->micro, (unsigned int)LIBUSB_API_VERSION);
# else  /* no LIBUSB_API_VERSION */
	dstate_setinfo("driver.version.usb", "libusb-%u.%u.%u", v->major, v->minor, v->micro);
# endif /* LIBUSB_API_VERSION */
#else  /* no libusb_get_version() */
	/* Added after libusb 1.0.9, the oldest release configure accepts */
	dstate_setinfo("driver.version.usb", "libusb-1.0 (version unknown, 1.0.9 or older)");
#endif /* HAVE_LIBUSB_GET_VERSION */

	upsdebugx(1, "Using USB implementation: %s", dstate_getinfo("driver.version.usb"));
}

/* invoke matcher against device */
static inline int matches(USBDeviceMatcher_t *matcher, USBDevice_t *device) {
	if (!matcher) {
		return 1;
	}
	return matcher->match_function(device, matcher->privdata);
}

/*! If needed, set the USB alternate interface.
 *
 * In NUT 2.7.2 and earlier, the following call was made unconditionally:
 *   usb_set_altinterface(udev, 0);
 *
 * Although harmless on Linux and *BSD, this extra call prevents old Tripp Lite
 * devices from working on Mac OS X (presumably the OS is already setting
 * altinterface to 0).
 */
static int nut_libusb_set_altinterface(libusb_device_handle *udev)
{
	int altinterface = 0, ret = 0;
	char *alt_string, *endp = NULL;

	if(testvar("usb_set_altinterface")) {
		alt_string = getval("usb_set_altinterface");
		if(alt_string) {
			altinterface = (int)strtol(alt_string, &endp, 10);
			if(endp && !(endp[0] == 0)) {
				upslogx(LOG_WARNING, "%s: '%s' is not a valid number", __func__, alt_string);
			}
			if(altinterface < 0 || altinterface > 255) {
				upslogx(LOG_WARNING, "%s: setting bAlternateInterface to %d will probably not work", __func__, altinterface);
			}
		}
		/* set default interface */
		upsdebugx(2, "%s: calling libusb_set_interface_alt_setting(udev, %d, %d)",
			__func__, usb_subdriver.hid_rep_index, altinterface);
		ret = libusb_set_interface_alt_setting(udev, usb_subdriver.hid_rep_index, altinterface);
		if(ret != 0) {
			upslogx(LOG_WARNING, "%s: libusb_set_interface_alt_setting(udev, %d, %d) returned %d (%s)",
				__func__, usb_subdriver.hid_rep_index, altinterface, ret, libusb_strerror((enum libusb_error)ret) );
		}
		upslogx(LOG_NOTICE, "%s: libusb_set_interface_alt_setting() should not be necessary - "
			"please email the nut-upsdev list with information about your UPS.", __func__);
	} else {
		upsdebugx(3, "%s: skipped libusb_set_interface_alt_setting(udev, %d, 0)",
			__func__, usb_subdriver.hid_rep_index);
	}
	return ret;
}

static void nut_libusb_subdriver_defaults(usb_communication_subdriver_t *subdriver)
{
	if (!getval("usb_config_index"))
		subdriver->usb_config_index = LIBUSB_DEFAULT_CONF_INDEX;
	if (!getval("usb_hid_rep_index"))
		subdriver->hid_rep_index = LIBUSB_DEFAULT_INTERFACE;
	if (!getval("usb_hid_desc_index"))
		subdriver->hid_desc_index = LIBUSB_DEFAULT_DESC_INDEX;
	if (!getval("usb_hid_ep_in"))
		subdriver->hid_ep_in = LIBUSB_DEFAULT_HID_EP_IN;
	if (!getval("usb_hid_ep_out"))
		subdriver->hid_ep_out = LIBUSB_DEFAULT_HID_EP_OUT;
}

/* On success, fill in the curDevice structure and return the report
 * descriptor length. On failure, return -1.
 * Note: When callback is not NULL, the report descriptor will be
 * passed to this function together with the udev and USBDevice_t
 * information. This callback should return a value > 0 if the device
 * is accepted, or < 1 if not. If it isn't accepted, the next device
 * (if any) will be tried, until there are no more devices left.
 */
static int nut_libusb_open(libusb_device_handle **udevp,
	USBDevice_t *curDevice, USBDeviceMatcher_t *matcher,
	int (*callback)(libusb_device_handle *udev,
		USBDevice_t *hd, usb_ctrl_charbuf rdbuf, usb_ctrl_charbufsize rdlen)
	)
{
#if (defined HAVE_LIBUSB_DETACH_KERNEL_DRIVER) || (defined HAVE_LIBUSB_DETACH_KERNEL_DRIVER_NP)
	int retries;
#endif
	/* libusb-1.0 usb_ctrl_charbufsize is uint16_t and we
	 * want the rdlen vars signed - so taking a wider type */
	int32_t rdlen1, rdlen2, rdlens[2]; /* report descriptor length, method 1+2, then an array to iterate them (if both) in chosen order */
	USBDeviceMatcher_t *m;
	libusb_device **devlist = NULL;
	ssize_t	devcount = 0;
	size_t	devnum;
	struct libusb_device_descriptor dev_desc;
	struct libusb_config_descriptor *conf_desc = NULL;
	const struct libusb_interface_descriptor *if_desc;
	libusb_device_handle *udev;
	uint8_t bus_num, device_addr;
#if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
	uint8_t bus_port;
#endif
	int ret, res;
	unsigned char buf[20];
	const unsigned char *p;
	char string[256];
	int i;
	size_t j;
	int count_open_EACCESS = 0;
	int count_open_errors = 0;
	int count_open_attempts = 0;
	int vendor_err = 0;
	int product_err = 0;
	int serial_err = 0;
	int claim_ret = LIBUSB_SUCCESS;
	nut_libusb_established_dev_t raw_usb_identity;

	/* report descriptor */
	unsigned char	rdbuf[MAX_REPORT_SIZE];
	int32_t		rdlen = -1;

	static int	usb_hid_number_opts_parsed = 0;
	if (!usb_hid_number_opts_parsed) {
		const char	*s;
		unsigned short	us = 0;

#include "nut-pragmas-range-checks.h"
		if ((s = getval("usb_config_index"))) {
			if (!str_to_ushort(s, &us, 16) || (us > USB_CTRL_CFGINDEX_MAX)) {
				fatalx(EXIT_FAILURE, "%s: could not parse usb_config_index", __func__);
			}
			usb_subdriver.usb_config_index = (usb_ctrl_cfgindex)us;
		}
		if ((s = getval("usb_hid_rep_index"))) {
			if (!str_to_ushort(s, &us, 16) || (us > USB_CTRL_REPINDEX_MAX)) {
				fatalx(EXIT_FAILURE, "%s: could not parse usb_hid_rep_index", __func__);
			}
			usb_subdriver.hid_rep_index = (usb_ctrl_repindex)us;
		}
		if ((s = getval("usb_hid_desc_index"))) {
			if (!str_to_ushort(s, &us, 16) || (us > USB_CTRL_DESCINDEX_MAX)) {
				fatalx(EXIT_FAILURE, "%s: could not parse usb_hid_desc_index", __func__);
			}
			usb_subdriver.hid_desc_index = (usb_ctrl_descindex)us;
		}
		if ((s = getval("usb_hid_ep_in"))) {
			if (!str_to_ushort(s, &us, 16) || (us > USB_CTRL_ENDPOINT_MAX)) {
				fatalx(EXIT_FAILURE, "%s: could not parse usb_hid_ep_in", __func__);
			}
			usb_subdriver.hid_ep_in = (usb_ctrl_endpoint)us;
		}
		if ((s = getval("usb_hid_ep_out"))) {
			if (!str_to_ushort(s, &us, 16) || (us > USB_CTRL_ENDPOINT_MAX)) {
				fatalx(EXIT_FAILURE, "%s: could not parse usb_hid_ep_out", __func__);
			}
			usb_subdriver.hid_ep_out = (usb_ctrl_endpoint)us;
		}
#include "nut-pragmas-range-checks-end.h"

		if ((s = getval("usb_request_min_gap_us"))) {
			nut_usb_set_request_min_gap(s);
		}
		if ((s = getval("usb_interrupt_min_gap_us"))) {
			nut_usb_set_interrupt_min_gap(s);
		}

		usb_hid_number_opts_parsed = 1;
	}

	/* libusb base init: initialize our explicit context on the first call
	 * here, and register the matching one-shot teardown via atexit. See the
	 * comment near the file-scope declaration of nut_usb_ctx for the design
	 * rationale (avoids the libusb_exit-per-reconnect misuse and the
	 * teardown-deadlock it enables on some firmware).
	 */
	if (!nut_usb_ctx_initialized) {
		if (libusb_init(&nut_usb_ctx) < 0) {
			fatal_with_errno(EXIT_FAILURE, "Failed to init libusb 1.0");
		}
		nut_usb_ctx_initialized = true;
		atexit(nut_libusb_cleanup_atexit);
	}

/* TODO: Find a place for this, from Windows branch made for libusb0.c */
/*
#ifdef WIN32
	struct usb_bus *busses;
	busses = usb_get_busses();
#endif	// WIN32
 */

#ifndef __linux__ /* SUN_LIBUSB (confirmed to work on Solaris and FreeBSD) */
	/* Causes a double free corruption in linux if device is detached! */
	/* nut_libusb_close(*udevp); */
	if (*udevp)
		libusb_close(*udevp);
#endif

	devcount = libusb_get_device_list(nut_usb_ctx, &devlist);
	if (devcount < 0) {
		upsdebugx(1, "%s: libusb_get_device_list failed: %s",
			__func__, libusb_strerror((enum libusb_error)devcount));
		*udevp = NULL;
		return -1;
	}

	for (devnum = 0; (ssize_t)devnum < devcount; devnum++) {
		/* int		if_claimed = 0; */
		libusb_device	*device = devlist[devnum];

		conf_desc = NULL;
		vendor_err = 0;
		product_err = 0;
		serial_err = 0;
		count_open_attempts++;
		libusb_get_device_descriptor(device, &dev_desc);
		upsdebugx(2, "Checking device %" PRIuSIZE " of %" PRIiSIZE " (%04X/%04X)",
			devnum + 1, devcount,
			dev_desc.idVendor, dev_desc.idProduct);

		/* supported vendors are now checked by the supplied matcher */

		/* open the device */
		ret = libusb_open(device, udevp);
		if (ret != 0) {
			upsdebugx(1, "Failed to open device (%04X/%04X), skipping: %s",
				dev_desc.idVendor,
				dev_desc.idProduct,
				libusb_strerror((enum libusb_error)ret));
			count_open_errors++;
			if (ret == LIBUSB_ERROR_ACCESS) {
				count_open_EACCESS++;
			}
			continue;
		}
		udev = *udevp;

		/* collect the identifying information of this
		 * device. Note that this is safe, because
		 * there's no need to claim an interface for
		 * this (and therefore we do not yet need to
		 * detach any kernel drivers). */

		free(curDevice->Vendor);
		free(curDevice->Product);
		free(curDevice->Serial);
		free(curDevice->Bus);
		free(curDevice->Device);
#if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
		free(curDevice->BusPort);
#endif
		memset(curDevice, '\0', sizeof(*curDevice));

		/* Keep the list of items in sync with those matched by
		 * drivers/libusb0.c and tools/nut-scanner/scan_usb.c:
		 */
		bus_num = libusb_get_bus_number(device);
		curDevice->Bus = (char *)malloc(4);
		if (curDevice->Bus == NULL) {
			libusb_free_device_list(devlist, 1);
			fatal_with_errno(EXIT_FAILURE, "Out of memory");
		}
		snprintf(curDevice->Bus, 4, "%03d", bus_num);

		device_addr = libusb_get_device_address(device);
		curDevice->Device = (char *)malloc(4);
		if (curDevice->Device == NULL) {
			libusb_free_device_list(devlist, 1);
			fatal_with_errno(EXIT_FAILURE, "Out of memory");
		}
		if (device_addr > 0) {
			/* 0 means not available, e.g. lack of platform support */
			snprintf(curDevice->Device, 4, "%03d", device_addr);
		} else {
			if (devnum <= 999) {
				/* Log visibly so users know their number discovered
				 * from `lsusb` or `dmesg` (if any) was ignored */
				upsdebugx(0, "%s: invalid libusb device address %" PRIu8 ", "
					"falling back to enumeration order counter %" PRIuSIZE,
					__func__, device_addr, devnum);
				snprintf(curDevice->Device, 4, "%03d", (int)devnum);
			} else {
				upsdebugx(1, "%s: invalid libusb device address %" PRIu8,
					__func__, device_addr);
				free(curDevice->Device);
				curDevice->Device = NULL;
			}
		}

#if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
		bus_port = libusb_get_port_number(device);
		curDevice->BusPort = (char *)malloc(4);
		if (curDevice->BusPort == NULL) {
			libusb_free_device_list(devlist, 1);
			fatal_with_errno(EXIT_FAILURE, "Out of memory");
		}
		if (bus_port > 0) {
			snprintf(curDevice->BusPort, 4, "%03d", bus_port);
		} else {
			upsdebugx(1, "%s: invalid libusb bus number %i",
				__func__, bus_port);
			free(curDevice->BusPort);
			curDevice->BusPort = NULL;
		}
#endif

		curDevice->VendorID = dev_desc.idVendor;
		curDevice->ProductID = dev_desc.idProduct;
		curDevice->bcdDevice = dev_desc.bcdDevice;

		if (dev_desc.iManufacturer) {
			ret = nut_usb_get_string(udev, dev_desc.iManufacturer,
				string, sizeof(string));
			if (ret > 0) {
				curDevice->Vendor = strdup(string);
				if (curDevice->Vendor == NULL) {
					libusb_free_device_list(devlist, 1);
					fatal_with_errno(EXIT_FAILURE, "Out of memory");
				}
			} else {
				if (ret < 0) {
					vendor_err = ret;
				}
				upsdebugx(1, "%s: get Manufacturer string failed", __func__);
			}
		}

		if (dev_desc.iProduct) {
			ret = nut_usb_get_string(udev, dev_desc.iProduct,
				string, sizeof(string));
			if (ret > 0) {
				curDevice->Product = strdup(string);
				if (curDevice->Product == NULL) {
					libusb_free_device_list(devlist, 1);
					fatal_with_errno(EXIT_FAILURE, "Out of memory");
				}
			} else {
				if (ret < 0) {
					product_err = ret;
				}
				upsdebugx(1, "%s: get Product string failed", __func__);
			}
		}

		if (dev_desc.iSerialNumber) {
			ret = nut_usb_get_string(udev, dev_desc.iSerialNumber,
				string, sizeof(string));
			if (ret > 0) {
				curDevice->Serial = strdup(string);
				if (curDevice->Serial == NULL) {
					libusb_free_device_list(devlist, 1);
					fatal_with_errno(EXIT_FAILURE, "Out of memory");
				}
			} else {
				if (ret < 0) {
					serial_err = ret;
				}
				upsdebugx(1, "%s: get Serial Number string failed", __func__);
			}
		}

		upsdebugx(2, "- VendorID: %04x", curDevice->VendorID);
		upsdebugx(2, "- ProductID: %04x", curDevice->ProductID);
		upsdebugx(2, "- Manufacturer: %s", curDevice->Vendor ? curDevice->Vendor : "unknown");
		upsdebugx(2, "- Product: %s", curDevice->Product ? curDevice->Product : "unknown");
		upsdebugx(2, "- Serial Number: %s", curDevice->Serial ? curDevice->Serial : "unknown");
		upsdebugx(2, "- Bus: %s", curDevice->Bus ? curDevice->Bus : "unknown");
#if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
		upsdebugx(2, "- Bus Port: %s", curDevice->BusPort ? curDevice->BusPort : "unknown");
#endif
		upsdebugx(2, "- Device: %s", curDevice->Device ? curDevice->Device : "unknown");
		upsdebugx(2, "- Device release number: %04x", curDevice->bcdDevice);

		/* FIXME: extend to Eaton OEMs (HP, IBM, ...) */
		if ((curDevice->VendorID == 0x463) && (curDevice->bcdDevice == 0x0202)) {
			if (!getval("usb_hid_desc_index"))
				usb_subdriver.hid_desc_index = 1;
		}

		upsdebugx(2, "Trying to match device");
		for (m = matcher; m; m=m->next) {
			ret = matches(m, curDevice);
			if (ret==0) {
				if (!callback
				&&  nut_usb_is_reconnect_reset_context()
				&&  nut_libusb_matches_established_device(device, &dev_desc)
				&&  nut_libusb_established_strings_stalled(curDevice, vendor_err, product_err, serial_err)
				&&  nut_usb_reset_cooldown_ready()
				) {
					claim_ret = nut_libusb_probe_claim_for_reset(udev);
					if (claim_ret == LIBUSB_SUCCESS
					||  nut_libusb_is_recoverable_reset_error(claim_ret)
					) {
						upslogx(LOG_NOTICE,
							"Previously opened USB device [%04x:%04x] failed string reads on reconnect, attempting USB reset",
							curDevice->VendorID, curDevice->ProductID);
						if (!nut_usb_try_reset_and_close(udevp)) {
							goto next_device;
						}
						udev = NULL;
						nut_libusb_subdriver_defaults(&usb_subdriver);
						libusb_free_device_list(devlist, 1);
						return -1;
					}
					upsdebugx(2,
						"Previously opened USB device [%04x:%04x] failed string reads on reconnect; skipping reset (claim=%s)",
						curDevice->VendorID, curDevice->ProductID,
						libusb_strerror((enum libusb_error)claim_ret));
				}
				upsdebugx(2, "Device does not match - skipping");
				goto next_device;
			} else if (ret==-1) {
				libusb_free_device_list(devlist, 1);
				fatal_with_errno(EXIT_FAILURE, "matcher");
#ifndef HAVE___ATTRIBUTE__NORETURN
# if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunreachable-code"
# endif
				goto next_device;
# if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE)
#  pragma GCC diagnostic pop
# endif
#endif
			} else if (ret==-2) {
				upsdebugx(2, "matcher: unspecified error");
				goto next_device;
			}
		}

		/* If we got here, none of the matchers said
		 * that the device is not what we want. */
		upsdebugx(2, "Device matches");

		if (!callback
		&&  nut_usb_is_reconnect_reset_context()
		&&  established_dev.valid
		&&  !established_dev.has_serial
		&&  !testvar("allow_duplicates")
		&&  !nut_libusb_matches_established_device(device, &dev_desc)
		&&  nut_libusb_established_device_present(devlist, devcount)
		) {
			upsdebugx(2, "Skipping ambiguous serial-less device [%04x:%04x] while established device is still present",
				curDevice->VendorID, curDevice->ProductID);
			goto next_device;
		}

		nut_libusb_snapshot_raw_usb_identity(&raw_usb_identity, device, &dev_desc, curDevice);

		upsdebugx(2, "Reading configuration descriptor %d of %d",
			usb_subdriver.usb_config_index+1, dev_desc.bNumConfigurations);
		ret = libusb_get_config_descriptor(device,
			(uint8_t)usb_subdriver.usb_config_index,
			&conf_desc);
		/*ret = libusb_get_active_config_descriptor(device, &conf_desc);*/
		if (ret < 0) {
			conf_desc = NULL;
			upsdebugx(2, "result: %i (%s)",
				ret, libusb_strerror((enum libusb_error)ret));
		}

		/* Now we have matched the device we wanted. Claim it. */

#if defined(HAVE_LIBUSB_KERNEL_DRIVER_ACTIVE) && defined(HAVE_LIBUSB_SET_AUTO_DETACH_KERNEL_DRIVER)
		/* Due to the way FreeBSD implements libusb_set_auto_detach_kernel_driver(),
		 * check to see if the kernel driver is active before setting
		 * the auto-detach flag. Otherwise, libusb_claim_interface()
		 * with the auto-detach flag only works if the driver is
		 * running as root.
		 *
		 * Is the kernel driver active? Consider the unimplemented
		 * return code to be equivalent to inactive here.
		 */
		if((ret = libusb_kernel_driver_active(udev, usb_subdriver.hid_rep_index)) == 1) {
			upsdebugx(3, "libusb_kernel_driver_active() returned 1 (driver active)");
			/* Try the auto-detach kernel driver method.
			 * This function is not available on FreeBSD 10.1-10.3 */
			if ((ret = libusb_set_auto_detach_kernel_driver (udev, 1)) != LIBUSB_SUCCESS) {
				upsdebugx(1, "failed to set kernel driver auto-detach "
					"driver flag for USB device: %s",
					libusb_strerror((enum libusb_error)ret));
			} else {
				upsdebugx(2, "successfully set kernel driver auto-detach flag");
			}
		} else {
			upsdebugx(3, "libusb_kernel_driver_active() returned %d: %s",
				ret, libusb_strerror((enum libusb_error)ret));
		}
#endif

#if (defined HAVE_LIBUSB_DETACH_KERNEL_DRIVER) || (defined HAVE_LIBUSB_DETACH_KERNEL_DRIVER_NP)
		/* Then, try the explicit detach method.
		 * This function is available on FreeBSD 10.1-10.3 */
# ifdef WIN32
		/* TODO: Align with libusb1 - initially from Windows branch made against libusb0 */
		libusb_set_configuration(udev, 1);
# endif	/* WIN32 */

		retries = 3;
		while ((claim_ret = libusb_claim_interface(udev, usb_subdriver.hid_rep_index)) != LIBUSB_SUCCESS) {
			upsdebugx(2, "failed to claim USB device: %s",
				libusb_strerror((enum libusb_error)claim_ret));

			if (claim_ret == LIBUSB_ERROR_BUSY && testvar("allow_duplicates")) {
				upsdebugx(2, "Configured to allow_duplicates so looking for another similar device");
				goto next_device;
			}

# ifdef HAVE_LIBUSB_DETACH_KERNEL_DRIVER
			if ((ret = libusb_detach_kernel_driver(udev, usb_subdriver.hid_rep_index)) != LIBUSB_SUCCESS) {
# else /* if defined HAVE_LIBUSB_DETACH_KERNEL_DRIVER_NP) */
			if ((ret = libusb_detach_kernel_driver_np(udev, usb_subdriver.hid_rep_index)) != LIBUSB_SUCCESS) {
# endif
				if (ret == LIBUSB_ERROR_NOT_FOUND) {
					/* logged as "Entity not found" if this persists */
					upsdebugx(2, "Kernel driver already detached");
				} else {
					upsdebugx(1, "failed to detach kernel driver from USB device: %s",
						libusb_strerror((enum libusb_error)ret));
				}
			} else {
				upsdebugx(2, "detached kernel driver from USB device...");
			}

			if (retries-- > 0) {
				continue;
			}

			if (nut_libusb_handle_reconnect_claim_failure(
				device, &dev_desc, curDevice, udevp, &conf_desc,
				devlist, (callback == NULL), claim_ret)
			) {
				udev = NULL;
				return -1;
			}

			if (conf_desc) {
				libusb_free_config_descriptor(conf_desc);
				conf_desc = NULL;
			}
			libusb_free_device_list(devlist, 1);
			fatalx(EXIT_FAILURE,
				"Can't claim USB device [%04x:%04x]@%d/%d/%d: %s",
				curDevice->VendorID, curDevice->ProductID,
				usb_subdriver.usb_config_index,
				usb_subdriver.hid_rep_index,
				usb_subdriver.hid_desc_index,
				libusb_strerror((enum libusb_error)claim_ret));
		}
#else
		if ((claim_ret = libusb_claim_interface(udev, usb_subdriver.hid_rep_index)) != LIBUSB_SUCCESS ) {
			if (claim_ret == LIBUSB_ERROR_BUSY && testvar("allow_duplicates")) {
				upsdebugx(2, "Configured to allow_duplicates so looking for another similar device");
				goto next_device;
			}

			if (nut_libusb_handle_reconnect_claim_failure(
				device, &dev_desc, curDevice, udevp, &conf_desc,
				devlist, (callback == NULL), claim_ret)
			) {
				udev = NULL;
				return -1;
			}

			if (conf_desc) {
				libusb_free_config_descriptor(conf_desc);
				conf_desc = NULL;
			}
			libusb_free_device_list(devlist, 1);
			fatalx(EXIT_FAILURE,
				"Can't claim USB device [%04x:%04x]@%d/%d/%d: %s",
				curDevice->VendorID, curDevice->ProductID,
				usb_subdriver.usb_config_index,
				usb_subdriver.hid_rep_index,
				usb_subdriver.hid_desc_index,
				libusb_strerror((enum libusb_error)claim_ret));
		}
#endif
		/* if_claimed = 1; */
		upsdebugx(2, "Claimed interface %d successfully",
			usb_subdriver.hid_rep_index);

		nut_libusb_set_altinterface(udev);

		/* Did the driver provide a callback method for any further
		 * device acceptance checks (e.g. when same ID is supported
		 * by several sub-drivers, differing by vendor/model strings)?
		 */
		if (!callback) {
			established_dev = raw_usb_identity;
			if (conf_desc) {
				libusb_free_config_descriptor(conf_desc);
				conf_desc = NULL;
			}
			libusb_free_device_list(devlist, 1);
			return 1;
		}

		if (!conf_desc) { /* ?? this should never happen */
			upsdebugx(2, "  Couldn't retrieve config descriptor [%04x:%04x]@%d",
				curDevice->VendorID, curDevice->ProductID,
				usb_subdriver.usb_config_index
			);
			goto next_device;
		}

		rdlen1 = -1;
		rdlen2 = -1;

		/* Get HID descriptor */

		/* FIRST METHOD: ask for HID descriptor directly. */
		/* libusb0: USB_ENDPOINT_IN + 1 */
		res = nut_usb_control_transfer_with_gap(udev,
			LIBUSB_ENDPOINT_IN|LIBUSB_REQUEST_TYPE_STANDARD|LIBUSB_RECIPIENT_INTERFACE,
			LIBUSB_REQUEST_GET_DESCRIPTOR,
			(LIBUSB_DT_HID << 8) + usb_subdriver.hid_desc_index,
			usb_subdriver.hid_rep_index,
			buf, 0x9, USB_TIMEOUT);

		if (res < 0) {
			upsdebugx(2, "Unable to get HID descriptor (%s)",
				libusb_strerror((enum libusb_error)res));
		} else if (res < 9) {
			upsdebugx(2, "HID descriptor too short (expected %d, got %d)", 9, res);
		} else {
			upsdebugx(2, "Retrieved HID descriptor (expected %d, got %d)", 9, res);
			upsdebug_hex(3, "HID descriptor, method 1", buf, 9);

			rdlen1 = ((uint8_t)buf[7]) | (((uint8_t)buf[8]) << 8);
		}

		if (rdlen1 < -1) {
			upsdebugx(2, "Warning: HID descriptor, method 1 failed");
		}
		upsdebugx(3, "HID descriptor length (method 1) %" PRIi32, rdlen1);

		/* SECOND METHOD: find HID descriptor among "extra" bytes of
		 * interface descriptor, i.e., bytes tucked onto the end of
		 * descriptor 2. */

		/* Note: on some broken UPS's (e.g. Tripp Lite Smart1000LCD),
		 * only this second method gives the correct result */

		/* for now, we always assume configuration 0, interface 0,
		 * altsetting 0, as above. */

		if_desc = &(conf_desc->interface[usb_subdriver.hid_rep_index].altsetting[0]);
		for (i = 0; i < if_desc->extra_length; i += if_desc->extra[i]) {
			upsdebugx(4, "i=%d, extra[i]=%02x, extra[i+1]=%02x", i,
				if_desc->extra[i], if_desc->extra[i+1]);
			if (i+9 <= if_desc->extra_length && if_desc->extra[i] >= 9 && if_desc->extra[i+1] == 0x21) {
				p = &if_desc->extra[i];
				upsdebug_hex(3, "HID descriptor, method 2", p, 9);
				rdlen2 = ((uint8_t)p[7]) | (((uint8_t)p[8]) << 8);
				break;
			}
		}

		/* we can now free the config descriptor */
		libusb_free_config_descriptor(conf_desc);
		conf_desc = NULL;

		if (rdlen2 < -1) {
			upsdebugx(2, "Warning: HID descriptor, method 2 failed");
		}
		upsdebugx(3, "HID descriptor length (method 2) %" PRIi32, rdlen2);

		/* when available, always choose the second value, as it
		 * seems to be more reliable (it is the one reported e.g. by
		 * lsusb). Note: if the need arises, can change this to use
		 * the maximum of the two values instead. */
		if ((curDevice->VendorID == 0x463) && (curDevice->bcdDevice == 0x0202)) {
			upsdebugx(1, "Eaton device v2.02. Using full report descriptor");
			rdlens[0] = rdlen1;
			rdlens[1] = rdlen2;
		}
		else if ((curDevice->VendorID == 0x3746) && (curDevice->ProductID == 0xffff)
			&& (rdlen1 != rdlen2)) {
			upsdebugx(1, "EcoFlow device. Trying longer report descriptor first");
			rdlens[0] = rdlen1 > rdlen2 ? rdlen1 : rdlen2;
			rdlens[1] = rdlen1 > rdlen2 ? rdlen2 : rdlen1;
		}
		else {
			rdlens[0] = rdlen2 >= 0 ? rdlen2 : rdlen1;
			rdlens[1] = rdlen2 >= 0 ? rdlen1 : rdlen2;
		}

		if (rdlen1 < 0 && rdlen2 < 0) {
			upsdebugx(2, "Unable to retrieve any HID descriptor");
			goto next_device;
		}
		if (rdlen1 >= 0 && rdlen2 >= 0 && rdlen1 != rdlen2) {
			upsdebugx(2, "Warning: two different HID descriptors retrieved "
				"(Reportlen = %" PRIi32 " vs. %" PRIi32 ")",
				rdlen1, rdlen2);
		} else {
			if (rdlen1 == rdlen2) {
				rdlens[1] = -1;
			}
		}

		for (j = 0; j < SIZEOF_ARRAY(rdlens); j++) {
			rdlen = rdlens[j];
			if (rdlen < 0)
				continue;

			upsdebugx(2, "Trying HID descriptor length %" PRIi32, rdlen);

			if (rdlen > (int)sizeof(rdbuf)) {
				upsdebugx(2, "HID descriptor too long %" PRIi32 " (max %d)",
					rdlen, (int)sizeof(rdbuf));
				continue;
			}

#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic push
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS
# pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-constant-out-of-range-compare"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-unsigned-zero-compare"
#endif
			if ((uintmax_t)rdlen > UINT16_MAX) {
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic pop
#endif
				upsdebugx(2, "HID descriptor too long %" PRIi32
					" (max %" PRIuMAX ")",
					rdlen, (uintmax_t)UINT16_MAX);
				continue;
			}

			/* libusb0: USB_ENDPOINT_IN + 1 */
			res = nut_usb_control_transfer_with_gap(udev,
				LIBUSB_ENDPOINT_IN|LIBUSB_REQUEST_TYPE_STANDARD|LIBUSB_RECIPIENT_INTERFACE,
				LIBUSB_REQUEST_GET_DESCRIPTOR,
				(LIBUSB_DT_REPORT << 8) + usb_subdriver.hid_desc_index,
				usb_subdriver.hid_rep_index,
				rdbuf, (uint16_t)rdlen, USB_TIMEOUT);

			if (res < 0)
			{
				upsdebug_with_errno(2, "Unable to get Report descriptor");
				continue;
			}

			if (res < rdlen)
			{
#ifndef WIN32
				upsdebugx(2, "Warning: report descriptor too short "
					"(expected %" PRIi32 ", got %d)", rdlen, res);
#else	/* WIN32 */
				/* https://github.com/networkupstools/nut/issues/1690#issuecomment-1455206002 */
				upsdebugx(0, "Warning: report descriptor too short "
					"(expected %" PRIi32 ", got %d)", rdlen, res);
				upsdebugx(0, "Please check your Windows Device Manager: "
					"perhaps the UPS was recognized by default OS\n"
					"driver such as HID UPS Battery (hidbatt.sys, "
					"hidusb.sys or similar). It could have been\n"
					"\"restored\" by Windows Update. You can try "
					"https://zadig.akeo.ie/ to handle it with\n"
					"WinUSB (preferred) or libusbK.sys.");
#endif	/* WIN32 */
				rdlen = res; /* correct rdlen if necessary */
			}

			if (rdlen < USB_CTRL_CHARBUFSIZE_MIN
			||  (uintmax_t)rdlen > (uintmax_t)USB_CTRL_CHARBUFSIZE_MAX
			) {
				upsdebugx(2,
					"Report descriptor length is out of range on this device: "
					"should be %" PRIdMAX " < %" PRIi32 " < %" PRIuMAX,
						(intmax_t)USB_CTRL_CHARBUFSIZE_MIN, rdlen,
						(uintmax_t)USB_CTRL_CHARBUFSIZE_MAX);
				goto next_device;
			}

			res = callback(udev, curDevice, rdbuf, (usb_ctrl_charbufsize)rdlen);
			if (res < 1) {
				upsdebugx(2, "Caller doesn't like this device");
				continue;
			}

			/* We found it... or at least something that did not complain */
			break;
		}

		if (j >= SIZEOF_ARRAY(rdlens)) {
			/* Ended the loop without success */
			goto next_device;
		}

		upsdebugx(2, "Report descriptor retrieved (Reportlen = %" PRIi32 ")",
			rdlen);
		upsdebugx(2, "Found HID device");

		upsdebugx(3, "Using default, detected or customized USB HID numbers: "
			"usb_config_index=%d usb_hid_rep_index=%d "
			"usb_hid_desc_index=%d "
			"usb_hid_ep_in=%d usb_hid_ep_out=%d",
			usb_subdriver.usb_config_index,
			usb_subdriver.hid_rep_index,
			usb_subdriver.hid_desc_index,
			usb_subdriver.hid_ep_in,
			usb_subdriver.hid_ep_out
			);

		established_dev = raw_usb_identity;
		fflush(stdout);
		libusb_free_device_list(devlist, 1);

		return rdlen;

		next_device:
			/* usb_release_interface() sometimes blocks and goes
			into uninterruptible sleep.  So don't do it. */
			/* if (if_claimed)
				libusb_release_interface(udev, usb_subdriver.hid_rep_index); */
			libusb_close(udev);
			/* reset any parameters modified by unmatched drivers back to defaults */
			nut_libusb_subdriver_defaults(&usb_subdriver);
	}

	/* If we got here, we did not return a successfully chosen device above */
	*udevp = NULL;
	libusb_free_device_list(devlist, 1);
	upsdebugx(2, "libusb1: No appropriate HID device found");
	fflush(stdout);

	if (devcount < 1 || count_open_attempts == 0) {
		upslogx(LOG_WARNING,
			"libusb1: Could not open any HID devices: "
			"no USB buses (or devices) found");
	}
	else
	if (count_open_errors > 0
	&&  count_open_errors == count_open_EACCESS
	) {
		upslogx(LOG_WARNING,
			"libusb1: Could not open any HID devices: "
			"insufficient permissions on everything");
		if (count_open_attempts > count_open_errors) {
			upslogx(LOG_WARNING,
				"libusb1: except %d devices "
				"tried but not matching the "
				"requested criteria",
				count_open_attempts - count_open_errors);
		}
		suggest_NDE_conflict();
		/* FIXME: Wiki names are inherently volatile;
		 * maybe keep a more persistent copy in the
		 * NUT-website with some knowledge-base ID? */
		upsdebugx(1, "For more ideas, please check a NUT GitHub Wiki page named like "
			"https://github.com/networkupstools/nut/wiki/%%22Insufficient-permissions%%22-when-starting-USB-drivers");
	}

#ifdef WIN32
	upsdebugx(0, "Please check your Windows Device Manager: "
		"perhaps the UPS was recognized by default OS\n"
		"driver such as HID UPS Battery (hidbatt.sys, "
		"hidusb.sys or similar). It could have been\n"
		"\"restored\" by Windows Update. You can try "
		"https://zadig.akeo.ie/ to handle it with\n"
		"WinUSB (preferred) or libusbK.sys.");
#endif	/* WIN32 */

	return -1;
}

/*
 * Error handler for usb_get/set_* functions. Return value > 0 success,
 * 0 unknown or temporary failure (ignored), < 0 permanent failure (reconnect)
 */
static int nut_libusb_strerror(const int ret, const char *desc)
{
	if (ret > 0) {
		return ret;
	}

	switch(ret)
	{
#if 0
	/* FIXME: not sure how to map these ones! */
	case LIBUSB_ERROR_INVALID_PARAM: /** Invalid parameter */
	/** System call interrupted (perhaps due to signal) */
	case LIBUSB_ERROR_INTERRUPTED:
	/** Insufficient memory */
	case LIBUSB_ERROR_NO_MEM:
#endif

	case LIBUSB_ERROR_BUSY:	     /** Resource busy */
	case LIBUSB_ERROR_NO_DEVICE: /** No such device (it may have been disconnected) */
	case LIBUSB_ERROR_ACCESS:    /** Access denied (insufficient permissions) */
	case LIBUSB_ERROR_IO:        /** Input/output error */
	case LIBUSB_ERROR_NOT_FOUND: /** Entity not found */
	case LIBUSB_ERROR_PIPE:	     /** Pipe error */
	/** Operation not supported or unimplemented on this platform */
	case LIBUSB_ERROR_NOT_SUPPORTED:
		upslogx(LOG_DEBUG, "%s: %s", desc, libusb_strerror((enum libusb_error)ret));
		return ret;

	case LIBUSB_ERROR_TIMEOUT:	 /** Operation timed out */
		upsdebugx(2, "%s: Connection timed out", desc);
		return 0;

#ifndef WIN32
	case LIBUSB_ERROR_OVERFLOW:	 /** Overflow */
# ifdef EPROTO
/* FIXME: not sure how to map this one! */
	case -EPROTO:	/* Protocol error */
# endif
		upsdebugx(2, "%s: %s", desc, libusb_strerror((enum libusb_error)ret));
		return 0;
#endif	/* !WIN32 */

	case LIBUSB_SUCCESS:         /** TOTHINK: Should this be quiet? */
	case LIBUSB_ERROR_OTHER:     /** Other error */
	default:                     /** Undetermined, log only */
		upslogx(LOG_DEBUG, "%s: %s", desc, libusb_strerror((enum libusb_error)ret));
		return 0;
	}
}

/* return the report of ID=type in report
 * return -1 on failure, report length on success
 */

/* Expected evaluated types for the API:
 * static int nut_libusb_get_report(libusb_device_handle *udev,
 *	int ReportId, unsigned char *raw_buf, int ReportSize)
 */
static int nut_libusb_get_report(
	libusb_device_handle *udev,
	usb_ctrl_repindex ReportId,
	usb_ctrl_charbuf raw_buf,
	usb_ctrl_charbufsize ReportSize)
{
	int	ret;

	upsdebugx(4, "Entering libusb_get_report");

#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic push
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS
# pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-constant-out-of-range-compare"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-unsigned-zero-compare"
#endif
	if (!udev
	|| ReportId < 0 || (uintmax_t)ReportId > UINT16_MAX
	|| ReportSize < 0 || (uintmax_t)ReportSize > UINT16_MAX
	) {
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic pop
#endif
		return 0;
	}

	/* libusb0: USB_ENDPOINT_IN + USB_TYPE_CLASS + USB_RECIP_INTERFACE */
	ret = nut_usb_control_transfer_with_gap(udev,
		LIBUSB_ENDPOINT_IN|LIBUSB_REQUEST_TYPE_CLASS|LIBUSB_RECIPIENT_INTERFACE,
		0x01, /* HID_REPORT_GET */
		(uint16_t)ReportId + (0x03<<8), /* HID_REPORT_TYPE_FEATURE */
		usb_subdriver.hid_rep_index,
		raw_buf, (uint16_t)ReportSize, USB_TIMEOUT);

	/* Ignore "protocol stall" (for unsupported request) on control endpoint */
	if (ret == LIBUSB_ERROR_PIPE) {
		return 0;
	}

	return nut_libusb_strerror(ret, __func__);
}

/* Expected evaluated types for the API:
 * static int nut_libusb_set_report(libusb_device_handle *udev,
 *	int ReportId, unsigned char *raw_buf, int ReportSize)
 */
static int nut_libusb_set_report(
	libusb_device_handle *udev,
	usb_ctrl_repindex ReportId,
	usb_ctrl_charbuf raw_buf,
	usb_ctrl_charbufsize ReportSize)
{
	int	ret;

#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic push
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS
# pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-constant-out-of-range-compare"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-unsigned-zero-compare"
#endif
	if (!udev
	|| ReportId < 0 || (uintmax_t)ReportId > UINT16_MAX
	|| ReportSize < 0 || (uintmax_t)ReportSize > UINT16_MAX
	) {
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic pop
#endif
		return 0;
	}

	/* libusb0: USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE */
	ret = nut_usb_control_transfer_with_gap(udev,
		LIBUSB_ENDPOINT_OUT|LIBUSB_REQUEST_TYPE_CLASS|LIBUSB_RECIPIENT_INTERFACE,
		0x09, /* HID_REPORT_SET = 0x09*/
		(uint16_t)ReportId + (0x03<<8), /* HID_REPORT_TYPE_FEATURE */
		usb_subdriver.hid_rep_index,
		raw_buf, (uint16_t)ReportSize, USB_TIMEOUT);

	/* Ignore "protocol stall" (for unsupported request) on control endpoint */
	if (ret == LIBUSB_ERROR_PIPE) {
		return 0;
	}

	return nut_libusb_strerror(ret, __func__);
}

/* Send a HID Output report (type 2), keeping Feature-report writes above
 * separate from this transport operation. */
static int nut_libusb_set_output_report(
	libusb_device_handle *udev,
	usb_ctrl_repindex ReportId,
	usb_ctrl_charbuf raw_buf,
	usb_ctrl_charbufsize ReportSize)
{
	int ret;

#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic push
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS
# pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-constant-out-of-range-compare"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-unsigned-zero-compare"
#endif
	if (!udev
	|| ReportId < 0 || (uintmax_t)ReportId > UINT16_MAX
	|| ReportSize < 0 || (uintmax_t)ReportSize > UINT16_MAX
	) {
		return 0;
	}

	/* libusb0: USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE */
	ret = libusb_control_transfer(udev,
		LIBUSB_ENDPOINT_OUT|LIBUSB_REQUEST_TYPE_CLASS|LIBUSB_RECIPIENT_INTERFACE,
		0x09, /* HID_REPORT_SET = 0x09 */
		(uint16_t)ReportId + (0x02<<8), /* HID_REPORT_TYPE_OUTPUT */
		usb_subdriver.hid_rep_index,
		raw_buf, (uint16_t)ReportSize, USB_TIMEOUT);

#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic pop
#endif

	if (ret == LIBUSB_ERROR_PIPE) {
		return 0;
	}

	return nut_libusb_strerror(ret, __func__);
}

/* Expected evaluated types for the API:
 * static int nut_libusb_get_string(libusb_device_handle *udev,
 *	uint8_t StringIdx, unsigned char *buf, uint16_t buflen)
 */
static int nut_libusb_get_string(
	libusb_device_handle *udev,
	usb_ctrl_strindex StringIdx,
	char *buf,
	usb_ctrl_charbufsize buflen)
{
	int ret;

	if (!udev || StringIdx < 1 || buflen < 1) {
		return -1;
	}

	ret = nut_usb_get_string(udev, (uint8_t)StringIdx,
		buf, (int)buflen);

	/** 0 can be seen as an empty string, or as LIBUSB_SUCCESS for
	 * logging below - also tends to happen */
	if (ret == 0) {
		size_t len = strlen(buf);
		upsdebugx(2, "%s: nut_usb_get_string() returned "
			"0 (might be just LIBUSB_SUCCESS code), "
			"actual buf length is %" PRIuSIZE, __func__, len);
		/* if (len) */
			return len;
		/* else may log "nut_libusb_get_string: Success" and return 0 below */
	}

	return nut_libusb_strerror(ret, __func__);
}

/* Expected evaluated types for the API:
 * static int nut_libusb_get_interrupt(libusb_device_handle *udev,
 *	unsigned char *buf, int bufsize, int timeout)
 */
static int nut_libusb_get_interrupt(
	libusb_device_handle *udev,
	usb_ctrl_charbuf buf,
	usb_ctrl_charbufsize bufsize,
	usb_ctrl_timeout_msec timeout)
{
	int ret, tmpbufsize;

#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic push
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS
# pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-constant-out-of-range-compare"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-unsigned-zero-compare"
#endif
	if (!udev
	||  bufsize < 0 || (uintmax_t)bufsize > (uintmax_t)INT_MAX
	) {
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_UNSIGNED_ZERO_COMPARE) )
# pragma GCC diagnostic pop
#endif
		return -1;
	}

	/* NOTE: With all the fuss about word sized arguments,
	 * the libusb_interrupt_transfer() lengths are about ints:
	 * int LIBUSB_CALL libusb_interrupt_transfer(libusb_device_handle *dev_handle,
	 *	unsigned char endpoint, unsigned char *data, int length,
	 *	int *actual_length, unsigned int timeout);
	 */
	tmpbufsize = (int)bufsize;

	/* FIXME: hardcoded interrupt EP => need to get EP descr for IF descr */
	/* ret = libusb_interrupt_transfer(udev, 0x81, buf, bufsize, &bufsize, timeout); */
	/* libusb0: ret = usb_interrupt_read(udev, USB_ENDPOINT_IN + usb_subdriver.hid_ep_in, (char *)buf, bufsize, timeout); */
	/* Interrupt EP is LIBUSB_ENDPOINT_IN with offset defined in hid_ep_in, which is 0 by default, unless overridden in subdriver. */
	ret = libusb_interrupt_transfer(udev,
		LIBUSB_ENDPOINT_IN + usb_subdriver.hid_ep_in,
		(unsigned char *)buf, tmpbufsize, &tmpbufsize, timeout);

	if (ret == LIBUSB_SUCCESS && tmpbufsize > 0) {
		nut_usb_interrupt_done();
	}

	/* Clear stall condition */
	if (ret == LIBUSB_ERROR_PIPE) {
		ret = libusb_clear_halt(udev, 0x81);
	}

	/* In case of success, return the operation size, as done with libusb 0.1 */
	if (ret == LIBUSB_SUCCESS) {
		if (tmpbufsize < 0
		||  (uintmax_t)tmpbufsize > (uintmax_t)USB_CTRL_CHARBUFSIZE_MAX
		) {
			return -1;
		}
		ret = (usb_ctrl_charbufsize)tmpbufsize;
	}

	return nut_libusb_strerror(ret, __func__);
}

int nut_usb_try_reset_and_close(libusb_device_handle **udevp)
{
	int	ret;

	if (!udevp || !*udevp || !nut_usb_reset_cooldown_ready()) {
		return 0;
	}

	ret = libusb_reset_device(*udevp);
	if (ret == LIBUSB_SUCCESS) {
		upslogx(LOG_INFO, "%s: USB device reset succeeded", __func__);
		nut_usb_record_reset_done();
		nut_usb_mark_reset_pending_settle();
	} else if (ret == LIBUSB_ERROR_NOT_FOUND) {
		upslogx(LOG_INFO,
			"%s: USB device handle no longer valid after reset; "
			"device must be reopened (%s)",
			__func__, libusb_strerror((enum libusb_error)ret));
		nut_usb_record_reset_done();
		nut_usb_mark_reset_pending_settle();
	} else if (ret == LIBUSB_ERROR_NO_DEVICE) {
		upslogx(LOG_WARNING,
			"%s: USB device disappeared during reset (%s)",
			__func__, libusb_strerror((enum libusb_error)ret));
	} else {
		upslogx(LOG_WARNING, "%s: libusb_reset_device failed: %s",
			__func__, libusb_strerror((enum libusb_error)ret));
		nut_usb_record_reset_done();
	}

	nut_libusb_close(*udevp);
	*udevp = NULL;
	return 1;
}

static void nut_libusb_close(libusb_device_handle *udev)
{
	if (!udev) {
		return;
	}

	/* usb_release_interface() sometimes blocks and goes
	 * into uninterruptible sleep.  So don't do it.
	 */
	/* libusb_release_interface(udev, usb_subdriver.hid_rep_index); */
	libusb_close(udev);
	/* libusb_exit() is no longer called here. The libusb context is owned
	 * by nut_libusb_open() and released exactly once at process shutdown
	 * via the atexit handler; calling it per-close was a longstanding
	 * misuse that deadlocked on orphaned URBs after a device reset or
	 * disconnect (NUT #598). See the comment near nut_usb_ctx above.
	 */
}

usb_communication_subdriver_t usb_subdriver = {
	USB_DRIVER_NAME,
	USB_DRIVER_VERSION,
	nut_libusb_open,
	nut_libusb_close,
	nut_libusb_get_report,
	nut_libusb_set_report,
	nut_libusb_set_output_report,
	nut_libusb_get_string,
	nut_libusb_get_interrupt,
	LIBUSB_DEFAULT_CONF_INDEX,
	LIBUSB_DEFAULT_INTERFACE,
	LIBUSB_DEFAULT_DESC_INDEX,
	LIBUSB_DEFAULT_HID_EP_IN,
	LIBUSB_DEFAULT_HID_EP_OUT
};
