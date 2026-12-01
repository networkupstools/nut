/*	vertiv-mib.h - Driver for Vertiv Liebert PSI5 UPS (maybe other Vertiv too)
 *
 *	Copyright (C)
 *		2026       jawz101 <jawz101@users.noreply.github.com> + Gemini
 *		2026       Jim Klimov <jimklimov+nut@gmail.com>       - cleanup
 *
 *	This program is free software; you can redistribute it and/or modify
 *	it under the terms of the GNU General Public License as published by
 *	the Free Software Foundation; either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	This program is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *	GNU General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program; if not, write to the Free Software
 *	Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
 * Includes support for:
 * - Basic Monitoring (Voltage, Load, Temperature)
 * - Battery Management (Charge, Runtime)
 * - Alarms (Replace Battery, Overload, etc.)
 * - Beeper Control
 */

#include "vertiv-mib.h"

#define VERTIV_MIB_VERSION "0.02"

/* Base OIDs from IS-UNITY-DP Card */
#define VERTIV_ID_OID		VERTIV_BASEOID ".2.4.2.1.4.1"
#define VERTIV_ALM_OID		VERTIV_BASEOID ".3.9.20.1.10.1.2.100"
#define VERTIV_PWRSTATUS_OID	VERTIV_BASEOID ".3.5.3"
#define VERTIV_BEEPER_OID	VERTIV_VAL_OID ".6188"

/* The basic table contains scaled display strings; the extended table pairs
 * an integer with its decimal position and units. Both use the same point ID. */
#define VERTIV_BASIC(column) VERTIV_BASEOID ".3.9.20.1." column ".1.2.1"
#define VERTIV_EXTENDED(column) VERTIV_BASEOID ".3.9.30.1." column ".1.2.1"

/* Accept a non-negative plain decimal and shift its point without rounding. */
static bool_t vertiv_scale_text(char *buf, size_t size, size_t shift)
{
	const char *digits = "0123456789";
	size_t whole = strspn(buf, digits), fraction = 0, move;
	char *point = buf + whole;
	char *start;

	if (!whole)
		return FALSE;
	if (*point) {
		if (*point != '.' || !(fraction = strspn(point + 1, digits))
		 || point[fraction + 1] != '\0')
			return FALSE;
	}
	if (shift) {
		if (whole + shift >= size)
			return FALSE;
		move = fraction < shift ? fraction : shift;
		if (move)
			memmove(point, point + 1, move);
		if (fraction > shift) {
			point[shift] = '.';
		} else {
			memset(point + move, '0', shift - move);
			point[shift] = '\0';
		}
	}
	start = buf;
	while (*start == '0' && start[1] >= '0' && start[1] <= '9')
		start++;
	if (start != buf)
		memmove(buf, start, strlen(start) + 1);
	return TRUE;
}

