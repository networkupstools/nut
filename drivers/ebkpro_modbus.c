/* ebkpro_modbus.c - Modbus RTU driver for EB Elettronica EBK PRO UPSes
 *
 * Copyright (C)
 *   2026 EB Elettronica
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
 *
 */

#include "main.h"
#include "nut_stdint.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <modbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined NUT_MODBUS_LINKTYPE_STR
# define NUT_MODBUS_LINKTYPE_STR "unknown"
#endif

#define DRIVER_NAME    "EBKPRO Modbus RTU driver (libmodbus link type: " NUT_MODBUS_LINKTYPE_STR ")"
#define DRIVER_VERSION "0.01"

#define DEFAULT_BAUD     9600
#define DEFAULT_PARITY   'N'
#define DEFAULT_DATABITS 8
#define DEFAULT_STOPBITS 1
#define DEFAULT_SLAVE    1

#define FC04_COUNT 72
#define FC02_COUNT 96

static modbus_t *mb = NULL;
static int slave_id = DEFAULT_SLAVE;
static int baudrate = DEFAULT_BAUD;
static char parity = DEFAULT_PARITY;
static int databits = DEFAULT_DATABITS;
static int stopbits = DEFAULT_STOPBITS;
static const char *configured_model = "EBK PRO Modbus";
static int configured_input_phases = 0; /* auto */
static int input_phases = 0;
static int configured_output_phases = 0; /* auto */
static int output_phases = 0;
static int connected = 0;
static int data_valid = 0;

static uint16_t regs[FC04_COUNT];
static uint8_t bits[FC02_COUNT];

upsdrv_info_t upsdrv_info = {
	DRIVER_NAME,
	DRIVER_VERSION,
	"EB Elettronica\n",
	DRV_BETA,
	{NULL}
};

static int16_t s16(int idx)
{
	return (int16_t)((regs[idx] > 32767U) ? (int32_t)regs[idx] - 65536L : (int32_t)regs[idx]);
}

static double reg10(int idx)
{
	return ((double)s16(idx)) / 10.0;
}

static double reg100(int idx)
{
	return ((double)s16(idx)) / 100.0;
}

static int bit_is_set(int idx)
{
	if (idx < 0 || idx >= FC02_COUNT)
		return 0;
	return bits[idx] ? 1 : 0;
}

static int phase_present(double voltage, double current)
{
	return voltage > 1.0 || current > 0.1;
}

static void decode_firmware(char *dst, size_t dstlen)
{
	size_t p = 0;
	int r;

	if (!dst || dstlen == 0)
		return;

	dst[0] = '\0';

	for (r = 67; r <= 69; r++) {
		unsigned char hi = (unsigned char)((regs[r] >> 8) & 0xff);
		unsigned char lo = (unsigned char)(regs[r] & 0xff);

		if (hi >= 0x20 && hi <= 0x7e && p + 1 < dstlen)
			dst[p++] = (char)hi;
		if (lo >= 0x20 && lo <= 0x7e && p + 1 < dstlen)
			dst[p++] = (char)lo;
	}

	dst[p] = '\0';
}

static void set_mode_and_status(uint16_t mode)
{
	int mains_bad = bit_is_set(82);

	/*
	 * FC04:71 operating mode mapping:
	 * 0 clear fault/alarm, 1 power on, 2 standby, 3 bypass,
	 * 4 online, 5 on battery, 6 battery test, 7 fault,
	 * 8 frequency conversion, 9 ECO, 10 shutdown, 11 test.
	 */
	switch (mode) {
		case 2:
			status_set("OFF");
			break;
		case 3:
			if (!mains_bad)
				status_set("OL");
			status_set("BYPASS");
			break;
		case 4:
			status_set("OL");
			break;
		case 5:
			status_set("OB");
			break;
		case 6:
			status_set("TEST");
			if (mains_bad)
				status_set("OB");
			else
				status_set("OL");
			break;
		case 7:
			if (mains_bad)
				status_set("OB");
			else
				status_set("OL");
			alarm_set("UPS fault mode");
			break;
		case 8:
			status_set("OL");
			break;
		case 9:
			status_set("OL");
			break;
		case 10:
			status_set("OFF");
			break;
		case 11:
			status_set("TEST");
			if (mains_bad)
				status_set("OB");
			else
				status_set("OL");
			break;
		case 0:
		case 1:
		default:
			/*
			 * Transitional/unknown mode fallback:
			 * FC02:82 is documented/observed as Mains abnormality.
			 */
			if (mains_bad)
				status_set("OB");
			else
				status_set("OL");
			break;
	}

	/* Provider rule: battery low = FC02 bit 59 OR 70 */
	if (bit_is_set(59) || bit_is_set(70))
		status_set("LB");

	if (bit_is_set(54))
		status_set("HB");

	if (bit_is_set(10) || bit_is_set(51))
		status_set("OVER");

	if (bit_is_set(94))
		status_set("TEST");
}

