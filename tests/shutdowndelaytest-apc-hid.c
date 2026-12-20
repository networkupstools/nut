/* shutdowndelaytest-apc-hid - check APC Back-UPS shutdown delay resolution
 * (apc_shutdown_delay_nuf) and active shutdown timer overlay (apc_updateinfo)
 * in drivers/apc-hid.c.
 *
 * Modelled on tests/getexponenttest-belkin-hid.c and
 * tests/fixreportdesctest-tripplite-hid.c.
 *
 * Copyright (C)
 *      2026        Jared Van Bortel <jared@jared.tel>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include "nut_stdint.h"
#include "nut_float.h"
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common.h"

/* Dummy here */
#include "nut_libusb.h"
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP_BESIDEFUNC) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_MISSING_FIELD_INITIALIZERS_BESIDEFUNC) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_MISSING_BRACES_BESIDEFUNC) )
#pragma GCC diagnostic push
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_MISSING_FIELD_INITIALIZERS_BESIDEFUNC
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_MISSING_BRACES_BESIDEFUNC
#pragma GCC diagnostic ignored "-Wmissing-braces"
#endif
usb_communication_subdriver_t	usb_subdriver = {0};
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP_BESIDEFUNC) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_MISSING_FIELD_INITIALIZERS_BESIDEFUNC) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_MISSING_BRACES_BESIDEFUNC) )
#pragma GCC diagnostic pop
#endif

#include "apc-hid.c"
/* from drivers/apc-hid.c we test:
static double apc_shutdown_delay_nuf(const char *value);
static void apc_updateinfo(void);
 */

/* Globals and lookup tables owned by usbhid-ups.c / main.c / libhid.c in a
 * real build; referenced by apc-hid.c's mapping tables and callbacks. */
hid_dev_handle_t udev = HID_DEV_HANDLE_CLOSED;
time_t poll_interval = 2;
bool_t use_interrupt_pipe = TRUE;
size_t max_report_size = 0;
extern int disable_fix_report_desc;
int disable_fix_report_desc = 0;

usage_lkp_t hid_usage_lkp[] = { { NULL, 0 } };
info_lkp_t beeper_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t charging_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t date_conversion[] = { { 0, NULL, NULL, NULL } };
info_lkp_t discharging_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t kelvin_celsius_conversion[] = { { 0, NULL, NULL, NULL } };
info_lkp_t lowbatt_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t nobattery_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t online_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t overload_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t replacebatt_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t shutdownimm_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t stringid_conversion[] = { { 0, NULL, NULL, NULL } };
info_lkp_t test_read_info[] = { { 0, NULL, NULL, NULL } };
info_lkp_t timelimitexpired_info[] = { { 0, NULL, NULL, NULL } };

int is_usb_device_supported(usb_device_id_t *usb_device_id_list, USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(usb_device_id_list);
	NUT_UNUSED_VARIABLE(device);
	return -1;
}

void possibly_supported(const char *mfr, HIDDevice_t *hd)
{
	NUT_UNUSED_VARIABLE(mfr);
	NUT_UNUSED_VARIABLE(hd);
}

HIDData_t *FindObject_with_ID_Node(HIDDesc_t *pDesc_arg, uint8_t ReportID, HIDNode_t Node)
{
	NUT_UNUSED_VARIABLE(pDesc_arg);
	NUT_UNUSED_VARIABLE(ReportID);
	NUT_UNUSED_VARIABLE(Node);
	return NULL;
}

/* Controllable test doubles for driver state, config options, and HID reads */
static char mock_offdelay[64];
static int mock_offdelay_set = 0;

static char mock_delay_shutdown[64];
static int mock_delay_shutdown_set = 0;

static char mock_timer_shutdown[64];
static int mock_timer_shutdown_set = 0;

static HIDData_t mock_apc_hiddata;
static int mock_apc_present = 1;
static int mock_hid_ret = 1;
static double mock_hid_val = -1;
static int mock_hid_calls = 0;

static void reset_mocks(void)
{
	hid_info_t *item;

	mock_offdelay[0] = '\0';
	mock_offdelay_set = 0;
	mock_delay_shutdown[0] = '\0';
	mock_delay_shutdown_set = 0;
	mock_timer_shutdown[0] = '\0';
	mock_timer_shutdown_set = 0;
	mock_apc_present = 1;
	mock_hid_ret = 1;
	mock_hid_val = -1;
	mock_hid_calls = 0;

	for (item = apc_hid2nut; item->info_type != NULL; item++) {
		item->hiddata = NULL;
	}
}

static void set_mock_offdelay(const char *val)
{
	if (val == NULL) {
		mock_offdelay_set = 0;
		mock_offdelay[0] = '\0';
	} else {
		snprintf(mock_offdelay, sizeof(mock_offdelay), "%s", val);
		mock_offdelay_set = 1;
	}
}