bool_t vertiv_get_output_power(snmp_info_t *info)
{
	char buf[SU_INFOSIZE], oid_buf[SU_INFOSIZE], units[8];
	const char *id = strrchr(info->OID, '.');
	bool_t watts = !strcmp(info->OID, VERTIV_OUTPUT_WATTS);
	uint32_t raw, places, unit, base_unit = watts ? 4114U : 4110U;
	unsigned int shift = 0;
	snmp_read_result_t result;

	result = nut_snmp_get_uint32(info->OID, ASN_GAUGE, &raw);
	if (result == SNMP_READ_VALUE) {
		snprintf(oid_buf, sizeof(oid_buf), VERTIV_EXTENDED("30") "%s", id);
		result = nut_snmp_get_uint32(oid_buf, ASN_GAUGE, &places);
		if (result != SNMP_READ_VALUE)
			goto unavailable;
		snprintf(oid_buf, sizeof(oid_buf), VERTIV_EXTENDED("60") "%s", id);
		result = nut_snmp_get_uint32(oid_buf, ASN_INTEGER, &unit);
		if (result != SNMP_READ_VALUE)
			goto unavailable;
		if (unit == base_unit + 1U) /* kW(4115) or kVA(4111) */
			shift = 3;
		else if (unit != base_unit)
			goto unavailable;
		if (places >= shift) {
			places -= shift;
			shift = 0;
		} else {
			shift -= (unsigned int)places;
			places = 0;
		}
		if (!nut_snmp_format_decimal(buf, sizeof(buf), raw, places))
			goto unavailable;
	} else if (result == SNMP_READ_MISSING) {
		snprintf(oid_buf, sizeof(oid_buf), VERTIV_BASIC("20") "%s", id);
		result = nut_snmp_get_text(oid_buf, buf, sizeof(buf));
		if (result != SNMP_READ_VALUE)
			goto unavailable;
		snprintf(oid_buf, sizeof(oid_buf), VERTIV_BASIC("30") "%s", id);
		result = nut_snmp_get_text(oid_buf, units, sizeof(units));
		if (result != SNMP_READ_VALUE)
			goto unavailable;
		if (!strcmp(units, watts ? "kW" : "kVA"))
			shift = 3;
		else if (strcmp(units, watts ? "W" : "VA"))
			goto unavailable;
	} else
		goto unavailable;

	if (!vertiv_scale_text(buf, sizeof(buf), shift))
		goto unavailable;
	su_setinfo(info, buf);
	return TRUE;

unavailable:
	su_setinfo(info, "N/A");
	return result != SNMP_READ_ERROR;
}

#ifdef VERTIV_WITH_IETF_BEEPER_FALLBACK
/* May be defined in experimental builds */
static info_lkp_t ietf_beeper_status_info[] = {
	info_lkp_default(1, "disabled"),
	info_lkp_default(2, "enabled"),
	info_lkp_default(3, "muted"),
	info_lkp_sentinel
};
#endif	/* VERTIV_WITH_IETF_BEEPER_FALLBACK */

static info_lkp_t vertiv_beeper_status_info[] = {
	info_lkp_default(1, "enabled"),
	info_lkp_default(2, "disabled"),
	info_lkp_sentinel
};

/* FIXME: the below may introduce status redundancy, that needs to be
 * addressed by the driver, as for usbhid-ups! */
/*
 *  DESCRIPTION
 *      The present source of output power.  The enumeration
 *      none(2) indicates that there is no source of output
 *      power (and therefore no output power), for example,
 *      the system has opened the output breaker.
 *
 *      NOTE: In a single-module system, this point
 *      is intended to have the same behavior as
 *      the RFC1628 point upsOutputSource."
 */
static info_lkp_t vertiv_power_source_info[] = {
	info_lkp_default(1, ""),	/* other */
	info_lkp_default(2, "OFF"),	/* none */
	info_lkp_default(3, "OL"),	/* normal */
	info_lkp_default(4, "BYPASS"),	/* bypass */
	info_lkp_default(5, "OB"),	/* battery */
	info_lkp_default(6, "BOOST"),	/* booster */
	info_lkp_default(7, "TRIM"),	/* reducer */
	info_lkp_sentinel
};