static void set_alarms(void)
{
	if (bit_is_set(0))  alarm_set("BUS high voltage");
	if (bit_is_set(1))  alarm_set("BUS low voltage");
	if (bit_is_set(8))  alarm_set("Overtemperature");
	if (bit_is_set(9))  alarm_set("Output short circuit");
	if (bit_is_set(10)) alarm_set("Overload fault");
	if (bit_is_set(29)) alarm_set("Fan failed");
	if (bit_is_set(30)) alarm_set("EPO active");
	if (bit_is_set(51)) alarm_set("Overload alarm");
	if (bit_is_set(52)) alarm_set("Battery disconnected");
	if (bit_is_set(54)) alarm_set("High battery voltage");
	if (bit_is_set(59)) alarm_set("Low battery voltage");
	if (bit_is_set(89)) alarm_set("Maintenance bypass enabled");
}

/* Single-phase output units reserve these output registers;
 * three-phase output units use them for phases B/C. Require coherent voltage and frequency on
 * both extra phases before automatically selecting the extended map.
 * Do not interpret isolated nonzero reserved values as a topology.
 */
static int three_phase_output_present(void)
{
	double f = reg10(30);
	double b = reg10(31);
	double c = reg10(32);

	return reg10(25) > 1.0 && reg10(26) > 1.0 &&
		f > 1.0 && b > 1.0 && c > 1.0 &&
		b >= f - 2.0 && b <= f + 2.0 &&
		c >= f - 2.0 && c <= f + 2.0;
}