static void set_mock_delay_shutdown(const char *val)
{
	if (val == NULL) {
		mock_delay_shutdown_set = 0;
		mock_delay_shutdown[0] = '\0';
	} else {
		snprintf(mock_delay_shutdown, sizeof(mock_delay_shutdown), "%s", val);
		mock_delay_shutdown_set = 1;
	}
}

static void set_mock_timer_shutdown(const char *val)
{
	if (val == NULL) {
		mock_timer_shutdown_set = 0;
		mock_timer_shutdown[0] = '\0';
	} else {
		snprintf(mock_timer_shutdown, sizeof(mock_timer_shutdown), "%s", val);
		mock_timer_shutdown_set = 1;
	}
}

char *getval(const char *var)
{
	if (var && !strcmp(var, HU_VAR_OFFDELAY) && mock_offdelay_set) {
		return mock_offdelay;
	}
	return NULL;
}

const char *dstate_getinfo(const char *var)
{
	if (!var) {
		return NULL;
	}
	if (!strcmp(var, "ups.delay.shutdown") && mock_delay_shutdown_set) {
		return mock_delay_shutdown;
	}
	if (!strcmp(var, "ups.timer.shutdown") && mock_timer_shutdown_set) {
		return mock_timer_shutdown;
	}
	return NULL;
}

int dstate_setinfo(const char *var, const char *fmt, ...)
{
	va_list ap;

	if (var && !strcmp(var, "ups.timer.shutdown")) {
		va_start(ap, fmt);
#ifdef HAVE_PRAGMAS_FOR_GCC_DIAGNOSTIC_IGNORED_FORMAT_NONLITERAL
#pragma GCC diagnostic push
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_FORMAT_NONLITERAL
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_FORMAT_SECURITY
#pragma GCC diagnostic ignored "-Wformat-security"
#endif
		vsnprintf(mock_timer_shutdown, sizeof(mock_timer_shutdown), fmt, ap);
#ifdef HAVE_PRAGMAS_FOR_GCC_DIAGNOSTIC_IGNORED_FORMAT_NONLITERAL
#pragma GCC diagnostic pop
#endif
		va_end(ap);
		mock_timer_shutdown_set = 1;
	}
	return 1;
}

HIDData_t *HIDGetItemData(const char *hidpath, usage_tables_t *utab)
{
	NUT_UNUSED_VARIABLE(utab);
	if (mock_apc_present && hidpath && !strcasecmp(hidpath, APC_SHUTDOWN_PATH)) {
		return &mock_apc_hiddata;
	}
	return NULL;
}

int HIDGetDataValue(hid_dev_handle_t arg_udev, HIDData_t *hiddata, double *Value, time_t age)
{
	NUT_UNUSED_VARIABLE(arg_udev);
	NUT_UNUSED_VARIABLE(age);
	mock_hid_calls++;
	if (hiddata == &mock_apc_hiddata && mock_hid_ret == 1) {
		*Value = mock_hid_val;
		return 1;
	}
	return mock_hid_ret;
}

static int failures = 0;

static void expect_delay_ok(const char *label, const char *arg, double expected)
{
	double got;

	errno = EPERM;	/* verify apc_shutdown_delay_nuf clears/leaves valid errno */
	got = apc_shutdown_delay_nuf(arg);
	if (!d_equal(got, expected) || errno != 0) {
		fprintf(stderr,
			"FAIL [%s]: got %.0f (errno=%d), expected %.0f (errno=0)\n",
			label, got, errno, expected);
		failures++;
	}
}

static void expect_delay_invalid(const char *label, const char *arg)
{
	double got;

	errno = 0;
	got = apc_shutdown_delay_nuf(arg);
	if (!d_equal(got, -1) || errno != EINVAL) {
		fprintf(stderr,
			"FAIL [%s]: got %.0f (errno=%d), expected -1 (errno=%d)\n",
			label, got, errno, EINVAL);
		failures++;
	}
}

static hid_info_t *find_timer_row(const char *hidpath)
{
	hid_info_t *item;

	for (item = apc_hid2nut; item->info_type != NULL; item++) {
		if (!strcasecmp(item->info_type, "ups.timer.shutdown")
		 && item->hidpath != NULL
		 && !strcasecmp(item->hidpath, hidpath)
		) {
			return item;
		}
	}
	return NULL;
}

static void expect_timer(const char *label, const char *expected, int expected_calls)
{
	const char *got = dstate_getinfo("ups.timer.shutdown");

	if ((expected == NULL && got != NULL)
	 || (expected != NULL && (got == NULL || strcmp(got, expected) != 0))
	 || mock_hid_calls != expected_calls
	) {
		fprintf(stderr,
			"FAIL [%s]: ups.timer.shutdown=%s (calls=%d), expected %s (calls=%d)\n",
			label,
			got ? got : "(null)", mock_hid_calls,
			expected ? expected : "(null)", expected_calls);
		failures++;
	}
}