static snmp_info_t vertiv_mib[] = {
	/* Standard IETF MIB items */
	snmp_info_default("device.description", ST_FLAG_STRING | ST_FLAG_RW, SU_INFOSIZE, ".1.3.6.1.2.1.1.1.0", NULL, SU_FLAG_OK | SU_FLAG_SEMI_STATIC, NULL),
	snmp_info_default("device.contact",     ST_FLAG_STRING | ST_FLAG_RW, SU_INFOSIZE, ".1.3.6.1.2.1.1.4.0", NULL, SU_FLAG_OK | SU_FLAG_SEMI_STATIC, NULL),
	snmp_info_default("device.location",    ST_FLAG_STRING | ST_FLAG_RW, SU_INFOSIZE, ".1.3.6.1.2.1.1.6.0", NULL, SU_FLAG_OK | SU_FLAG_SEMI_STATIC, NULL),

	/* Device Identification from vendor MIB */
	snmp_info_default("device.mfr",    ST_FLAG_STRING, 1.0, VERTIV_BASEOID ".2.1.1.0", NULL, SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("device.model",  ST_FLAG_STRING, 1.0, VERTIV_BASEOID ".2.4.2.1.4.1", NULL, SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("device.serial", ST_FLAG_STRING, 1.0, VERTIV_BASEOID ".2.4.2.1.7.1", NULL, SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("ups.firmware",  ST_FLAG_STRING, 1.0, VERTIV_BASEOID ".2.4.2.1.5.1", NULL, SU_FLAG_OK | SU_FLAG_STATIC, NULL),

	/* Extended Identification */
	snmp_info_default("device.type",   ST_FLAG_STRING, 1.0, VERTIV_BASEOID ".3.9.20.1.20.1.2.1.4553", NULL, SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("ups.mfr",       ST_FLAG_STRING, 1.0, VERTIV_BASEOID ".3.9.20.1.20.1.2.1.4333", NULL, SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("ups.model",     ST_FLAG_STRING, 1.0, VERTIV_BASEOID ".3.9.20.1.20.1.2.1.4240", NULL, SU_FLAG_OK | SU_FLAG_STATIC, NULL),

	/* UPS Measurements & Topology (High-precision) */
	snmp_info_default("ups.load",      0, 1.0, VERTIV_VAL_OID ".5861", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("ups.temperature", 0, 1.0, VERTIV_BASEOID ".3.9.30.1.10.1.2.1.4291", NULL, SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("ups.type",      ST_FLAG_STRING, 1.0, VERTIV_BASEOID ".3.9.20.1.20.1.2.1.6199", NULL, SU_FLAG_OK | SU_FLAG_STATIC, NULL),

	/* Battery Data */
	snmp_info_default("battery.charge",          0, 1.0, VERTIV_VAL_OID ".4153", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	/* Multiplier 60.0 converts UPS minutes to NUT seconds */
	snmp_info_default("battery.runtime",         0, 60.0, VERTIV_VAL_OID ".4150", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("battery.voltage",         0, 1.0, VERTIV_VAL_OID ".4148", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("battery.voltage.nominal", 0, 1.0, VERTIV_VAL_OID ".6189", "", SU_FLAG_OK | SU_FLAG_STATIC, NULL),

	/* Power Quality - Scaled (0.1) for high precision decimal values (tenths of Volts/Amps/Hz) */
	snmp_info_default("input.voltage",           0, 0.1, VERTIV_VAL_OID ".4096", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("input.current",           0, 0.1, VERTIV_VAL_OID ".4113", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("input.frequency",         0, 0.1, VERTIV_VAL_OID ".4105", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("input.voltage.nominal",   0, 1.0, VERTIV_VAL_OID ".4102", "", SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("input.current.nominal",   0, 1.0, VERTIV_VAL_OID ".4104", "", SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("input.frequency.nominal", 0, 1.0, VERTIV_VAL_OID ".4103", "", SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("output.voltage",          0, 0.1, VERTIV_VAL_OID ".4385", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("output.current",          0, 0.1, VERTIV_VAL_OID ".4204", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("output.frequency",        0, 0.1, VERTIV_VAL_OID ".4207", "", SU_FLAG_OK | SU_FLAG_NEGINVALID, NULL),
	snmp_info_default("output.realpower",        0, 1.0, VERTIV_OUTPUT_WATTS, NULL, SU_FLAG_OK | SU_FLAG_NAINVALID, NULL),
	snmp_info_default("output.power",            0, 1.0, VERTIV_OUTPUT_VA, NULL, SU_FLAG_OK | SU_FLAG_NAINVALID, NULL),
	snmp_info_default("output.voltage.nominal",  0, 1.0, VERTIV_VAL_OID ".4260", "", SU_FLAG_OK | SU_FLAG_STATIC, NULL),
	snmp_info_default("output.power.nominal",    0, 1.0, VERTIV_VAL_OID ".4264", "", SU_FLAG_OK | SU_FLAG_STATIC, NULL),

	/* UPS Status */
	snmp_info_default("ups.status", ST_FLAG_STRING, SU_INFOSIZE, VERTIV_VAL_OID ".4872", "", SU_STATUS_PWR | SU_FLAG_OK, vertiv_power_source_info),

	/* Beeper status and commands */
	snmp_info_default("ups.beeper.status", ST_FLAG_STRING, SU_INFOSIZE, VERTIV_BEEPER_OID, "", SU_FLAG_UNIQUE, vertiv_beeper_status_info),

	snmp_info_default("beeper.disable", 0, 1, VERTIV_BEEPER_OID, "2", SU_TYPE_CMD, NULL),
	snmp_info_default("beeper.enable",  0, 1, VERTIV_BEEPER_OID, "1", SU_TYPE_CMD, NULL),

#ifdef VERTIV_WITH_IETF_BEEPER_FALLBACK
	/* IETF MIB fallback */
	snmp_info_default("ups.beeper.status", ST_FLAG_STRING, SU_INFOSIZE, "1.3.6.1.2.1.33.1.9.8.0", "", SU_FLAG_UNIQUE, ietf_beeper_status_info),
#if 0
	snmp_info_default("beeper.disable", 0, 1, "1.3.6.1.2.1.33.1.9.8.0", "1", SU_TYPE_CMD, NULL),
	snmp_info_default("beeper.enable",  0, 1, "1.3.6.1.2.1.33.1.9.8.0", "2", SU_TYPE_CMD, NULL),
#endif
	snmp_info_default("beeper.mute",    0, 1, "1.3.6.1.2.1.33.1.9.8.0", "3", SU_TYPE_CMD, NULL),
#endif	/* VERTIV_WITH_IETF_BEEPER_FALLBACK */

	/* Shutdown / Restart Control
	 * NOTE: Other sources suggest
	 *   "ups.delay.shutdown" => VERTIV_BASEOID ".3.3.5.1.0"
	 *   "ups.delay.start"    => VERTIV_BASEOID ".3.3.5.2.0"
	 */
	snmp_info_default("ups.delay.shutdown", ST_FLAG_RW, 1.0, VERTIV_VAL_OID ".5814", "", SU_TYPE_TIME | SU_FLAG_OK, NULL),
	snmp_info_default("ups.delay.start",    ST_FLAG_RW, 1.0, VERTIV_VAL_OID ".5816", "", SU_TYPE_TIME | SU_FLAG_OK, NULL),

	/* end of structure. */
	snmp_info_sentinel
};

static alarms_info_t vertiv_alarms[] = {
	{ VERTIV_ALM_OID ".4168", "OB",    "Battery Discharging" },
	{ VERTIV_ALM_OID ".4162", "LB",    "Battery Low" },
	{ VERTIV_ALM_OID ".5806", "OVER",  "Output Overload" },
	{ VERTIV_ALM_OID ".6182", "RB",    "Replace Battery" },
	{ VERTIV_ALM_OID ".4233", "FAULT", "Inverter Failure" },
	{ VERTIV_ALM_OID ".4310", "OT",    "Over Temperature" },
	{ VERTIV_ALM_OID ".4215", "OFF",   "UPS Output Off" },
	{ NULL, NULL, NULL }
};

mib2nut_info_t vertiv = {
	"vertiv",
	VERTIV_MIB_VERSION,
	VERTIV_PWRSTATUS_OID,/* Optional Power Status OID */
	VERTIV_ID_OID,      /* Model Name OID */
	vertiv_mib,
	VERTIV_BASEOID,     /* SysOID fingerprint */
	vertiv_alarms
};