static void publish_measurements(void)
{
	char firmware[16];
	double load, load_b, load_c;

	if (configured_output_phases != 0) {
		output_phases = configured_output_phases;
	} else if (configured_input_phases != 1 && three_phase_output_present()) {
		if (output_phases != 3) {
			dstate_delinfo("output.voltage");
			dstate_delinfo("output.current");
			dstate_delinfo("output.powerfactor");
			dstate_delinfo("input.bypass.voltage");
			dstate_delinfo("input.bypass.current");
			dstate_delinfo("input.bypass.powerfactor");
		}
		output_phases = 3;
	} else if (output_phases == 0 && reg10(24) > 1.0 && reg10(30) > 1.0) {
		output_phases = 1;
	}

	/* A three-phase input cannot become single-phase during a blackout.
	 * Only use documented voltage/current registers; reserved registers
	 * are not valid phase evidence. An explicit configuration takes priority.
	 */
	if (configured_input_phases != 0) {
		input_phases = configured_input_phases;
	} else if (output_phases == 3 || phase_present(reg10(13), reg10(16)) ||
			   phase_present(reg10(14), reg10(17))) {
		if (input_phases == 1) {
			dstate_delinfo("input.voltage");
			dstate_delinfo("input.current");
			dstate_delinfo("input.powerfactor");
		}
		input_phases = 3;
	} else if (input_phases == 0 && !bit_is_set(82) && reg10(12) > 1.0) {
		input_phases = 1;
	}

	if (input_phases != 0)
		dstate_setinfo("input.phases", "%d", input_phases);
	if (input_phases == 1) {
		dstate_setinfo("input.voltage", "%.1f", reg10(12));
		dstate_setinfo("input.current", "%.1f", reg10(15));
		dstate_setinfo("input.powerfactor", "%.2f", reg100(21));
	} else if (input_phases == 3) {
		dstate_setinfo("input.L1-N.voltage", "%.1f", reg10(12));
		dstate_setinfo("input.L2-N.voltage", "%.1f", reg10(13));
		dstate_setinfo("input.L3-N.voltage", "%.1f", reg10(14));
		dstate_setinfo("input.L1.current", "%.1f", reg10(15));
		dstate_setinfo("input.L2.current", "%.1f", reg10(16));
		dstate_setinfo("input.L3.current", "%.1f", reg10(17));
	}
	dstate_setinfo("input.frequency", "%.1f", reg10(18));

	if (output_phases != 0)
		dstate_setinfo("output.phases", "%d", output_phases);
	load = reg10(45);
	if (output_phases == 1) {
		dstate_setinfo("input.bypass.voltage", "%.1f", reg10(0));
		dstate_setinfo("input.bypass.current", "%.1f", reg10(3));
		dstate_setinfo("input.bypass.powerfactor", "%.2f", reg100(9));
		dstate_setinfo("output.voltage", "%.1f", reg10(24));
		dstate_setinfo("output.current", "%.1f", reg10(27));
		dstate_setinfo("output.powerfactor", "%.2f", reg100(33));
		dstate_setinfo("output.power", "%.1f", reg10(36) * 1000.0);
		dstate_setinfo("output.realpower", "%.1f", reg10(39) * 1000.0);
		dstate_setinfo("battery.voltage", "%.1f", reg10(49));
		dstate_setinfo("battery.current", "%.1f", reg10(51));
	} else if (output_phases == 3) {
		/* Extended register map for three-phase output. */
		dstate_setinfo("input.L1.powerfactor", "%.2f", reg100(21));
		dstate_setinfo("input.L2.powerfactor", "%.2f", reg100(22));
		dstate_setinfo("input.L3.powerfactor", "%.2f", reg100(23));
		dstate_setinfo("input.bypass.L1-N.voltage", "%.1f", reg10(0));
		dstate_setinfo("input.bypass.L2-N.voltage", "%.1f", reg10(1));
		dstate_setinfo("input.bypass.L3-N.voltage", "%.1f", reg10(2));
		dstate_setinfo("input.bypass.L1.current", "%.1f", reg10(3));
		dstate_setinfo("input.bypass.L2.current", "%.1f", reg10(4));
		dstate_setinfo("input.bypass.L3.current", "%.1f", reg10(5));
		dstate_setinfo("input.bypass.L1.powerfactor", "%.2f", reg100(9));
		dstate_setinfo("input.bypass.L2.powerfactor", "%.2f", reg100(10));
		dstate_setinfo("input.bypass.L3.powerfactor", "%.2f", reg100(11));
		dstate_setinfo("output.L1-N.voltage", "%.1f", reg10(24));
		dstate_setinfo("output.L2-N.voltage", "%.1f", reg10(25));
		dstate_setinfo("output.L3-N.voltage", "%.1f", reg10(26));
		dstate_setinfo("output.L1.current", "%.1f", reg10(27));
		dstate_setinfo("output.L2.current", "%.1f", reg10(28));
		dstate_setinfo("output.L3.current", "%.1f", reg10(29));
		dstate_setinfo("output.L1.powerfactor", "%.2f", reg100(33));
		dstate_setinfo("output.L2.powerfactor", "%.2f", reg100(34));
		dstate_setinfo("output.L3.powerfactor", "%.2f", reg100(35));
		dstate_setinfo("output.L1.power", "%.1f", reg10(36) * 1000.0);
		dstate_setinfo("output.L2.power", "%.1f", reg10(37) * 1000.0);
		dstate_setinfo("output.L3.power", "%.1f", reg10(38) * 1000.0);
		dstate_setinfo("output.power", "%.1f", (reg10(36) + reg10(37) + reg10(38)) * 1000.0);
		dstate_setinfo("output.L1.realpower", "%.1f", reg10(39) * 1000.0);
		dstate_setinfo("output.L2.realpower", "%.1f", reg10(40) * 1000.0);
		dstate_setinfo("output.L3.realpower", "%.1f", reg10(41) * 1000.0);
		dstate_setinfo("output.realpower", "%.1f", (reg10(39) + reg10(40) + reg10(41)) * 1000.0);
		load_b = reg10(46);
		load_c = reg10(47);
		dstate_setinfo("output.L1.power.percent", "%.1f", load);
		dstate_setinfo("output.L2.power.percent", "%.1f", load_b);
		dstate_setinfo("output.L3.power.percent", "%.1f", load_c);
		if (load_b > load)
			load = load_b;
		if (load_c > load)
			load = load_c;
		/* No standard NUT names for split battery rails; preserve the
		 * measured values and their signs. Do not invent aggregate values.
		 */
		dstate_delinfo("battery.voltage");
		dstate_delinfo("battery.current");
		dstate_setinfo("experimental.battery.positive.voltage", "%.1f", reg10(49));
		dstate_setinfo("experimental.battery.negative.voltage", "%.1f", reg10(50));
		dstate_setinfo("experimental.battery.positive.current", "%.1f", reg10(51));
		dstate_setinfo("experimental.battery.negative.current", "%.1f", reg10(52));
	}
	if (output_phases != 0)
		dstate_setinfo("ups.load", "%.1f", load);
	dstate_setinfo("input.bypass.frequency", "%.1f", reg10(6));
	dstate_setinfo("output.frequency", "%.1f", reg10(30));
	dstate_setinfo("battery.charge", "%.1f", reg10(55));

	/* Temperature and runtime returned unavailable/sentinel values on
	 * hardware. Do not publish until a validity rule is known. */
	decode_firmware(firmware, sizeof(firmware));
	if (firmware[0] != '\0')
		dstate_setinfo("ups.firmware", "%s", firmware);

	/* Preserve vendor mode names without inventing standard ups.mode values. */
	if (regs[71] == 8)
		dstate_setinfo("experimental.ups.mode.buzzwords", "%s", "vendor:eb-elettronica:FREQUENCY-CONVERSION");
	else if (regs[71] == 9)
		dstate_setinfo("experimental.ups.mode.buzzwords", "%s", "vendor:eb-elettronica:ECO");
	else
		dstate_delinfo("experimental.ups.mode.buzzwords");

	/* Do not confuse the operating state with the inverter topology. */
	switch (regs[71]) {
		case 3:
			dstate_setinfo("ups.mode", "%s", "bypass");
			break;
		case 4:
		case 5:
		case 6:
			dstate_setinfo("ups.mode", "%s", "online");
			break;
		default:
			dstate_delinfo("ups.mode");
			break;
	}
}