static void test_shutdown_delay_nuf(void)
{
	char int_max_str[32];
	char int_overflow_str[32];

	snprintf(int_max_str, sizeof(int_max_str), "%d", INT_MAX);
	snprintf(int_overflow_str, sizeof(int_overflow_str), "%lld", (long long)INT_MAX + 1);

	/* 1. Explicit extradata overrides ups.delay.shutdown and offdelay */
	reset_mocks();
	set_mock_delay_shutdown("75");
	set_mock_offdelay("60");
	expect_delay_ok("explicit overrides all", "90", 90);
	expect_delay_ok("explicit zero", "0", 0);
	expect_delay_ok("explicit INT_MAX", int_max_str, (double)INT_MAX);

	/* 2. Empty/NULL extradata falls back to ups.delay.shutdown */
	expect_delay_ok("NULL falls back to ups.delay.shutdown", NULL, 75);
	expect_delay_ok("empty falls back to ups.delay.shutdown", "", 75);

	/* 3. Unset ups.delay.shutdown falls back to offdelay */
	reset_mocks();
	set_mock_offdelay("60");
	expect_delay_ok("falls back to offdelay", NULL, 60);

	set_mock_delay_shutdown("");
	expect_delay_ok("empty ups.delay.shutdown falls back to offdelay", "", 60);

	/* 4. Nothing configured falls back to DEFAULT_OFFDELAY */
	reset_mocks();
	expect_delay_ok("falls back to DEFAULT_OFFDELAY", NULL, strtod(DEFAULT_OFFDELAY, NULL));

	/* 5. Invalid inputs return -1 with errno = EINVAL */
	reset_mocks();
	expect_delay_invalid("negative -1", "-1");
	expect_delay_invalid("negative -10", "-10");
	expect_delay_invalid("non-numeric", "abc");
	expect_delay_invalid("trailing garbage", "12s");
	expect_delay_invalid("overflow INT_MAX+1", int_overflow_str);

	reset_mocks();
	set_mock_delay_shutdown("-5");
	expect_delay_invalid("invalid ups.delay.shutdown", NULL);

	reset_mocks();
	set_mock_offdelay("notanumber");
	expect_delay_invalid("invalid offdelay", NULL);
}

static void test_apc_updateinfo(void)
{
	hid_info_t *ps_row = find_timer_row("UPS.PowerSummary.DelayBeforeShutdown");
	hid_info_t *apc_row = find_timer_row(APC_SHUTDOWN_PATH);
	static HIDData_t dummy_ps_hiddata;

	if (!ps_row || !apc_row) {
		fprintf(stderr, "FAIL [table]: missing ups.timer.shutdown rows in apc_hid2nut\n");
		failures++;
		return;
	}

	/* 1. PowerSummary inactive (-1), APCDelayBeforeShutdown active (72) -> publishes 72 */
	reset_mocks();
	ps_row->hiddata = &dummy_ps_hiddata;
	set_mock_timer_shutdown("-1");
	mock_hid_val = 72;
	apc_updateinfo();
	expect_timer("inactive PS overlaid by active APC", "72", 1);

	/* 2. PowerSummary active (175), APCDelayBeforeShutdown inactive (-1) -> keeps 175 */
	reset_mocks();
	ps_row->hiddata = &dummy_ps_hiddata;
	set_mock_timer_shutdown("175");
	mock_hid_val = -1;
	apc_updateinfo();
	expect_timer("active PS preserved when APC inactive", "175", 1);

	/* 3. Both active, APC sooner (72 < 175) -> publishes 72 */
	reset_mocks();
	ps_row->hiddata = &dummy_ps_hiddata;
	set_mock_timer_shutdown("175");
	mock_hid_val = 72;
	apc_updateinfo();
	expect_timer("sooner APC timer wins", "72", 1);

	/* 4. Both active, PS sooner (30 < 72) -> keeps 30 */
	reset_mocks();
	ps_row->hiddata = &dummy_ps_hiddata;
	set_mock_timer_shutdown("30");
	mock_hid_val = 72;
	apc_updateinfo();
	expect_timer("sooner PS timer preserved", "30", 1);

	/* 5. HIDGetDataValue failure -> leaves ups.timer.shutdown unchanged */
	reset_mocks();
	ps_row->hiddata = &dummy_ps_hiddata;
	set_mock_timer_shutdown("-1");
	mock_hid_ret = 0;
	mock_hid_val = 45;
	apc_updateinfo();
	expect_timer("read failure leaves timer unchanged", "-1", 1);

	/* 6. ups.timer.shutdown already bound to APC_SHUTDOWN_PATH -> skips extra read */
	reset_mocks();
	apc_row->hiddata = &mock_apc_hiddata;
	set_mock_timer_shutdown("50");
	mock_hid_val = 10;
	apc_updateinfo();
	expect_timer("bound to APC_SHUTDOWN_PATH skips extra read", "50", 0);
}

int main(void)
{
	test_shutdown_delay_nuf();
	test_apc_updateinfo();

	if (failures > 0) {
		fprintf(stderr, "shutdowndelaytest-apc-hid: %d failure(s)\n", failures);
		return EXIT_FAILURE;
	}

	printf("shutdowndelaytest-apc-hid: PASS\n");
	return EXIT_SUCCESS;
}