static int write_command_register(const char *cmdname, int reg, int value)
{
	int rc;

	if (!connected || !data_valid) {
		upslogx(LOG_ERR, "Cannot send command without valid UPS data");
		return STAT_INSTCMD_FAILED;
	}

	upslogx(LOG_INFO,
			"instcmd: sending %s -> FC06 reg=0x%04X value=%d",
			cmdname, (unsigned int)reg, value);

	rc = modbus_write_register(mb, reg, (uint16_t)value);
	if (rc != 1) {
		upslogx(LOG_ERR,
				"instcmd: %s failed at reg 0x%04X value %d: %s",
				cmdname, (unsigned int)reg, value, modbus_strerror(errno));
		return STAT_INSTCMD_FAILED;
	}

	upslogx(LOG_INFO, "instcmd: %s handled", cmdname);
	return STAT_INSTCMD_HANDLED;
}

static int ebkpro_instcmd(const char *cmdname, const char *extra)
{
	(void)extra;

	if (!cmdname)
		return STAT_INSTCMD_UNKNOWN;

	if (!strcasecmp(cmdname, "beeper.mute"))
		return write_command_register(cmdname, 0x8002, 1);

	if (!strcasecmp(cmdname, "bypass.start"))
		return write_command_register(cmdname, 0x8003, 1);

	if (!strcasecmp(cmdname, "bypass.stop"))
		return write_command_register(cmdname, 0x8004, 1);


	if (!strcasecmp(cmdname, "test.battery.start.quick"))
		return write_command_register(cmdname, 0x8006, 1);

	if (!strcasecmp(cmdname, "test.battery.start.low"))
		return write_command_register(cmdname, 0x8006, 2);

	if (!strcasecmp(cmdname, "test.battery.stop"))
		return write_command_register(cmdname, 0x8007, 1);

	upslogx(LOG_WARNING, "instcmd: unsupported command [%s]", cmdname);
	return STAT_INSTCMD_UNKNOWN;
}

void upsdrv_initinfo(void)
{
	dstate_setinfo("ups.mfr", "%s", "EB Elettronica");
	dstate_setinfo("ups.model", "%s", configured_model);
	dstate_setinfo("device.type", "%s", "ups");

	upsh.instcmd = ebkpro_instcmd;

	dstate_addcmd("beeper.mute");
	dstate_addcmd("bypass.start");
	dstate_addcmd("bypass.stop");
	dstate_addcmd("test.battery.start.quick");
	dstate_addcmd("test.battery.start.low");
	dstate_addcmd("test.battery.stop");
}

static int read_integer_option(const char *name, int def, long min, long max)
{
	const char *v = getval(name);
	char *end;
	long n;

	if (!v)
		return def;
	errno = 0;
	n = strtol(v, &end, 10);
	if (errno != 0 || end == v || *end != '\0' || n < min || n > max)
		fatalx(EXIT_FAILURE, "Invalid %s: %s", name, v);
	return (int)n;
}

void upsdrv_initups(void)
{
	const char *v;
	int rc;

	slave_id = read_integer_option("slaveid", DEFAULT_SLAVE, 1, 247);
	baudrate = read_integer_option("baudrate", DEFAULT_BAUD, 1, INT_MAX);
	databits = read_integer_option("databits", DEFAULT_DATABITS, 5, 8);
	stopbits = read_integer_option("stopbits", DEFAULT_STOPBITS, 1, 2);

	v = getval("parity");
	if (v) {
		if (strlen(v) != 1)
			fatalx(EXIT_FAILURE, "Invalid parity: %s", v);
		parity = (char)toupper((unsigned char)v[0]);
		if (parity != 'N' && parity != 'E' && parity != 'O')
			fatalx(EXIT_FAILURE, "Invalid parity: %s", v);
	}

	v = getval("input_phases");
	if (v && strcmp(v, "auto") != 0) {
		configured_input_phases = read_integer_option("input_phases", 0, 1, 3);
		if (configured_input_phases == 2)
			fatalx(EXIT_FAILURE, "input_phases must be auto, 1 or 3");
	}

	v = getval("output_phases");
	if (v && strcmp(v, "auto") != 0) {
		configured_output_phases = read_integer_option("output_phases", 0, 1, 3);
		if (configured_output_phases == 2)
			fatalx(EXIT_FAILURE, "output_phases must be auto, 1 or 3");
	}
	if (configured_input_phases == 1 && configured_output_phases == 3)
		fatalx(EXIT_FAILURE, "Three-phase output requires three-phase input");

	v = getval("model");
	if (v && *v)
		configured_model = v;

	mb = modbus_new_rtu(device_path, baudrate, parity, databits, stopbits);
	if (!mb)
		fatalx(EXIT_FAILURE, "modbus_new_rtu failed for %s: %s",
			   device_path, modbus_strerror(errno));

	rc = modbus_set_slave(mb, slave_id);
	if (rc < 0) {
		modbus_free(mb);
		mb = NULL;
		fatalx(EXIT_FAILURE, "Invalid Modbus slave id %d", slave_id);
	}

	if (modbus_connect(mb) == -1) {
		modbus_free(mb);
		mb = NULL;
		fatalx(EXIT_FAILURE, "modbus_connect failed for %s: %s",
			   device_path, modbus_strerror(errno));
	}

	connected = 1;
	modbus_flush(mb);
}

void upsdrv_updateinfo(void)
{
	int r_fc04, r_fc02;

	data_valid = 0;
	if (!connected) {
		if (modbus_connect(mb) == -1) {
			upslogx(LOG_ERR, "Modbus reconnect failed: %s", modbus_strerror(errno));
			dstate_datastale();
			return;
		}
		connected = 1;
		modbus_flush(mb);
	}

	memset(regs, 0, sizeof(regs));
	memset(bits, 0, sizeof(bits));

	r_fc04 = modbus_read_input_registers(mb, 0, FC04_COUNT, regs);
	if (r_fc04 != FC04_COUNT) {
		upslogx(LOG_ERR, "FC04 read failed: got %d/%d registers: %s",
				r_fc04, FC04_COUNT, modbus_strerror(errno));
		goto read_failed;
	}

	r_fc02 = modbus_read_input_bits(mb, 0, FC02_COUNT, bits);
	if (r_fc02 != FC02_COUNT) {
		upslogx(LOG_ERR, "FC02 read failed: got %d/%d bits: %s",
				r_fc02, FC02_COUNT, modbus_strerror(errno));
		goto read_failed;
	}

	status_init();
	alarm_init();

	publish_measurements();
	set_mode_and_status(regs[71]);
	set_alarms();

	alarm_commit();
	status_commit();
	data_valid = 1;
	dstate_dataok();
	return;

read_failed:
	modbus_close(mb);
	connected = 0;
	dstate_datastale();
}

void upsdrv_shutdown(void)
{
	upslogx(LOG_ERR,
			"Shutdown is not supported by the documented Modbus protocol");

	if (handling_upsdrv_shutdown > 0)
		set_exit_flag(EF_EXIT_FAILURE);
}

void upsdrv_help(void)
{
}

void upsdrv_tweak_prognames(void)
{
}

void upsdrv_makevartable(void)
{
	addvar(VAR_VALUE, "model",
		   "UPS model label (default: EBK PRO Modbus)");
	addvar(VAR_VALUE, "input_phases",
		   "Input phase count: auto, 1 or 3 (default: auto)");
	addvar(VAR_VALUE, "output_phases",
		   "Output phase count: auto, 1 or 3 (default: auto)");
	addvar(VAR_VALUE, "slaveid",
		   "Modbus slave id (default: 1)");
	addvar(VAR_VALUE, "baudrate",
		   "Serial baud rate (default: 9600)");
	addvar(VAR_VALUE, "parity",
		   "Serial parity N/E/O (default: N)");
	addvar(VAR_VALUE, "databits",
		   "Serial data bits (default: 8)");
	addvar(VAR_VALUE, "stopbits",
		   "Serial stop bits (default: 1)");
}

void upsdrv_cleanup(void)
{
	if (mb) {
		if (connected)
			modbus_close(mb);
		modbus_free(mb);
		mb = NULL;
	}
}
