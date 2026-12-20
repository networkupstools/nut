/* nutdrv_qx.c - Driver for USB and serial UPS units with Q* protocols
 *
 * Copyright (C)
 *   2013 Daniele Pezzini <hyouko@gmail.com>
 *   2016 Eaton
 * Based on:
 *  usbhid-ups.c - Copyright (C)
 *    2003-2012 Arnaud Quette <arnaud.quette@gmail.com>
 *    2005      John Stamp <kinsayder@hotmail.com>
 *    2005-2006 Peter Selinger <selinger@users.sourceforge.net>
 *    2007-2009 Arjen de Korte <adkorte-guest@alioth.debian.org>
 *  blazer.c - Copyright (C)
 *    2008-2009 Arjen de Korte <adkorte-guest@alioth.debian.org>
 *    2012      Arnaud Quette <ArnaudQuette@Eaton.com>
 *  blazer_ser.c - Copyright (C)
 *    2008      Arjen de Korte <adkorte-guest@alioth.debian.org>
 *  blazer_usb.c - Copyright (C)
 *    2003-2009 Arjen de Korte <adkorte-guest@alioth.debian.org>
 *    2011-2012 Arnaud Quette <arnaud.quette@free.fr>
 *  Masterguard additions
 *    2020-2021 Edgar Fuß, Mathematisches Institut der Universität Bonn <ef@math.uni-bonn.de>
 *  Armac (Richcomm-variant) additions
 *    2021      Tomasz Fortuna <bla@thera.be>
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

#include "config.h"
#include <ctype.h>
#include "main.h"
#include "attribute.h"
#include "nut_float.h"
#include "nut_stdint.h"

/* note: QX_USB/QX_SERIAL set through Makefile */
#ifdef QX_USB
#	include "nut_libusb.h" /* also includes "usb-common.h" */

#	ifdef QX_SERIAL
#		define DRIVER_NAME	"Generic Q* USB/Serial driver"
#	else
#		define	DRIVER_NAME	"Generic Q* USB driver"
#	endif	/* QX_SERIAL */
#else
#	define DRIVER_NAME	"Generic Q* Serial driver"
#endif	/* QX_USB */

#define DRIVER_VERSION	"0.59"

#ifdef QX_SERIAL
#	include "serial.h"
#	define SER_WAIT_SEC	1	/* 3 seconds for Best UPS */
#endif	/* QX_SERIAL */

#include "nutdrv_qx.h"

/* == Subdrivers == */
/* Include all known subdrivers */
#include "nutdrv_qx_bestups.h"
#include "nutdrv_qx_hunnox.h"
#include "nutdrv_qx_innovart31.h"
#include "nutdrv_qx_innovart33.h"
#include "nutdrv_qx_innovatae.h"
#include "nutdrv_qx_mecer.h"
#include "nutdrv_qx_megatec.h"
#include "nutdrv_qx_megatec-old.h"
#include "nutdrv_qx_mustek.h"
#include "nutdrv_qx_omron.h"
#include "nutdrv_qx_q1.h"
#include "nutdrv_qx_ebkpro.h"
#include "nutdrv_qx_q2.h"
#include "nutdrv_qx_q6.h"
#include "nutdrv_qx_voltronic.h"
#include "nutdrv_qx_voltronic-qs.h"
#include "nutdrv_qx_voltronic-qs-hex.h"
#include "nutdrv_qx_voltronic-axpert.h"
#include "nutdrv_qx_zinto.h"
#include "nutdrv_qx_masterguard.h"
#include "nutdrv_qx_ablerex.h"
#include "nutdrv_qx_gtec.h"
#include "nutdrv_qx_santak.h"

/* Reference list of available non-USB subdrivers */
static subdriver_t	*subdriver_list[] = {
	/* Vendor-ID-gated before command-based protocol probes */
	&omron_subdriver,
	&voltronic_subdriver,
	&voltronic_axpert_subdriver,
	&voltronic_qs_subdriver,
	&voltronic_qs_hex_subdriver,
	&mustek_subdriver,
	&megatec_old_subdriver,
	&bestups_subdriver,
	&mecer_subdriver,
	&megatec_subdriver,
	&zinto_subdriver,
	&masterguard_subdriver,
	&hunnox_subdriver,
	&ebkpro_subdriver,
	&ablerex_subdriver,
	&santak_subdriver,
	&innovart31_subdriver,
	&innovart33_subdriver,
	&innovatae_subdriver,
	&q2_subdriver,
	&q6_subdriver,
	&gtec_subdriver,
	/* Fallback Q1 subdriver */
	&q1_subdriver,
	NULL
};


/* == Driver description structure == */
upsdrv_info_t	upsdrv_info = {
	DRIVER_NAME,
	DRIVER_VERSION,
	"Daniele Pezzini <hyouko@gmail.com>" \
	"Arnaud Quette <arnaud.quette@gmail.com>" \
	"John Stamp <kinsayder@hotmail.com>" \
	"Peter Selinger <selinger@users.sourceforge.net>" \
	"Arjen de Korte <adkorte-guest@alioth.debian.org>" \
	"Edgar Fuß <ef@math.uni-bonn.de>",
	DRV_BETA,
#ifdef QX_USB
	{ &comm_upsdrv_info, NULL }
#else
	{ NULL }
#endif	/* QX_USB */
};

/* == Data walk modes == */
typedef enum {
	QX_WALKMODE_INIT = 0,
	QX_WALKMODE_QUICK_UPDATE,
	QX_WALKMODE_FULL_UPDATE
} walkmode_t;


/* == Global vars == */
/* Pointer to the active subdriver object (changed in subdriver_matcher() function) */
static subdriver_t	*subdriver = NULL;

static long	pollfreq = DEFAULT_POLLFREQ;
static unsigned int	ups_status = 0;
static bool_t	data_has_changed = FALSE;	/* for SEMI_STATIC data polling */

static time_t	lastpoll;	/* Timestamp the last polling */

#if defined(QX_USB) && !defined(TESTING)
static int	hunnox_step = 0;
#endif	/* QX_USB && !TESTING */

#if defined(QX_USB) && defined(QX_SERIAL)
static int	is_usb = 0;	/* Whether the device is connected through USB (1) or serial (0) */
#endif	/* QX_USB && QX_SERIAL */

static struct {
	char	command[SMALLBUF];	/* Command sent to the UPS to get answer/to execute an instant command */
	char	answer[SMALLBUF];	/* Answer from the UPS, filled at runtime */
} previous_item = { "", "" };	/* Hold the values of the item processed just before the actual one */


/* Commands the UPS answered during QX_WALKMODE_INIT */
typedef struct {
	const char	**commands;
	size_t	count;
	size_t	size;
} qx_answered_t;

/* == Support functions == */
static int	subdriver_matcher(void);
static ssize_t	qx_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen);
static int	qx_process_answer(item_t *item, const size_t len); /* returns just 0 or -1 */
static void	qx_init_note_answered(qx_answered_t *answered, const char *command);
static void	qx_init_skip_unanswered(qx_answered_t *answered);
static bool_t	qx_ups_walk(walkmode_t mode);
static void	ups_status_set(void);
static void	ups_alarm_set(void);
static void	qx_set_var(item_t *item);


/* == Struct & data for status processing == */
typedef struct {
	const char	*status_str;			/* UPS status string */
	const unsigned int	status_mask;	/* UPS status mask */
} status_lkp_t;

static status_lkp_t	status_info[] = {
	/* Map status strings to bit masks */
	{ "OL", STATUS(OL) },
	{ "LB", STATUS(LB) },
	{ "RB", STATUS(RB) },
	{ "CHRG", STATUS(CHRG) },
	{ "DISCHRG", STATUS(DISCHRG) },
	{ "BYPASS", STATUS(BYPASS) },
	{ "CAL", STATUS(CALIB) },
	{ "OFF", STATUS(OFF) },
	{ "OVER", STATUS(OVER) },
	{ "TRIM", STATUS(TRIM) },
	{ "BOOST", STATUS(BOOST) },
	{ "FSD", STATUS(FSD) },
	{ NULL, 0 },
};


/* == battery.{charge,runtime} guesstimation == */
/* Support functions */
static int	qx_battery(void);
static int	qx_load(void);
static void	qx_initbattery(void);

/* Battery data */
static struct {
	double	packs;	/* Battery voltage multiplier */
	struct {
		double	act;	/* Actual runtime on battery */
		double	nom;	/* Nominal runtime on battery (full load) */
		double	est;	/* Estimated runtime remaining (full load) */
		double	exp;	/* Load exponent */
	} runt;
	struct {
		double	act;	/* Actual battery voltage */
		double	high;	/* Battery float voltage */
		double	nom;	/* Nominal battery voltage */
		double	low;	/* Battery low voltage */
	} volt;
	struct {
		double	act;	/* Actual battery charge */
		long	time;	/* Recharge time from empty to full */
	} chrg;
} batt = { 1, { -1, -1, 0, 0 }, { -1, -1, -1, -1 }, { -1, 43200 } };

/* Load data */
static struct {
	double	act;	/* Actual load (reported by the UPS) */
	double	low;	/* Idle load */
	double	eff;	/* Effective load */
} load = { 0, 0.1, 1 };

static time_t	battery_lastpoll = 0;
static int	battery_voltage_reports_one_pack = 0, battery_voltage_reports_one_pack_considered = 0;

/* Optionally multiply device-provided "battery.voltage" reading by
 * the "battery.packs" (reading or common override setting) to end up
 * with the dstate value representing the voltage of battery assembly,
 * not that of a single cell/pack (different devices report different
 * physically meaningful values for that reading).
 * This shared method can be referenced from subdriver mapping tables.
 */
int qx_multiply_battvolt(item_t *item, char *value, const size_t valuelen) {
	float s = 0;

	/* Adjusted here or not, this method was called at all
	 * and other code should not multiply again! */
	battery_voltage_reports_one_pack_considered = 1;
	if (!battery_voltage_reports_one_pack || batt.packs < 2) {
		/* (We assume by default that) this device already reports
		 * the sum-total voltage for the battery assembly - so just
		 * pass it on unmodified.
		 * Or we can't reasonably use a "batt.packs" anyway.
		 */
		snprintf(value, valuelen, "%s", item->value);
		return 0;
	}

	if (sscanf(item->value, "%f", &s) != 1) {
		upsdebugx(2, "unparsable ss.ss %s", item->value);
		return -1;
	}

	snprintf(value, valuelen, "%.2f", s * batt.packs);
	return 0;
}

/* Convert kilo-values to their full representation */
int qx_multiply_x1000(item_t *item, char *value, const size_t valuelen) {
	float s = 0;

	if (sscanf(item->value, "%f", &s) != 1) {
		upsdebugx(2, "unparsable ss.ss %s", item->value);
		return -1;
	}

	snprintf(value, valuelen, "%.2f", s * 1000.0);
	return 0;
}

/* Convert minutes to seconds */
int qx_multiply_m2s(item_t *item, char *value, const size_t valuelen) {
	float s = 0;

	if (sscanf(item->value, "%f", &s) != 1) {
		upsdebugx(2, "unparsable ss.ss %s", item->value);
		return -1;
	}

	snprintf(value, valuelen, "%.0f", s * 60.0);
	return 0;
}

static void analyze_mapping_usage(void) {
	/* Check if the subdriver code (mappings) and the device report
	 * sit together well. Note that for yet-unknown concepts, the
	 * NUT driver developers can either raise a discussion on how
	 * to best formalize that concept via docs/nut-names.txt, or
	 * temporarily place them into "experimental.*" or "unmapped.*"
	 * namespaces.
	 *
	 * Later also check that all defined mappings were used?
	 * TBH, this is unlikely in practice, so of little value
	 * (unless we are troubleshooting and under 5 or 10 data
	 * points are served from actually the device, and not
	 * from user configs or driver fallbacks).
	 *
	 * See also: similar methods in usbhid-ups and snmp-ups.
	 */
	size_t	unused_count = 0, known_mappings = 0;
	size_t	unused_bufsize = LARGEBUF, unused_prevlen = 0, used_mappings = 0;
	int	ret_printf;
	char	*unused_names = NULL;
	item_t	*item;

	/* FIXME? this activity is limited to when debugging is enabled, even
	 *  if some of the messages below can be posted visibly at level 0.
	 */
	if (nut_debug_level < 1)
		return;

	upsdebugx(1, "%s: checking if the subdriver code (mappings) "
		"consults all data points from the device report",
		__func__);

	if (!subdriver->qx2nut) {
		upsdebugx(1, "%s: SKIP: subdriver->qx2nut==null", __func__);
		return;
	}

	unused_names = (char *)xcalloc(unused_bufsize, sizeof(char));

	for (item = subdriver->qx2nut; item->info_type != NULL; item++) {
		if (!item)
			continue;

		known_mappings++;

		if (item->qxflags & QX_FLAG_MAPPING_HANDLED) {
			used_mappings++;
		} else {
			const char	*pName = item->info_type;
			const char	*pType = (item->qxflags & QX_FLAG_CMD ? "cmd" : "data");
			int	retry = 0;

			/* Keep aliases for code similarity with usbhid-ups and nutdrv_qx */
			char	**pNames = &unused_names;
			size_t	*pCount = &unused_count, *pPrevLen = &unused_prevlen, *pBufSize = &unused_bufsize;

			if (!pName) {
				upsdebugx(2, "%s: error getting a data point name, skipped", __func__);
				continue;
			}

			/* We may overflow the pre-allocated buffer,
			 * so we loop here until snprintf() succeeds
			 * or we are known to have failed completely.
			 */
			do {
				retry = 0;
				if (!*pNames) {
					break;
				}

				upsdebugx(5, "%s: adding '%s (%s)' (%" PRIuSIZE " bytes) "
					"to buffer of %" PRIuSIZE "/%" PRIuSIZE " bytes",
					__func__, NUT_STRARG(pName), NUT_STRARG(pType),
					pName ? strlen(pName) : 0,
					*pPrevLen, *pBufSize);

				ret_printf = snprintf(*pNames + *pPrevLen, *pBufSize - *pPrevLen - 1, "%s%s (%s)",
					*pCount ? ", " : "", NUT_STRARG(pName), NUT_STRARG(pType));

				upsdebugx(6, "%s: snprintf() returned %d", __func__, ret_printf);
				(*pNames)[*pBufSize - 1] = '\0';

				if (ret_printf < 0) {
					upsdebugx(1, "%s: error collecting names, might not report unused descriptor names", __func__);
				} else if ((size_t)ret_printf + *pPrevLen >= *pBufSize) {
					if (*pBufSize < SIZE_MAX - LARGEBUF) {
						*pBufSize = *pBufSize + LARGEBUF;
						upsdebugx(1, "%s: buffer overflowed, trying to re-allocate as %" PRIuSIZE, __func__, *pBufSize);
							*pNames = (char *)realloc(*pNames, *pBufSize);

						if (!*pNames) {
							upsdebugx(1, "%s: buffer overflowed, will not report unused descriptor names", __func__);
						} else {
							upsdebugx(5, "%s: buffer overflowed, but reallocated successfully - retrying", __func__);
							/* Retry this loop */
							retry = 1;
						}
					} else {
						upsdebugx(1, "%s: buffer overflowed, might not report unused descriptor names", __func__);
					}
				} else {
					*pPrevLen += (size_t)ret_printf;
				}
			} while (retry);

			*pCount = *pCount + 1;
		}
	}

	if (unused_count) {
		upsdebugx(1, "%s: %" PRIuSIZE " items are present in the "
			"mapping table for the SNMP UPS, but %" PRIuSIZE " "
			"of them were completely not used by name via the "
			"mapping defined in the selected NUT subdriver %s: %s",
			__func__, known_mappings, unused_count,
			NUT_STRARG(subdriver->name), NUT_STRARG(unused_names));
	}

	if (unused_names)
		free(unused_names);

	/* We arbitrarily declare that having under 10 known or used
	 * mappings is few enough to be loud about this */
	if (known_mappings < 10 || used_mappings < 10) {
		upsdebugx(0,
			"%s: %" PRIuSIZE " mapping entries are defined, and "
			"%" PRIuSIZE " were actually used from SNMP walk, "
			"in the selected NUT subdriver %s",
			__func__, known_mappings, used_mappings,
			NUT_STRARG(subdriver->name));

		upsdebugx(0, "Please check if there is a newer version of NUT available "
			"(may be not packaged for your distribution yet), try a custom "
			"build of development branch to test latest driver code per "
			"%s/docs/user-manual.chunked/_installation_instructions.html#Installing_inplace, "
			"and see %s/docs/developer-guide.chunked/new-drivers.html#nutdrv_qx-subdrivers "
			"for suggestions how you can help improve this driver.",
			NUT_WEBSITE_BASE, NUT_WEBSITE_BASE);
	}
}

/* Fill batt.volt.act and guesstimate the battery charge
 * if it isn't already available. */
static int	qx_battery(void)
{
	const char	*val = dstate_getinfo("battery.voltage");

	if (!val) {
		upsdebugx(2, "%s: unable to get battery.voltage", __func__);
		return -1;
	}

	batt.volt.act = strtod(val, NULL);
	if (!battery_voltage_reports_one_pack_considered) {
		batt.volt.act *= batt.packs;
	}

	if (d_equal(batt.chrg.act, -1) && batt.volt.low > 0 && batt.volt.high > batt.volt.low) {

		batt.chrg.act = 100 * (batt.volt.act - batt.volt.low) / (batt.volt.high - batt.volt.low);

		if (batt.chrg.act < 0) {
			batt.chrg.act = 0;
		}

		if (batt.chrg.act > 100) {
			batt.chrg.act = 100;
		}

		dstate_setinfo("battery.charge", "%.0f", batt.chrg.act);

	}

	return 0;
}

/* Load for battery.{charge,runtime} from runtimecal */
static int	qx_load(void)
{
	const char	*val = dstate_getinfo("ups.load");

	if (!val) {
		upsdebugx(2, "%s: unable to get ups.load", __func__);
		return -1;
	}

	load.act = strtod(val, NULL);

	load.eff = pow(load.act / 100, batt.runt.exp);

	if (load.eff < load.low) {
		load.eff = load.low;
	}

	return 0;
}

/* Init known (readings, configs) and guessed (if needed) battery related values */
static void	qx_initbattery(void)
{
	const char	*val;
	int batt_packs_known = 0;

	val = dstate_getinfo("battery.voltage.high");
	if (val) {
		batt.volt.high = strtod(val, NULL);
	}

	val = dstate_getinfo("battery.voltage.low");
	if (val) {
		batt.volt.low = strtod(val, NULL);
	}

	val = dstate_getinfo("battery.voltage.nominal");
	if (val) {
		batt.volt.nom = strtod(val, NULL);
	}

	/* If no values are available for both battery.voltage.{low,high}
	 * either from the UPS or provided by the user in ups.conf,
	 * but nominal battery.voltage.nom is known,
	 * try to guesstimate them, but announce it! */
	if ( (!d_equal(batt.volt.nom, -1)) && (d_equal(batt.volt.low, -1) || d_equal(batt.volt.high, -1))) {

		upslogx(LOG_INFO, "No values for battery high/low voltages");

		/* Basic formula, which should cover most cases */
		batt.volt.low = 104 * batt.volt.nom / 120;
		/* Per https://www.csb-battery.com.tw/english/01_product/02_detail.php?fid=17&pid=113
		 * a nominally 12V battery can have "float charging voltage"
		 * at 13.5-13.8V and an "equalization charging voltage" (e.g.
		 * to desulphurize) at 14-15V. Note that per nut-names.txt,
		 * the "battery.voltage.high" is the practical 100% charge
		 * value (so equal or a bit less than actual battery.voltage
		 * reported by the device, when the situation is healthy);
		 * it is not the voltage that the battery CAN reach on the
		 * brink of boiling out:
		 */
		batt.volt.high = 130 * batt.volt.nom / 120;

		/* Publish these data too */
		dstate_setinfo("battery.voltage.low", "%.2f", batt.volt.low);
		dstate_setinfo("battery.voltage.high", "%.2f", batt.volt.high);

		upslogx(LOG_INFO, "Using 'guesstimation' (low: %f, high: %f)!",
			batt.volt.low, batt.volt.high);

	}

	val = dstate_getinfo("battery.packs");
	if (val && (strspn(val, "0123456789 .") == strlen(val))) {
		batt.packs = strtod(val, NULL);
		batt_packs_known = 1;
	}

	if (testvar("battery_voltage_reports_one_pack")) {
		battery_voltage_reports_one_pack = 1;
		/* If we already have a battery.voltage reading from the device,
		 * it is not yet "adjusted" to consider the multiplication for
		 * packs (if known; if not - the guesswork and call below for
		 * qx_battery() should take care of it). Note that it is only
		 * a few lines above that we might have learned the user-set
		 * amount of battery packs and that they know the device only
		 * reports a single pack voltage in the protocol.
		 * Even if the qx_multiply_battvolt() method was called before
		 * and set the battery_voltage_reports_one_pack_considered flag,
		 * it is not too relevant until now *for maths*. However it is
		 * important to know that the mapping table for this subdriver
		 * does reference the adjustment method at all (which it would
		 * encounter and set the flag while querying battery.voltage
		 * from device and having a non-NULL reading now).
		 */
		if (battery_voltage_reports_one_pack_considered) {
			val = dstate_getinfo("battery.voltage");
			if (val && batt_packs_known && batt.packs > 1) {
				batt.volt.act = strtod(val, NULL) * batt.packs;
				dstate_setinfo("battery.voltage", "%.2f", batt.volt.act);
			}
		}
	}

	/* Guesstimation: init values if not provided by device/overrides */
	if (!dstate_getinfo("battery.charge") || !dstate_getinfo("battery.runtime")) {

		if (!batt_packs_known) {

			/* qx_battery -> batt.volt.act */
			if (!qx_battery() && (!d_equal(batt.volt.nom, -1))) {

				const double	packs[] = { 120, 100, 80, 60, 48, 36, 30, 24, 18, 12, 8, 6, 4, 3, 2, 1, 0.5, -1 };
				int		i;

				/* The battery voltage will quickly return to
				 * at least the nominal value after discharging them.
				 * For overlapping battery.voltage.low/high ranges
				 * therefore choose the one with the highest multiplier. */
				for (i = 0; packs[i] > 0; i++) {

					if (packs[i] * batt.volt.act > 1.25 * batt.volt.nom) {
						continue;
					}

					if (packs[i] * batt.volt.act < 0.8 * batt.volt.nom) {
						upslogx(LOG_INFO,
							"Can't autodetect number of battery packs [%.0f/%.2f]",
							batt.volt.nom, batt.volt.act);
						break;
					}

					batt.packs = packs[i];
					upslogx(LOG_INFO,
						"Autodetected %.0f as number of battery packs [%.0f/%.2f]",
						batt.packs, batt.volt.nom, batt.volt.act);
					break;

				}

			} else {
				upslogx(LOG_INFO,
					"Can't autodetect number of battery packs [%.0f/%.2f]",
					batt.volt.nom, batt.volt.act);
			}

		}

		/* Update batt.{chrg,volt}.act */
		qx_battery();

		val = getval("runtimecal");
		if (val) {

			double	rh, lh, rl, ll;

			time(&battery_lastpoll);

			if (sscanf(val, "%lf,%lf,%lf,%lf", &rh, &lh, &rl, &ll) < 4) {
				fatalx(EXIT_FAILURE, "Insufficient parameters for runtimecal");
			}

			if ((rl < rh) || (rh <= 0)) {
				fatalx(EXIT_FAILURE, "Parameter out of range (runtime)");
			}

			if ((lh > 100) || (ll > lh) || (ll <= 0)) {
				fatalx(EXIT_FAILURE, "Parameter out of range (load)");
			}

			batt.runt.exp = log(rl / rh) / log(lh / ll);
			upsdebugx(2, "%s: battery runtime exponent: %.3f",
				__func__, batt.runt.exp);

			batt.runt.nom = rh * pow(lh / 100, batt.runt.exp);
			upsdebugx(2, "%s: battery runtime nominal: %.1f",
				__func__, batt.runt.nom);

		} else {

			upslogx(LOG_INFO, "Battery runtime will not be calculated "
				"(runtimecal not set)");
			return;

		}

		val = dstate_getinfo("battery.charge");
		if (!val && (!d_equal(batt.volt.nom, -1))) {
			batt.volt.low = batt.volt.nom;
			batt.volt.high = 1.15 * batt.volt.nom;

			if (qx_battery())
				fatalx(EXIT_FAILURE, "Initial battery charge undetermined");

			val = dstate_getinfo("battery.charge");
		}

		if (val) {
			batt.runt.est = batt.runt.nom * strtod(val, NULL) / 100;
			upsdebugx(2, "%s: battery runtime estimate: %.1f",
				__func__, batt.runt.est);
		} else {
			fatalx(EXIT_FAILURE, "Initial battery charge undetermined");
		}

		val = getval("chargetime");
		if (val) {
			batt.chrg.time = strtol(val, NULL, 10);

			if (batt.chrg.time <= 0) {
				fatalx(EXIT_FAILURE, "Charge time out of range [1..s]");
			}

			upsdebugx(2, "%s: battery charge time: %ld",
				__func__, batt.chrg.time);
		} else {
			upslogx(LOG_INFO,
				"No charge time specified, "
				"using built in default [%ld seconds]",
				batt.chrg.time);
		}

		val = getval("idleload");
		if (val) {
			load.low = strtod(val, NULL) / 100;

			if ((load.low <= 0) || (load.low > 1)) {
				fatalx(EXIT_FAILURE, "Idle load out of range [0..100]");
			}

			upsdebugx(2,
				"%s: minimum load used (idle): %.3f",
				__func__, load.low);
		} else {
			upslogx(LOG_INFO,
				"No idle load specified, using built in default [%.1f %%]",
				100 * load.low);
		}
	}
}


/* == USB communication subdrivers == */
#if defined(QX_USB) && !defined(TESTING)
static usb_communication_subdriver_t	*usb = &usb_subdriver;
static usb_dev_handle			*udev = NULL;
static USBDevice_t			usbdevice;
static USBDeviceMatcher_t		*reopen_matcher = NULL;
static USBDeviceMatcher_t		*regex_matcher = NULL;
static int				langid_fix = -1;

static int	(*subdriver_command)(const char *cmd, size_t cmdlen, char *buf, size_t buflen) = NULL;

/* -1: let the driver guess by USB ID; 0/1: explicit disable/enable */
static int	cypress_drain_quirk_setting = -1;
static bool_t	cypress_0665_5161_quirk = FALSE;

/* A command was sent but its reply was not read completely (consulted by
 * the 0665:5161 quirk): the rest of that reply may still be on its way. */
static bool_t	cypress_reply_outstanding = FALSE;

/* Stale data before a command was logged; not again until the input
 * endpoint was found idle before a command */
static bool_t	cypress_stale_reported = FALSE;

/* Not a libusb code: returned by a USB transport when the device's replies
 * stay out of step with the commands and draining could not fix that */
#define QX_USB_ERROR_DESYNC	-1000

/* Most input reports discarded before a command: the ones queued in the
 * bridge (it keeps up to 8) plus the rest of a late reply fit within this */
#define CYPRESS_0665_5161_FLUSH_REPORTS	32
/* Longer than all reports of a long reply take to arrive: an endpoint which
 * stays busy for longer is not delivering a reply (ms) */
#define CYPRESS_0665_5161_FLUSH_BUDGET	3000
#define CYPRESS_0665_5161_FLUSH_TIMEOUT	25
/* Longer than the pauses a UPS makes between reports within one reply
 * (up to 160 ms were seen with a Voltronic unit) */
#define CYPRESS_0665_5161_RESYNC_QUIET	500
#define CYPRESS_REPLY_TIMEOUT			1000
#define CYPRESS_0665_5161_REPLY_TIMEOUT	3000

/* Cypress communication subdriver */
static int	cypress_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	char	tmp[SMALLBUF];
	size_t	tmplen;
	int	ret = 0;
	int	reply_timeout = CYPRESS_REPLY_TIMEOUT;
	size_t	i;
	const char	*cr;
	struct timeval	flush_start, flush_now;

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	/* Some USB devices with Cypress 0665:5161 can leave a reply from a previous
	 * command queued on the interrupt endpoint. Do not apply this device quirk
	 * to other Cypress-based UPSes.
	 */
	if (cypress_0665_5161_quirk) {
		reply_timeout = CYPRESS_0665_5161_REPLY_TIMEOUT;

		/* An idle endpoint is confirmed by a short read. But once a reply
		 * was left unread, or stale data turns up, more of it may still be
		 * on its way: wait until the UPS stays quiet for longer than it
		 * pauses within a reply. Taking the rest of a late reply for the
		 * reply to this command would put every later reply one command
		 * behind, and while nobody reads, the bridge keeps only the newest
		 * reports of a long reply (so its start gets lost).
		 *
		 * Read once more than the number of reports we accept, so a timeout
		 * confirms that the endpoint is empty. Do not send a command if it
		 * remains busy (for too many reports or for too long, as either
		 * would stall the driver): its reply could not be associated
		 * reliably.
		 */
		gettimeofday(&flush_start, NULL);
		for (i = 0; i <= CYPRESS_0665_5161_FLUSH_REPORTS; i++) {
			ret = usb_interrupt_read(udev, 0x81,
				(usb_ctrl_charbuf)tmp, 8,
				(cypress_reply_outstanding || i > 0)
					? CYPRESS_0665_5161_RESYNC_QUIET
					: CYPRESS_0665_5161_FLUSH_TIMEOUT);

			if (ret == LIBUSB_ERROR_TIMEOUT)
				break;

			/* An empty report is no reply to this command either:
			 * discard it like any other */
			if (ret < 0)
				return ret;

			/* Not elapsed_since_timeval(): the clock is read here,
			 * where the unit test can substitute it */
			gettimeofday(&flush_now, NULL);
			if (i == CYPRESS_0665_5161_FLUSH_REPORTS
			 || difftimeval(flush_now, flush_start) * 1000 > CYPRESS_0665_5161_FLUSH_BUDGET
			) {
				upsdebugx(1, "cypress: input endpoint stayed busy before %s", cmd);
				return QX_USB_ERROR_DESYNC;
			}

			upsdebugx(3, "cypress: discarded stale input report before %s", cmd);
		}

		if (i == 0) {
			cypress_stale_reported = FALSE;
		} else {
			/* Name the command by its readable start: commands of
			 * some protocols end with binary CRC bytes */
			size_t	cmdshown = 0;

			while (cmd[cmdshown] && isprint((unsigned char)cmd[cmdshown]))
				cmdshown++;

			if (!cypress_reply_outstanding && !cypress_stale_reported) {
				/* The device sent data unasked: log that once, not
				 * on every poll of a device which keeps doing it */
				upslogx(LOG_NOTICE, "cypress: discarded %" PRIuSIZE " stale input report(s) before %.*s: replies were out of step with commands",
					i, (int)cmdshown, cmd);
				cypress_stale_reported = TRUE;
			} else {
				/* The rest of an unread reply is expected (e.g. during
				 * protocol autodetection); stale data was logged already */
				upsdebugx(2, "cypress: discarded %" PRIuSIZE " input report(s) of %s before %.*s",
					i, cypress_reply_outstanding ? "an unread reply" : "stale data again",
					(int)cmdshown, cmd);
			}
		}
	}

	/* Until its reply was read completely */
	cypress_reply_outstanding = TRUE;

	/* Send command */
	memset(tmp, 0, sizeof(tmp));
	tmplen = cmdlen > sizeof(tmp) ? sizeof(tmp) : cmdlen;
	memcpy(tmp, cmd, tmplen);

	for (i = 0; i < tmplen; i += (size_t)ret) {

		/* Write data in 8-byte chunks */
		/* ret = usb->set_report(udev, 0, (unsigned char *)&tmp[i], 8); */
		ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE,
			0x09, 0x200, 0,
			(usb_ctrl_charbuf)&tmp[i], 8, 5000);

		if (ret <= 0) {
			upsdebugx(3, "send: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout",
				ret);
			return ret;
		}

	}

	upsdebugx(3, "send: %.*s", (int)strcspn(tmp, "\r"), tmp);

	/* Read reply */
	memset(buf, 0, buflen);

	for (i = 0; (i <= buflen-8) && (memchr(buf, '\r', buflen) == NULL); i += (size_t)ret) {

		/* Read data in 8-byte chunks */
		/* ret = usb->get_interrupt(udev, (unsigned char *)&buf[i], 8, 1000); */
		ret = usb_interrupt_read(udev,
			0x81,
			(usb_ctrl_charbuf)&buf[i], 8, reply_timeout);

		/* Any errors here mean that we are unable to read a reply
		 * (which will happen after successfully writing a command
		 * to the UPS) */
		if (ret <= 0) {
			upsdebugx(3, "read: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout",
				ret);
			return ret;
		}

		snprintf(tmp, sizeof(tmp), "read [% 3d]", (int)i);
		upsdebug_hex(5, tmp, &buf[i], (size_t)ret);

	}

	cr = (const char *)memchr(buf, '\r', i);
	if (cr)
		cypress_reply_outstanding = FALSE;	/* the reply was read completely */

	/* Bound the display by the bytes actually received: the reply
	 * need not contain a CR. An embedded NUL still stops "%.*s". */
	upsdebugx(3, "read: %.*s",
		(int)(cr ? (size_t)(cr - buf) : i), buf);

	if (i > INT_MAX) {
		upsdebugx(3, "%s: read too much (%" PRIuSIZE ")", __func__, i);
		return -1;
	}
	return (int)i;
}

/* SGS communication subdriver */
static int	sgs_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	char	tmp[SMALLBUF];
	int	ret = 0;
	size_t  i;

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	/* Send command */
	for (i = 0; i < cmdlen; i += (size_t)ret) {

		memset(tmp, 0, sizeof(tmp));

		/* i and cmdlen are size_t nominally, but diff is not large */
		ret = (int)((cmdlen - i) < 7 ? (cmdlen - i) : 7);

		/* ret is between 0 and 7 */
		tmp[0] = (char)ret;
		memcpy(&tmp[1], &cmd[i], (unsigned char)ret);

		/* Write data in 8-byte chunks */
		ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT | USB_TYPE_CLASS | USB_RECIP_INTERFACE,
			0x09, 0x200, 0,
			(usb_ctrl_charbuf)tmp, 8, 5000);

		if (ret <= 0) {
			upsdebugx(3, "send: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout",
				ret);
			return ret;
		}

		ret--;

	}

	upsdebugx(3, "send: %.*s", (int)strcspn(cmd, "\r"), cmd);

	/* Read reply */
	memset(buf, 0, buflen);

	for (i = 0; i <= buflen - 8; i += (size_t)ret) {

		memset(tmp, 0, sizeof(tmp));

		/* Read data in 8-byte chunks */
		ret = usb_interrupt_read(udev,
			0x81,
			(usb_ctrl_charbuf)tmp, 8, 1000);

		/* No error!!! */
		/* if (ret == -110) */
		if (ret == LIBUSB_ERROR_TIMEOUT)
			break;

		/* Any errors here mean that we are unable to read a reply
		 * (which will happen after successfully writing a command
		 * to the UPS) */
		if (ret <= 0) {
			upsdebugx(3, "read: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout",
				ret);
			return ret;
		}

		/* Every call to read returns 8 bytes
		 * -> actually returned bytes: */
		ret = tmp[0] <= 7 ? tmp[0] : 7;

		if (ret > 0)
			memcpy(&buf[i], &tmp[1], (unsigned char)ret);

		snprintf(tmp, sizeof(tmp), "read [% 3d]", (int)i);
		upsdebug_hex(5, tmp, &buf[i], (size_t)ret);

	}

	/* If the reply lacks the expected terminating CR, add it (if there's enough space) */
	if (i && memchr(buf, '\r', i) == NULL) {
		upsdebugx(4, "%s: the reply lacks the expected terminating CR.", __func__);
		if (i < buflen - 1) {
			upsdebugx(4, "%s: adding missing terminating CR.", __func__);
			buf[i++] = '\r';
			buf[i] = 0;
		}
	}

	upsdebugx(3, "read: %.*s", (int)strcspn(buf, "\r"), buf);

	if (i > INT_MAX) {
		upsdebugx(3, "%s: read too much (%" PRIuSIZE ")", __func__, i);
		return -1;
	}
	return (int)i;
}

/* Phoenix communication subdriver */
static int	phoenix_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	char	tmp[SMALLBUF];
	size_t	tmplen;
	int	ret;
	size_t	i;

	memset(tmp, 0, sizeof(tmp));

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	for (i = 0; i < 8; i++) {

		/* Read data in 8-byte chunks */
		/* ret = usb->get_interrupt(udev, (unsigned char *)tmp, 8, 1000); */
		ret = usb_interrupt_read(udev,
			0x81,
			(usb_ctrl_charbuf)tmp, 8, 1000);

		/* This USB to serial implementation is crappy.
		 * In order to read correct replies we need to flush the
		 * output buffers of the converter until we get no more
		 * data (e.g. it times out). */
		switch (ret)
		{
		case LIBUSB_ERROR_PIPE:	/* Broken pipe */
			usb_clear_halt(udev, 0x81);
			break;

		case LIBUSB_ERROR_TIMEOUT:	/* Connection timed out */
			break;

		default:
			break;
		}

		if (ret < 0) {
			upsdebugx(3, "flush: %s (%d)",
				nut_usb_strerror(ret), ret);
			break;
		}

		upsdebug_hex(4, "dump", tmp, (size_t)ret);

	}

	/* Send command */
	memset(tmp, 0, sizeof(tmp));
	tmplen = cmdlen > sizeof(tmp) ? sizeof(tmp) : cmdlen;
	memcpy(tmp, cmd, tmplen);

	for (i = 0; i < tmplen; i += (size_t)ret) {

		/* Write data in 8-byte chunks */
		/* ret = usb->set_report(udev, 0, (unsigned char *)&tmp[i], 8); */
		ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE,
			0x09, 0x200, 0, (usb_ctrl_charbuf)&tmp[i], 8, 1000);

		if (ret <= 0) {
			upsdebugx(3, "send: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout", ret);
			return ret;
		}

	}

	upsdebugx(3, "send: %.*s", (int)strcspn(tmp, "\r"), tmp);

	/* Read reply */
	memset(buf, 0, buflen);

	for (i = 0; (i <= buflen-8) && (memchr(buf, '\r', buflen) == NULL); i += (size_t)ret) {

		/* Read data in 8-byte chunks */
		/* ret = usb->get_interrupt(udev, (unsigned char *)&buf[i], 8, 1000); */
		ret = usb_interrupt_read(udev,
			0x81,
			(usb_ctrl_charbuf)&buf[i], 8, 1000);

		/* Any errors here mean that we are unable to read a reply
		 * (which will happen after successfully writing a command
		 * to the UPS) */
		if (ret <= 0) {
			upsdebugx(3, "read: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout", ret);
			return ret;
		}

		snprintf(tmp, sizeof(tmp), "read [% 3d]", (int)i);
		upsdebug_hex(5, tmp, &buf[i], (size_t)ret);

	}

	if (nut_debug_level >= 3) {
		/* Bound the display by the bytes actually received: the reply
		 * need not contain a CR. An embedded NUL still stops "%.*s".
		 * The guard mirrors the upsdebugx() macro, so the scan stays
		 * off the normal, non-debugging path. */
		const char	*cr = (const char *)memchr(buf, '\r', i);

		upsdebugx(3, "read: %.*s",
			(int)(cr ? (size_t)(cr - buf) : i), buf);
	}

	if (i > INT_MAX) {
		upsdebugx(3, "%s: read too much (%" PRIuSIZE ")", __func__, i);
		return -1;
	}
	return (int)i;
}

/* Ippon communication subdriver */
static int	ippon_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	char	tmp[64];
	char	*p;
	size_t	tmplen;
	int	ret;
	size_t	i, len;

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	/* Send command */
	memset(tmp, 0, sizeof(tmp));
	tmplen = cmdlen > sizeof(tmp) ? sizeof(tmp) : cmdlen;
	memcpy(tmp, cmd, tmplen);

	for (i = 0; i < tmplen; i += (size_t)ret) {

		/* Write data in 8-byte chunks */
		ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE,
			0x09, 0x2, 0, (usb_ctrl_charbuf)&tmp[i], 8, 1000);

		if (ret <= 0) {
			upsdebugx(3, "send: %s (%d)",
				(ret != LIBUSB_ERROR_TIMEOUT) ? nut_usb_strerror(ret) : "Connection timed out",
				ret);
			return ret;
		}

	}

	upsdebugx(3, "send: %.*s", (int)strcspn(tmp, "\r"), tmp);

	/* Read all 64 bytes of the reply in one large chunk */
	ret = usb_interrupt_read(udev,
		0x81,
		(usb_ctrl_charbuf)tmp, sizeof(tmp), 1000);

	/* Any errors here mean that we are unable to read a reply
	 * (which will happen after successfully writing a command
	 * to the UPS) */
	if (ret <= 0) {
		upsdebugx(3, "read: %s (%d)",
			(ret != LIBUSB_ERROR_TIMEOUT) ? nut_usb_strerror(ret) : "Connection timed out",
			ret);
		return ret;
	}

	/* As Ippon will always return 64 bytes in response,
	 * we have to calculate and return length of actual
	 * response data here.
	 * Empty response will look like 0x00 0x0D, otherwise
	 * it will be data string terminated by 0x0D. */

	p = (char *)memchr(tmp, '\r', (size_t)ret);
	if (p) {
		len = (size_t)(p - tmp) + 1;
	} else {
		/* If no CR was received, use a NUL found within the received bytes;
		 * otherwise treat every received byte as payload. */
		p = (char *)memchr(tmp, '\0', (size_t)ret);
		len = p ? (size_t)(p - tmp) : (size_t)ret;
	}

	upsdebug_hex(5, "read", tmp, len);
	upsdebugx(3, "read: %.*s",
		(int)(len && tmp[len - 1] == '\r' ? len - 1 : len), tmp);

	len = len < buflen ? len : buflen - 1;

	memset(buf, 0, buflen);
	memcpy(buf, tmp, len);

	/* If the reply lacks the expected terminating CR, add it (if there's enough space) */
	if (len && memchr(buf, '\r', len) == NULL) {
		upsdebugx(4, "%s: the reply lacks the expected terminating CR.", __func__);
		if (len < buflen - 1) {
			upsdebugx(4, "%s: adding missing terminating CR.", __func__);
			buf[len++] = '\r';
			buf[len] = 0;
		}
	}

	if (len > INT_MAX) {
		upsdebugx(3, "%s: read too much (%" PRIuSIZE ")", __func__, len);
		return -1;
	}
	return (int)len;
}

/* OMRON USB transport
 * The BN150T declares a 16-byte HID Output report. Each write sends one
 * complete report and rejects a short transfer. Reply parsing searches for a
 * terminator only within the bytes actually received because a full-length
 * reply need not contain a terminating NUL. Only the BN150T has been tested. */
#define	OMRON_REPORT_SIZE	16

static int	omron_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	char	tmp[64];
	char	*p;
	size_t	tmplen;
	int	ret;
	size_t	i, len;

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	/* Send command
	 * NOTE: the whole buffer is zeroed first, so that the padding sent
	 * after a command shorter than the chunk length is defined. */
	memset(tmp, 0, sizeof(tmp));
	tmplen = cmdlen > sizeof(tmp) ? sizeof(tmp) : cmdlen;
	memcpy(tmp, cmd, tmplen);

	/* Advance by a whole report, not by the transferred count: a report is
	 * only meaningful to the device as a unit, so a partial transfer cannot
	 * be resumed at a byte offset. This also keeps &tmp[i] plus a full
	 * report inside tmp[]. */
	for (i = 0; i < tmplen; i += OMRON_REPORT_SIZE) {

		/* The HID specification encodes Output report type 2 with report ID 0
		 * as 0x0200. OMRON-authored driver versions 1.00 and 1.02 instead use
		 * 0x0002, which was verified on the BN150T; preserve the tested value. */
		ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE,
			0x09, 0x0002, 0, (usb_ctrl_charbuf)&tmp[i],
			OMRON_REPORT_SIZE, 1000);

		if (ret <= 0) {
			upsdebugx(3, "send: %s (%d)",
				(ret != LIBUSB_ERROR_TIMEOUT) ? nut_usb_strerror(ret) : "Connection timed out",
				ret);
			return ret;
		}

		if (ret != OMRON_REPORT_SIZE) {
			upsdebugx(3, "send: short transfer (%d of %d bytes)",
				ret, OMRON_REPORT_SIZE);
			return -1;
		}

	}

	p = (char *)memchr(tmp, '\r', tmplen);
	upsdebugx(3, "send: %.*s", (int)(p ? (size_t)(p - tmp) : tmplen), tmp);

	/* Read the reply in one transfer of at most 64 bytes */
	ret = usb_interrupt_read(udev,
		0x81,
		(usb_ctrl_charbuf)tmp, sizeof(tmp), 1000);

	/* Any errors here mean that we are unable to read a reply
	 * (which will happen after successfully writing a command
	 * to the UPS) */
	if (ret <= 0) {
		upsdebugx(3, "read: %s (%d)",
			(ret != LIBUSB_ERROR_TIMEOUT) ? nut_usb_strerror(ret) : "Connection timed out",
			ret);
		return ret;
	}

	/* The transfer length is not the payload length: the reply is
	 * terminated by 0x0D, so the payload has to be measured here. */

	for (i = 0, len = 0; i < (size_t)ret; i++) {

		if (tmp[i] != '\r')
			continue;

		len = ++i;
		break;

	}

	/* If no CR was received, use a NUL found within the received bytes;
	 * otherwise treat every received byte as payload. */
	if (!len) {
		p = (char *)memchr(tmp, '\0', (size_t)ret);
		len = p ? (size_t)(p - tmp) : (size_t)ret;
	}

	upsdebug_hex(5, "read", tmp, len);
	upsdebugx(3, "read: %.*s",
		(int)(len && tmp[len - 1] == '\r' ? len - 1 : len), tmp);

	len = len < buflen ? len : buflen - 1;

	memset(buf, 0, buflen);
	memcpy(buf, tmp, len);

	/* If the reply lacks the expected terminating CR, add it (if there's enough space) */
	if (len && memchr(buf, '\r', len) == NULL) {
		upsdebugx(4, "%s: the reply lacks the expected terminating CR.", __func__);
		if (len < buflen - 1) {
			upsdebugx(4, "%s: adding missing terminating CR.", __func__);
			buf[len++] = '\r';
			buf[len] = 0;
		}
	}

	if (len > INT_MAX) {
		upsdebugx(3, "%s: read too much (%" PRIuSIZE ")", __func__, len);
		return -1;
	}
	return (int)len;
}

static int 	hunnox_protocol(int asking_for)
{
	char	buf[1030];

	int langid_fix_local = 0x0409;

	if (langid_fix != -1) {
		langid_fix_local = langid_fix;
	}

	switch (hunnox_step) {
		case 0:
			upsdebugx(3, "asking for: %02X", (unsigned int)0x00);
			usb_get_string(udev, 0x00,
				langid_fix_local, (usb_ctrl_charbuf)buf, 1026);
			usb_get_string(udev, 0x00,
				langid_fix_local, (usb_ctrl_charbuf)buf, 1026);
			usb_get_string(udev, 0x01,
				langid_fix_local, (usb_ctrl_charbuf)buf, 1026);
			usleep(10000);
			break;
		case 1:
			if (asking_for != 0x0d) {
				upsdebugx(3, "asking for: %02X", (unsigned int)0x0d);
				usb_get_string(udev, 0x0d,
					langid_fix_local, (usb_ctrl_charbuf)buf, 102);
			}
			break;
		case 2:
			if (asking_for != 0x03) {
				upsdebugx(3, "asking for: %02X", (unsigned int)0x03);
				usb_get_string(udev, 0x03,
					langid_fix_local, (usb_ctrl_charbuf)buf, 102);
			}
			break;
		case 3:
			if (asking_for != 0x0c && !testvar("novendor")) {
				upsdebugx(3, "asking for: %02X", (unsigned int)0x0c);
				usb_get_string(udev, 0x0c,
					langid_fix_local, (usb_ctrl_charbuf)buf, 102);
			}
			break;
		default:
			hunnox_step = 0;
	}
	hunnox_step++;
	if (hunnox_step > 3) {
		hunnox_step = 1;
	}

	return 0;
}

/* Krauler communication subdriver */
static int	krauler_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	/* Still not implemented:
	 * 0x6	T<n>	(don't know how to pass the parameter)
	 * 0x68 and 0x69 both cause shutdown after an undefined interval */
	const struct {
		const char	*str;	/* Megatec command */
		const int	index;	/* Krauler string index for this command */
		const char	prefix;	/* Character to replace the first byte in reply */
	} command[] = {
		{ "Q1\r", 0x03, '(' },
		{ "F\r", 0x0d, '#' },
		{ "I\r", 0x0c, '#' },
		{ "T\r", 0x04, '\r' },
		{ "TL\r", 0x05, '\r' },
		{ "Q\r", 0x07, '\r' },
		{ "C\r", 0x0b, '\r' },
		{ "CT\r", 0x0b, '\r' },
		{ NULL, 0, '\0' }
	};

	int	i;

	upsdebugx(3, "send: %.*s", (int)strcspn(cmd, "\r"), cmd);

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	for (i = 0; command[i].str; i++) {

		int	retry;

		if (strncmp(cmd, command[i].str, cmdlen)) {
			continue;
		}

		for (retry = 0; retry < 10; retry++) {

			int	ret;

			if (langid_fix != -1) {
				/* Apply langid_fix value */
				ret = usb_get_string(udev,
					command[i].index, langid_fix,
					(usb_ctrl_charbuf)buf, buflen);
			} else {
				ret = usb_get_string_simple(udev,
					command[i].index,
					(usb_ctrl_charbuf)buf, buflen);
			}

			if (ret <= 0) {
				upsdebugx(3, "read: %s (%d)",
					ret ? nut_usb_strerror(ret) : "timeout", ret);
				return ret;
			}

			/* This may serve in the future */
			upsdebugx(1, "received %d (%d)", ret, buf[0]);

			if (langid_fix != -1) {
				unsigned int	di, si, size;
				/* Limit this check, at least for now */
				/* Invalid receive size - message corrupted */
				if (ret != buf[0]) {
					upsdebugx(1, "size mismatch: %d / %d", ret, buf[0]);
					continue;
				}

				/* Simple unicode -> ASCII inplace conversion
				 * FIXME: this code is at least shared with mge-shut/libshut
				 * Create a common function? */
				size = (unsigned int)buf[0];
				for (di = 0, si = 2; si < size; si += 2) {

					if (di >= (buflen - 1))
						break;

					if (buf[si + 1])	/* high byte */
						buf[di++] = '?';
					else
						buf[di++] = buf[si];

				}

				/* Note: effective range of di should be unsigned char */
				buf[di] = 0;
				ret = (int)di;
			}

			/* If the reply lacks the expected terminating CR, add it (if there's enough space) */
			if (ret && memchr(buf, '\r', ret) == NULL) {
				upsdebugx(4, "%s: the reply lacks the expected terminating CR.", __func__);
				if ((size_t)ret < buflen - 1) {
					upsdebugx(4, "%s: adding missing terminating CR.", __func__);
					buf[ret++] = '\r';
					buf[ret] = 0;
				}
			}

			/* "UPS No Ack" has a special meaning */
			if (
				strcspn(buf, "\r") == 10 &&
				!strncasecmp(buf, "UPS No Ack", 10)
			) {
				upsdebugx(3, "read: %.*s", (int)strcspn(buf, "\r"), buf);
				continue;
			}

			/* Replace the first byte of what we received with the correct one */
			buf[0] = command[i].prefix;

			upsdebug_hex(5, "read", buf, (size_t)ret);
			upsdebugx(3, "read: %.*s", (int)strcspn(buf, "\r"), buf);

			return ret;

		}

		return 0;

	}

	/* Echo the unknown command back */
	upsdebugx(3, "read: %.*s", (int)strcspn(cmd, "\r"), cmd);
	return snprintf(buf, buflen, "%s", cmd);
}

/* Fabula communication subdriver */
static int	fabula_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	const struct {
		const char	*str;	/* Megatec command */
		const int	index;	/* Fabula string index for this command */
	} commands[] = {
		{ "Q1\r",	0x03, },	/* Status */
		{ "F\r",	0x0d, },	/* Ratings */
		{ "I\r",	0x0c, },	/* Vendor infos */
		{ "Q\r",	0x07, },	/* Beeper toggle */
		{ "C\r",	0x0a, },	/* Cancel shutdown/Load on [0x(0..F)A]*/
		{ NULL, 0 }
	};
	int	i, ret, index = 0;

	upsdebugx(3, "send: %.*s", (int)strcspn(cmd, "\r"), cmd);

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	for (i = 0; commands[i].str; i++) {

		if (strncmp(cmd, commands[i].str, cmdlen))
			continue;

		index = commands[i].index;
		break;

	}

	if (!index) {

		int	val2 = -1;
		double	val1 = -1;

		/* Shutdowns */
		if (
			sscanf(cmd, "S%lfR%d\r", &val1, &val2) == 2 ||
			sscanf(cmd, "S%lf\r", &val1) == 1
		) {

			double	delay;

			/* 0x(1+)0 -> shutdown.stayoff (SnR0000)
			 * 0x(1+)8 -> shutdown.return (Sn[Rm], m != 0)
			 *   [delay before restart is always 10 seconds]
			 * +0x10 (16dec) = next megatec delay
			 *   (min .5 = hex 0x1*; max 10 = hex 0xF*) -> n < 1 ? -> n += .1; n >= 1 ? -> n += 1 */

			/* delay: [.5..10] (-> seconds: [30..600]) */
			delay = val1 < .5 ? .5 : val1 > 10 ? 10 : val1;

			if (delay < 1)
				index = 16 + round((delay - .5) * 10) * 16;
			else
				index = 96 + (delay - 1) * 16;

			/* shutdown.return (Sn[Rm], m != 0) */
			if (val2)
				index += 8;

		/* Unknown commands */
		} else {

			/* Echo the unknown command back */
			upsdebugx(3, "read: %.*s", (int)strcspn(cmd, "\r"), cmd);
			return snprintf(buf, buflen, "%s", cmd);

		}

	}

	upsdebugx(4, "command index: 0x%02x", (unsigned int)index);

	/* Send command/Read reply */
	ret = usb_get_string_simple(udev, index, (usb_ctrl_charbuf)buf, buflen);

	if (ret <= 0) {
		upsdebugx(3, "read: %s (%d)",
			ret ? nut_usb_strerror(ret) : "timeout", ret);
		return ret;
	}

	/* If the reply lacks the expected terminating CR, add it (if there's enough space) */
	if (memchr(buf, '\r', ret) == NULL) {
		upsdebugx(4, "%s: the reply lacks the expected terminating CR.", __func__);
		if ((size_t)ret < buflen - 1) {
			upsdebugx(4, "%s: adding missing terminating CR.", __func__);
			buf[ret++] = '\r';
			buf[ret] = 0;
		}
	}

	upsdebug_hex(5, "read", buf, (size_t)ret);
	upsdebugx(3, "read: %.*s", (int)strcspn(buf, "\r"), buf);

	/* The UPS always replies "UPS No Ack" when a supported command
	 * is issued (either if it fails or if it succeeds).. */
	if (
		strcspn(buf, "\r") == 10 &&
		!strncasecmp(buf, "UPS No Ack", 10)
	) {
		/* ..because of that, always return 0 (with buf empty,
		 * as if it was a timeout): queries will see it as a failure,
		 * instant commands ('megatec' protocol) as a success */
		memset(buf, 0, buflen);
		return 0;
	}

	return ret;
}

/* Hunnox communication subdriver, based on Fabula code above so repeats
 * much of it currently. Possible future optimization is to refactor shared
 * code into new routines to be called from both (or more) methods.*/
static int	hunnox_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	/* The hunnox_patch was an argument in initial implementation of PR #638
	 * which added "hunnox" support; keeping it fixed here helps to visibly
	 * track the modifications compared to original fabula_command() e.g. to
	 * facilitate refactoring commented above, in the future.
	 */
/*	char hunnox_patch = 1; */
	const struct {
		const char	*str;	/* Megatec command */
		const int	index;	/* Fabula string index for this command */
	} commands[] = {
		{ "Q1\r",	0x03, },	/* Status */
		{ "F\r",	0x0d, },	/* Ratings */
		{ "I\r",	0x0c, },	/* Vendor infos */
		{ "Q\r",	0x07, },	/* Beeper toggle */
		{ "C\r",	0x0a, },	/* Cancel shutdown/Load on [0x(0..F)A]*/
		{ "BL\r",	0xf3, },	/* Battery charge */
		{ NULL, 0 }
	};
	int	i, ret, index = 0;

	upsdebugx(3, "send: %.*s", (int)strcspn(cmd, "\r"), cmd);

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	for (i = 0; commands[i].str; i++) {

		if (strncmp(cmd, commands[i].str, cmdlen))
			continue;

		index = commands[i].index;
		break;

	}

	if (!index) {

		int	val2 = -1;
		double	val1 = -1;

		/* Shutdowns */
		if (
			sscanf(cmd, "S%lfR%d\r", &val1, &val2) == 2 ||
			sscanf(cmd, "S%lf\r", &val1) == 1
		) {

			double	delay;

			/* 0x(1+)0 -> shutdown.stayoff (SnR0000)
			 * 0x(1+)8 -> shutdown.return (Sn[Rm], m != 0)
			 *   [delay before restart is always 10 seconds]
			 * +0x10 (16dec) = next megatec delay
			 *   (min .5 = hex 0x1*; max 10 = hex 0xF*) -> n < 1 ? -> n += .1; n >= 1 ? -> n += 1 */

			/* delay: [.5..10] (-> seconds: [30..600]) */
			delay = val1 < .5 ? .5 : val1 > 10 ? 10 : val1;

			if (delay < 1)
				index = 16 + round((delay - .5) * 10) * 16;
			else
				index = 96 + (delay - 1) * 16;

			/* shutdown.return (Sn[Rm], m != 0) */
			if (val2)
				index += 8;

		/* Unknown commands */
		} else {

			/* Echo the unknown command back */
			upsdebugx(3, "read: %.*s", (int)strcspn(cmd, "\r"), cmd);
			return snprintf(buf, buflen, "%s", cmd);

		}

	}

	upsdebugx(4, "command index: 0x%02x", (unsigned int)index);

/*	if (hunnox_patch) { */
		/* Enable lock-step protocol for Hunnox */
		if (hunnox_protocol(index) != 0) {
			return 0;
		}

		/* Seems that if we inform a large buffer, the USB locks.
		 * This value was captured from the Windows "official" client.
		 * Note this should not be a problem programmatically: it just
		 * means that the caller reserved a longer buffer that we need
		 * in practice to write a response into.
		 */
		if (buflen > 102) {
			buflen = 102;
		}
/*	} */

	/* Send command/Read reply */
	if (langid_fix != -1) {
		ret = usb_get_string(udev,
			index, langid_fix, (usb_ctrl_charbuf)buf, buflen);
	} else {
		ret = usb_get_string_simple(udev,
			index, (usb_ctrl_charbuf)buf, buflen);
	}

	if (ret <= 0) {
		upsdebugx(3, "read: %s (%d)",
			ret ? nut_usb_strerror(ret) : "timeout",
			ret);
		return ret;
	}

/*	if (hunnox_patch) { */
		if (langid_fix != -1) {
			unsigned int	di, si, size;

			/* Limit this check, at least for now */
			/* Invalid receive size - message corrupted */
			if (ret != buf[0]) {
				upsdebugx(1, "size mismatch: %d / %d", ret, buf[0]);
				return 0;
			}

			/* Simple unicode -> ASCII inplace conversion
			 * FIXME: this code is at least shared with mge-shut/libshut
			 * Create a common function? */
			size = (unsigned int)buf[0];
			for (di = 0, si = 2; si < size; si += 2) {
				if (di >= (buflen - 1))
					break;

				if (buf[si + 1])	/* high byte */
					buf[di++] = '?';
				else
					buf[di++] = buf[si];
			}

			/* Note: effective range of di should be unsigned char */
			buf[di] = 0;
			ret = (int)di;
		}
/*	} */

	upsdebug_hex(5, "read", buf, (size_t)ret);
	upsdebugx(3, "read: %.*s", (int)strcspn(buf, "\r"), buf);

	/* The UPS always replies "UPS No Ack" when a supported command
	 * is issued (either if it fails or if it succeeds).. */
	if (
		strcspn(buf, "\r") == 10 &&
		!strncasecmp(buf, "UPS No Ack", 10)
	) {
		/* ..because of that, always return 0 (with buf empty,
		 * as if it was a timeout): queries will see it as a failure,
		 * instant commands ('megatec' protocol) as a success */
		memset(buf, 0, buflen);
		return 0;
	}

	return ret;
}


/* EB Elettronica EBKPRO 1-3K / MEC0003 MegaUSB transport.
 * This is intentionally separate from Hunnox: MEC0003 uses different
 * USB string selectors, request lengths and command completion semantics.
 * Explicit subdriver=ebkpro is required (0001:0000 is not a unique VID:PID).
 */
static int	ebkpro_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	const struct {
		const char *cmd;
		int index;
		int length;
		int completion_only;
	} commands[] = {
		{ "Q1\r", 0x03, 0x66, 0 },
		{ "I\r",  0x0c, 0x66, 0 },
		{ "F\r",  0x0d, 0x66, 0 },
		{ "BL\r", 0xf3, 0x66, 0 },
		{ "T\r",  0x04, 0x66, 1 },
		{ "TL\r", 0x05, 0x66, 1 },
		{ "CT\r", 0x0b, 0x66, 1 },
		{ "Q\r",  0x07, 0x66, 1 },
		{ NULL, 0, 0, 0 }
	};
	int index = 0, length = 0, completion_only = 0, ret;
	size_t i;
	double n = -1;
	int m = -1;
	int parsed = 0;
	char cmd_response[256];

	if (buflen > INT_MAX)
		buflen = INT_MAX - 1;
	if (buflen < 102) {
		upsdebugx(1, "EBKPRO: USB receive buffer too small");
		return -1;
	}

	for (i = 0; commands[i].cmd; i++) {
		if (strlen(commands[i].cmd) == cmdlen &&
		    !memcmp(cmd, commands[i].cmd, cmdlen)) {
			index = commands[i].index;
			length = commands[i].length;
			completion_only = commands[i].completion_only;
			break;
		}
	}

	if (!index && (cmdlen == 0 || cmd[cmdlen - 1] != '\r')) {
		upsdebugx(2, "EBKPRO: rejecting unterminated command");
		return snprintf(buf, buflen, "%.*s", (int)cmdlen, cmd);
	}

	if (!index) {
		/* Match the complete command including the trailing CR.  Partial
		 * sscanf matches must never turn malformed input into power actions.
		 */
		if (sscanf(cmd, "T%d\r%n", &m, &parsed) == 1 &&
		    parsed == (int)cmdlen && m >= 1 && m <= 99) {
			index = 0x06;
			length = 0x64 + m;
			completion_only = 1;
		} else {
			parsed = 0;
			if (sscanf(cmd, "S%lfR%d\r%n", &n, &m, &parsed) == 2 &&
			    parsed == (int)cmdlen && fabs(n - 1.0) < 0.001 &&
			    (m == 1 || m == 2)) {
				/* Validated S01R0001 and S01R0002 profiles. */
				index = 0x10;
				length = 0x04;
				completion_only = 1;
			} else if (parsed == (int)cmdlen && m == 0 &&
			           fabs(n - 1.0) < 0.001) {
				/* Validated S01R0000 profile. */
				index = 0x58;
				length = 0x66;
				completion_only = 1;
			} else {
				parsed = 0;
				if (sscanf(cmd, "S%lf\r%n", &n, &parsed) == 1 &&
				    parsed == (int)cmdlen && fabs(n - 1.0) < 0.001) {
					index = 0x58;
					length = 0x66;
					completion_only = 1;
				}
			}
		}
		if (!index) {
			/* Do not transfer unvalidated command profiles. */
			upsdebugx(2, "EBKPRO: unsupported command: %.*s",
				(int)strcspn(cmd, "\r"), cmd);
			return snprintf(buf, buflen, "%.*s", (int)cmdlen, cmd);
		}
	}

	/* Timed test requests use wLength=0x64+n, up to 199 bytes.
	 * That is a USB transfer size, not the Qx response buffer size.
	 */
	if (length > (completion_only ? (int)sizeof(cmd_response) : (int)buflen)) {
		upsdebugx(1, "EBKPRO: unsupported USB request length %d", length);
		return -1;
	}

	upsdebugx(4, "EBKPRO: selector=0x%02x length=0x%02x", (unsigned int)index, (unsigned int)length);

	/* The string descriptor responses use UTF-16LE and a fixed language ID.
	 * The explicit langid_fix=0x0409 is required by this transport.
	 * On tested hardware the completion for write commands may have no ACK.
	 */
	if (langid_fix != 0x0409) {
		upsdebugx(1, "EBKPRO: configure langid_fix=0x0409");
		return -1;
	}

	ret = usb_get_string(udev, index, langid_fix,
		(usb_ctrl_charbuf)(completion_only ? cmd_response : buf), length);
	if (ret < 0) {
		upsdebugx(2, "EBKPRO: transfer error: %s", nut_usb_strerror(ret));
		return ret;
	}

	/* Preserve the hardware-validated V4 completion-only semantics:
	 * some MegaUSB power commands complete without response payload.
	 * A negative USB result above is a transfer failure; zero alone is
	 * not evidence that the physical command was rejected.
	 */
	if (completion_only) {
		/* The actual USB transfer completed.  MegaUSB need not return an
		 * ASCII ACK for operational commands.  Never retry power actions
		 * automatically after an ambiguous result.
		 */
		upsdebugx(3, "EBKPRO: command transfer completed, result=%d", ret);
		memset(buf, 0, buflen);
		return 0;
	}

	if (ret == 0) {
		upsdebugx(2, "EBKPRO: empty telemetry response");
		return -1;
	}

	if (ret < 2 || ret != (unsigned char)buf[0] ||
	    (unsigned char)buf[1] != 0x03 || (ret & 1)) {
		upsdebugx(1, "EBKPRO: invalid USB string descriptor");
		return -1;
	}
	{
		size_t di = 0, si;
		size_t size = (unsigned char)buf[0];
		for (si = 2; si + 1 < size && di + 1 < buflen; si += 2)
			buf[di++] = buf[si + 1] ? '?' : buf[si];
		buf[di] = '\0';
		ret = (int)di;
	}
	upsdebugx(3, "EBKPRO read: %.*s", (int)strcspn(buf, "\r"), buf);
	return ret;
}

/* Fuji communication subdriver */
static int	fuji_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	unsigned char	tmp[8];
	char		command[SMALLBUF] = "",
			read[SMALLBUF] = "";
	int		ret, val2;
	unsigned char	answer_len;
	double		val1;
	size_t		i;
	const struct {
		const char	*command;	/* Megatec command */
		const unsigned char	answer_len;	/* Expected length of the answer
										 * to the ongoing query */
	} query[] = {
		{ "Q1",	47 },
		{ "F",	22 },
		{ "I",	39 },
		{ NULL, 0 }
	};

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	/*
	 * Queries (b1..b8) sent (as a 8-bytes interrupt) to the UPS
	 * adopt the following scheme:
	 *
	 *	b1:		0x80
	 *	b2:		0x06
	 *	b3:		<LEN>
	 *	b4:		0x03
	 *	b5..bn:		<COMMAND>
	 *	bn+1..b7:	[<PADDING>]
	 *	b8:		<ANSWER_LEN>
	 *
	 * Where:
	 *	<LEN>		Length (in Hex) of the command (without the trailing CR) + 1
	 *	<COMMAND>	Command/query (without the trailing CR)
	 *	[<PADDING>]	0x00 padding to the 7th byte
	 *	<ANSWER_LEN>	Expected length (in Hex) of the answer to the ongoing
	 *	                query (0 when no reply is expected, i.e. commands)
	 *
	 * Replies to queries (commands are followed by action without
	 * any reply) are sent from the UPS (in 8-byte chunks) with
	 * 0x00 padding after the trailing CR to full 8 bytes.
	 *
	 */

	/* Send command */

	/* Remove the CR */
	memset(command, 0, sizeof(command));
	snprintf(command, sizeof(command), "%.*s", (int)strcspn(cmd, "\r"), cmd);

	/* Length of the command that will be sent to the UPS can be
	 * at most: 8 - 5 (0x80, 0x06, <LEN>, 0x03, <ANSWER_LEN>) = 3.
	 * As a consequence also 'SnRm' commands (shutdown.{return,stayoff}
	 * and load.off) are not supported.
	 * So, map all the 'SnRm' shutdown.returns (m != 0) as the
	 * corresponding 'Sn' commands, meanwhile ignoring ups.delay.start
	 * and making the UPS turn on the load as soon as power is back. */
	if (sscanf(cmd, "S%lfR%d\r", &val1, &val2) == 2 && val2) {
		upsdebugx(4, "%s: trimming '%s' to '%.*s'", __func__, command, 3, command);
		command[3] = 0;
	}
	/* Too long command */
	if (strlen(command) > 3) {
		/* Be 'megatec-y': echo the unsupported command back */
		upsdebugx(3, "%s: unsupported command %s", __func__, command);
		return snprintf(buf, buflen, "%.*s", (int)cmdlen, cmd);
	}

	/* Expected length of the answer to the ongoing query
	 * (0 when no reply is expected, i.e. commands) */
	answer_len = 0;
	for (i = 0; query[i].command; i++) {

		if (strcmp(command, query[i].command))
			continue;

		answer_len = query[i].answer_len;
		break;

	}

	memset(tmp, 0, sizeof(tmp));

	/* 0x80 */
	tmp[0] = 0x80;
	/* 0x06 */
	tmp[1] = 0x06;
	/* <LEN>; per above under 3 */
	tmp[2] = (unsigned char)strlen(command) + 1;
	/* 0x03 */
	tmp[3] = 0x03;
	/* <COMMAND> */
	memcpy(&tmp[4], command, strlen(command));
	/* <ANSWER_LEN> */
	tmp[7] = answer_len;

	upsdebug_hex(4, "command", (char *)tmp, 8);

	/* Write data */
	ret = usb_interrupt_write(udev,
		USB_ENDPOINT_OUT | 2,
		(const usb_ctrl_charbuf)tmp,
		8, USB_TIMEOUT);

	if (ret <= 0) {
		upsdebugx(3, "send: %s (%d)",
			ret ? nut_usb_strerror(ret) : "timeout", ret);
		return ret;
	}

	upsdebugx(3, "send: %s", command);

	/* Read reply */

	memset(buf, 0, buflen);

	for (i = 0; (i <= buflen - 8) && (memchr(buf, '\r', buflen) == NULL); i += (size_t)ret) {

		/* Read data in 8-byte chunks */
		ret = usb_interrupt_read(udev,
			USB_ENDPOINT_IN | 1,
			(usb_ctrl_charbuf)&buf[i], 8, 1000);

		/* Any errors here mean that we are unable to read a reply
		 * (which will happen after successfully writing a command
		 * to the UPS) */
		if (ret <= 0) {
			upsdebugx(3, "read: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout", ret);
			return ret;
		}

		snprintf(read, sizeof(read), "read [%3d]", (int)i);
		upsdebug_hex(5, read, &buf[i], (size_t)ret);

	}

	if (nut_debug_level >= 3) {
		/* Bound the display by the bytes actually received: the reply
		 * need not contain a CR. An embedded NUL still stops "%.*s".
		 * The guard mirrors the upsdebugx() macro, so the scan stays
		 * off the normal, non-debugging path. */
		const char	*cr = (const char *)memchr(buf, '\r', i);

		upsdebugx(3, "read: %.*s",
			(int)(cr ? (size_t)(cr - buf) : i), buf);
	}

	/* As Fuji units return the reply in 8-byte chunks always padded to the 8th byte with 0x00, we need to calculate and return the length of the actual response here. */
	/* Bounded by the bytes actually received: a reply that fills the buffer need not be padded at all. */
	return (int)strnlen(buf, i);
}

/* Phoenixtec (Masterguard) communication subdriver */
static int	phoenixtec_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	int ret;
	char *p, *e = NULL;
	char *l[] = { "T", "TL", "S", "C", "CT", "M", "N", "O", "SRC", "FCLR", "SS", "TUD", "SSN", NULL }; /* commands that don't return an answer */
	char **lp;

	if (cmdlen > INT_MAX) {
		upsdebugx(3, "%s: requested command is too long (%" PRIuSIZE ")",
			__func__, cmdlen);
		return 0;
	}

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	if ((ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT | USB_TYPE_VENDOR | USB_RECIP_ENDPOINT,
			0x0d, 0, 0, (usb_ctrl_charbuf)cmd, (int)cmdlen, 1000)) <= 0
	) {
		upsdebugx(3, "send: %s (%d)",
			ret ? nut_usb_strerror(ret) : "timeout",
			ret);
		*buf = '\0';
		return ret;
	}

	for (lp = l; *lp != NULL; lp++) {
		const char *q;
		int b;

		p = *lp; q = cmd; b = 1;
		while (*p != '\0') {
			if (*p++ != *q++) {
				b = 0;
				break;
			}
		}
		if (b && *q >= 'A' && *q <= 'Z') b = 0; /* "M" not to match "MSO" */
		if (b) {
			upsdebugx(4, "command %s returns no answer", *lp);
			*buf = '\0';
			return 0;
		}
	}

	for (p = buf; p < buf + buflen; p += ret) {
		/* buflen constrained to INT_MAX above, so we can cast: */
		if ((ret = usb_interrupt_read(udev,
				USB_ENDPOINT_IN | 1,
				(usb_ctrl_charbuf)p, (int)(buf + buflen - p), 1000)) <= 0
		) {
			upsdebugx(3, "read: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout",
				ret);
			*buf = '\0';
			return ret;
		}
		if ((e = (char *)memchr(p, '\r', (size_t)ret)) != NULL) break;
	}
	if (e != NULL && ++e < buf + buflen) {
		*e = '\0';
		/* buflen constrained to INT_MAX above, so we can cast: */
		return (int)(e - buf);
	} else {
		upsdebugx(3, "read: buflen %" PRIuSIZE " too small", buflen);
		*buf = '\0';
		return 0;
	}
}

/* SNR communication subdriver */
static int	snr_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	/*ATTENTION: This subdriver uses short buffer with length 102 byte*/
	const struct {
		const char	*str;	/* Megatec command */
		const int	index;	/* String index for this command */
		const char	prefix;	/* Character to replace the first byte in reply */
	} command[] = {
		{ "Q1\r", 0x03, '(' },
		{ "F\r", 0x0d, '#' },
		{ "I\r", 0x0c, '#' },
		{ NULL, 0, '\0' }
	};

	int	i;

	upsdebugx(3, "send: %.*s", (int)strcspn(cmd, "\r"), cmd);

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	if (buflen < 102) {
		upsdebugx(4, "size of buf less than 102 byte!");
		return 0;
	}

	/* Prepare SNR-UPS for communication.
	 * Without the interrupt UPS returns zeros for some time,
	 * and afterwards NUT returns a communications error.
	 */
	usb_interrupt_read(udev,
		0x81,
		(usb_ctrl_charbuf)buf, 102, 1000);

	for (i = 0; command[i].str; i++) {

		int	retry;

		if (strncmp(cmd, command[i].str, cmdlen)) {
			continue;
		}

		for (retry = 0; retry < 10; retry++) {
			unsigned int	di, si, size;
			int	ret;

			ret = usb_get_string(udev,
				command[i].index, langid_fix,
				(usb_ctrl_charbuf)buf, 102);

			if (ret <= 0) {
				upsdebugx(3, "read: %s (%d)",
					ret ? nut_usb_strerror(ret) : "timeout",
					ret);
				return ret;
			}

			/* This may serve in the future */
			upsdebugx(1, "received %d (%d)", ret, buf[0]);

			if (ret != buf[0]) {
				upsdebugx(1, "size mismatch: %d / %d", ret, buf[0]);
				continue;
			}

			/* Simple unicode -> ASCII inplace conversion
			 * FIXME: this code is at least shared with mge-shut/libshut
			 * Create a common function? */
			size = (unsigned int)buf[0];
			for (di = 0, si = 2; si < size; si += 2) {

				if (di >= (buflen - 1))
					break;

				if (buf[si + 1])	/* high byte */
					buf[di++] = '?';
				else
					buf[di++] = buf[si];

			}

			/* Note: effective range of di should be unsigned char */
			buf[di] = 0;
			ret = (int)di;

			/* "UPS No Ack" has a special meaning */
			if (
				strcspn(buf, "\r") == 10 &&
				!strncasecmp(buf, "UPS No Ack", 10)
			) {
				upsdebugx(3, "read: %.*s", (int)strcspn(buf, "\r"), buf);
				continue;
			}

			/* Replace the first byte of what we received with the correct one */
			buf[0] = command[i].prefix;

			upsdebug_hex(5, "read", buf, (size_t)ret);
			upsdebugx(3, "read: %.*s", (int)strcspn(buf, "\r"), buf);

			return ret;

		}

		return 0;

	}

	/* Echo the unknown command back */
	upsdebugx(3, "read: %.*s", (int)strcspn(cmd, "\r"), cmd);
	return snprintf(buf, buflen, "%s", cmd);
}

static int ablerex_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	size_t	iii, len, idx, retry;
	char	tmp[64];
	char	tmpryy[64];

	upsdebugx(3, "send: %.*s", (int)strcspn(cmd, "\r"), cmd);

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	for (retry = 0; retry < 3; retry++) {
		int	ret;

		memset(buf, 0, buflen);
		memset(tmp, 0, sizeof(tmp));

		tmp[0] = 0x05;
		tmp[1] = 0;
		tmp[2] = 1 + (char)strcspn(cmd, "\r");

		for (iii = 0 ; iii < (unsigned char)tmp[2] && iii < cmdlen && (iii + 3) < sizeof(tmp) ; iii++)
		{
			tmp[3+iii] = cmd[iii];
		}

		ret = usb_control_msg(udev,
			0x21,
			0x09, 0x305, 0,
			(usb_ctrl_charbuf)tmp, 47, 1000);

		upsdebugx(3, "R11 read: %s", ret ? nut_usb_strerror(ret) : "timeout");

		usleep(500000);
		tmpryy[0] = 0x05;
		ret = usb_control_msg(udev,
			0xA1,
			0x01, 0x305, 0,
			(usb_ctrl_charbuf)tmpryy, 47, 1000);
		upsdebugx(3, "R2 read%d: %.*s", ret, ret, tmpryy);

		len = 0;
		for (idx = 0 ; idx < 47 ; idx++)
		{
			buf[idx] = tmpryy[idx];
			if (tmpryy[idx] == '\r')
			{
				len = idx;
				break;
			}
		}
		upsdebugx(3, "R3 read%" PRIuSIZE ": %.*s", len, (int)len, tmpryy);

		if (len > 0) {
			len ++;
		}
		if (ret <= 0) {
			upsdebugx(3, "read: %s", ret ? nut_usb_strerror(ret) : "timeout");
			return ret;
		}

		upsdebugx(1, "received %d (%d)", ret, buf[0]);

		if ((!strcasecmp(cmd, "Q1\r")) && len != 47) continue;
		if ((!strcasecmp(cmd, "I\r")) && len != 39) continue;
		if ((!strcasecmp(cmd, "F\r")) && len != 22) continue;
		if ((!strcasecmp(cmd, "Q5\r")) && len != 22)
		{
			buf[0] = '(';
			for (idx = 1 ; idx < 47 ; idx++)
			{
				buf[idx] = 0;
			}
			upsdebugx(3, "read Q5 Fail...");
			return 22;
		}

		upsdebugx(3, "read: %.*s", (int)strcspn(buf, "\r"), buf);
		return len;
	}

	return 0;
}

static void	*ablerex_subdriver_fun(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &ablerex_command;
	return NULL;
}

/* Gtec communication subdriver (based on Cypress) */
static int	gtec_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	char	tmp[SMALLBUF];
	int	ret = 0;
	size_t	i, tmpstrlen;
	size_t	tmplen = cmdlen > sizeof(tmp) ? sizeof(tmp) : cmdlen;

	if (buflen > INT_MAX) {
		upsdebugx(3, "%s: requested to read too much (%" PRIuSIZE "), "
			"reducing buflen to (INT_MAX-1)",
			__func__, buflen);
		buflen = (INT_MAX - 1);
	}

	/* Send command */
	memset(tmp, 0, sizeof(tmp));
	memcpy(tmp, cmd, tmplen);

	tmp[sizeof(tmp) - 1] = '\0';
	tmpstrlen = strlen(tmp);
	for (i = 0; i < tmpstrlen; i += (size_t)ret) {

		/* Write data in 8-byte chunks */
		/* ret = usb->set_report(udev, 0, (unsigned char *)&tmp[i], 8); */
		ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE,
			0x09, 0x02, 0,
			(usb_ctrl_charbuf)&tmp[i], 8, 5000);

		if (ret <= 0) {
			upsdebugx(3, "send: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout",
				ret);
			return ret;
		}

	}

	upsdebugx(3, "send: %.*s", (int)strcspn(tmp, "\r"), tmp);

	/* Read reply */
	memset(buf, 0, buflen);

	for (i = 0; (i <= buflen-128) && (memchr(buf, '\r', buflen) == NULL); i += (size_t)ret) {

		/* Read data in 8-byte chunks */
		/* ret = usb->get_interrupt(udev, (unsigned char *)&buf[i], 8, 1000); */
		ret = usb_interrupt_read(udev,
			0x81,
			(usb_ctrl_charbuf)&buf[i], 128, 1000);

		/* Any errors here mean that we are unable to read a reply
		 * (which will happen after successfully writing a command
		 * to the UPS) */
		if (ret <= 0) {
			upsdebugx(3, "read: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout",
				ret);
			return ret;
		}

		snprintf(tmp, sizeof(tmp), "read [% 3d]", (int)i);
		upsdebug_hex(5, tmp, &buf[i], (size_t)ret);

	}

	if (nut_debug_level >= 3) {
		/* Bound the display by the bytes actually received: the reply
		 * need not contain a CR. An embedded NUL still stops "%.*s".
		 * The guard mirrors the upsdebugx() macro, so the scan stays
		 * off the normal, non-debugging path. */
		const char	*cr = (const char *)memchr(buf, '\r', i);

		upsdebugx(3, "read: %.*s",
			(int)(cr ? (size_t)(cr - buf) : i), buf);
	}

	if (i > INT_MAX) {
		upsdebugx(3, "%s: read too much (%" PRIuSIZE ")", __func__, i);
		return -1;
	}
	return (int)i;
}

static struct {
	bool_t	initialized;
	bool_t	ok;
	uint8_t	in_endpoint_address;
	uint8_t in_bmAttributes;
	uint16_t in_wMaxPacketSize;
	uint8_t	out_endpoint_address;
	uint8_t out_bmAttributes;
	uint16_t out_wMaxPacketSize;
} armac_endpoint_cache = { .initialized = FALSE, .ok = FALSE };

static bool_t richcomm_svc_baud_initialized = FALSE;
static bool_t richcomm_svc_session_initialized = FALSE;

static void load_armac_endpoint_cache(void)
{
#if WITH_LIBUSB_1_0
	int ret;
	struct libusb_device *dev;
	struct libusb_config_descriptor *config_descriptor;
	bool_t found_in = FALSE;
	bool_t found_out = FALSE;
#endif /* WITH_LIBUSB_1_0 */

	if (armac_endpoint_cache.initialized) {
		return;
	}

	armac_endpoint_cache.initialized = TRUE;
	armac_endpoint_cache.ok = FALSE;

#if WITH_LIBUSB_1_0
	dev = libusb_get_device(udev);
	if (!dev) {
		upsdebugx(4, "load_armac_endpoint_cache: unable to libusb_get_device");
		return;
	}

	ret = libusb_get_active_config_descriptor(dev, &config_descriptor);
	if (ret) {
		upsdebugx(4, "load_armac_endpoint_cache: libusb_get_active_config_descriptor error=%d", ret);
		libusb_free_config_descriptor(config_descriptor);
		return;
	}

	if (config_descriptor->bNumInterfaces != 1) {
		upsdebugx(4, "load_armac_endpoint_cache: unexpected config_descriptor->bNumInterfaces=%d", config_descriptor->bNumInterfaces);
		libusb_free_config_descriptor(config_descriptor);
		return;
	} else {
		/* Here and below, the "else" is for C99-satisfying new variable scoping */
		const struct libusb_interface *interface = &config_descriptor->interface[0];

		if (interface->num_altsetting != 1) {
			upsdebugx(4, "load_armac_endpoint_cache: unexpected interface->num_altsetting=%d", interface->num_altsetting);
			libusb_free_config_descriptor(config_descriptor);
			return;
		} else {
			uint8_t	i;
			const struct libusb_interface_descriptor *interface_descriptor = &interface->altsetting[0];

			if (interface_descriptor->bNumEndpoints != 2) {
				upsdebugx(4, "load_armac_endpoint_cache: unexpected interface_descriptor->bNumEndpoints=%d", interface_descriptor->bNumEndpoints);
				libusb_free_config_descriptor(config_descriptor);
				return;
			}

			for (i = 0; i < interface_descriptor->bNumEndpoints; i++) {
				const struct libusb_endpoint_descriptor *endpoint = &interface_descriptor->endpoint[i];

				if (endpoint->bEndpointAddress & LIBUSB_ENDPOINT_IN) {
					found_in = TRUE;
					armac_endpoint_cache.in_endpoint_address = endpoint->bEndpointAddress;
					armac_endpoint_cache.in_bmAttributes = endpoint->bmAttributes;
					armac_endpoint_cache.in_wMaxPacketSize = endpoint->wMaxPacketSize;
				} else {
					found_out = TRUE;
					armac_endpoint_cache.out_endpoint_address = endpoint->bEndpointAddress;
					armac_endpoint_cache.out_bmAttributes = endpoint->bmAttributes;
					armac_endpoint_cache.out_wMaxPacketSize = endpoint->wMaxPacketSize;
				}
			}
		}
	}

	if (found_in || found_out) {
		armac_endpoint_cache.ok = TRUE;

		upsdebugx(4, "%s: in_endpoint_address=%02x, in_bmAttributes=%02d, out_endpoint_address=%02d, out_bmAttributes=%02d",
			__func__, armac_endpoint_cache.in_endpoint_address, armac_endpoint_cache.in_bmAttributes,
			armac_endpoint_cache.out_endpoint_address, armac_endpoint_cache.out_bmAttributes);
	}

	libusb_free_config_descriptor(config_descriptor);
#else	/* WITH_LIBUSB_1_0 */
	upsdebugx(4, "%s: SKIP: not implemented for libusb-0.1 or serial connections", __func__);
#endif	/* !WITH_LIBUSB_1_0 */
}

/* Armac communication subdriver
 *
 * This reproduces a communication protocol used by an old PowerManagerII
 * software, which doesn't seem to be Armac specific. The banner is: "2004
 * Richcomm Technologies, Inc. Dec 27 2005 ver 1.1." Maybe other Richcomm UPSes
 * would work with this - better than with the richcomm_usb driver.
 *
 * NOTE: ARMAC_READ_SIZE_FOR_CONTROL is set to 8. While some Armac devices
 * return exactly 6 bytes per interrupt read (1 control byte + 5 data bytes),
 * others return 7 bytes (1 control byte + 6 data bytes). Requesting 8 bytes
 * safely accommodates these variations (up to endpoint MaxPacketSize) without
 * dropping trailing bytes or timing out.
 */
#define ARMAC_READ_SIZE_FOR_CONTROL 8
#define ARMAC_READ_SIZE_FOR_INTERRUPT 64
/* V-1000F returns LIBUSB_ERROR_OVERFLOW when asked for 8 bytes. */
#define RICHCOMM_SVC_READ_SIZE_FOR_CONTROL 6

static int	richcomm_svc_initialize(void)
{
	char	report[64];
	int	ret;
	size_t	offset;

	if (!richcomm_svc_baud_initialized) {
		report[0] = (char)0x80;
		report[1] = (char)0xd0;
		report[2] = 0x00;
		report[3] = 0x00;

		ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE,
			0x09, 0x0200, 0,
			(usb_ctrl_charbuf)report, 4, 5000);
		if (ret <= 0) {
			upsdebugx(1, "richcomm-svc: failed to configure 2400-baud transport: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout", ret);
			return ret;
		}
		if (ret != 4) {
			upsdebugx(1, "richcomm-svc: short baud-rate report transfer (%d of 4 bytes)", ret);
			return -1;
		}

		richcomm_svc_baud_initialized = TRUE;
		usleep(100000);
	}

	if (richcomm_svc_session_initialized) {
		return 1;
	}

	/* SVC V-1000F (0925:1234) requires this 64-byte session-opening
	 * sequence before its USB-to-UART bridge accepts Megatec commands. */
	report[0] = 0x40;
	for (offset = 1; offset < sizeof(report); offset++) {
		report[offset] = (char)(offset * 73u + 29u);
	}

	for (offset = 0; offset < sizeof(report); offset += 4) {
		ret = usb_control_msg(udev,
			USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE,
			0x09, 0x0200, 0,
			(usb_ctrl_charbuf)(report + offset), 4, 5000);
		if (ret <= 0) {
			upsdebugx(1, "richcomm-svc: failed to send session-opening report: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout", ret);
			return ret;
		}
		if (ret != 4) {
			upsdebugx(1, "richcomm-svc: short session-opening report transfer (%d of 4 bytes)", ret);
			return -1;
		}
	}

	richcomm_svc_session_initialized = TRUE;
	upsdebugx(3, "richcomm-svc: session-opening sequence sent");
	usleep(100000);
	return 1;
}

static int	armac_command_internal(const char *cmd, size_t cmdlen, char *buf, size_t buflen, bool_t use_richcomm_svc)
{
	char	tmpbuf[ARMAC_READ_SIZE_FOR_INTERRUPT];
	int	ret = 0;
	size_t	i, bufpos, idle_reports = 0;
	const size_t	cmdstrlen = strnlen(cmd, cmdlen);	/* Length of cmd string (excluding terminating '\0'), or cmdlen if the string is too long */
	const size_t	cmddatalen = cmdstrlen >= cmdlen ? cmdlen : cmdstrlen + 1;	/* Amount of useful/valid data bytes in cmd string (max=cmdlen, or length of cmd+'\0' if the string is short enough) */
	const size_t	tmplen = cmddatalen > sizeof(tmpbuf) ? sizeof(tmpbuf) : cmddatalen;	/* How much of cmd[] we can copy into tmp[] so it fits (and remains useful), including the terminating '\0' */
	bool_t	use_interrupt = FALSE;
	int	read_size = use_richcomm_svc ? RICHCOMM_SVC_READ_SIZE_FOR_CONTROL : ARMAC_READ_SIZE_FOR_CONTROL;

	/* UPS ignores (doesn't echo back) unsupported commands which makes
	 * the initialization long. List commands tested to be unsupported:
	 */
	const char *unsupported[] = {
		"QGS\r",
		"QS\r",
		"QPI\r",
		"M\r",
		"D\r",
		NULL
	};

	if (cmdstrlen >= cmdlen || cmd[cmdstrlen - 1] != '\0') {
		upsdebugx(2, "%s: strlen(cmd) > cmdlen (provided by caller), would effectively truncate!", __func__);
		/* TOTHINK: // cmd[cmdlen] = '\0'; */
	}

	if (cmdstrlen + 1 > sizeof(tmpbuf)) {
		upsdebugx(2, "%s: strlen(cmd) or cmdlen (provided by caller) are longer than tmp buffer, would effectively truncate!", __func__);
		/* TOTHINK: // cmd[sizeof(tmpbuf)] = '\0'; */
	}

	if (!armac_endpoint_cache.initialized) {
		load_armac_endpoint_cache();
	}

	if (use_richcomm_svc) {
		ret = richcomm_svc_initialize();
		if (ret <= 0) {
			return ret;
		}
	}

	for (i = 0; unsupported[i] != NULL; i++) {
		if (strcmp(cmd, unsupported[i]) == 0) {
			upsdebugx(2,
				"armac: unsupported cmd: %.*s",
				(int)strcspn(cmd, "\r"), cmd);
			return snprintf(buf, buflen, "%s", cmd);
		}
	}
	upsdebugx(4, "armac command %.*s", (int)strcspn(cmd, "\r"), cmd);

#if WITH_LIBUSB_1_0
	/* Be conservative and do not break old Armac UPSes */
	use_interrupt = (bool_t)(armac_endpoint_cache.ok
		&& armac_endpoint_cache.in_endpoint_address == 0x82
		&& armac_endpoint_cache.in_bmAttributes & LIBUSB_TRANSFER_TYPE_INTERRUPT
		&& armac_endpoint_cache.out_endpoint_address == 0x02
		&& armac_endpoint_cache.out_bmAttributes & LIBUSB_TRANSFER_TYPE_INTERRUPT
		&& armac_endpoint_cache.in_wMaxPacketSize == 64);
#endif /* WITH_LIBUSB_1_0 */

	if (use_interrupt && cmddatalen < armac_endpoint_cache.in_wMaxPacketSize) {
		/* We deal with strings here, always leave last byte as '\0'
		 * and the first byte tmpbuf[0] is used for the string length.
		 * So tmpdatalen is how much of cmd we can copy into tmp so it
		 * fits and makes sense (just the whole string if short enough).
		 */
		size_t	tmpdatalen = tmplen < sizeof(tmpbuf) - 1 ? tmplen : sizeof(tmpbuf) - 2;

		memset(tmpbuf, 0, sizeof(tmpbuf));
		tmpbuf[0] = 0xa0 + tmpdatalen;
		memcpy(tmpbuf + 1, cmd, tmpdatalen);

		/* Include terminating '\0' in the transfer */
		ret = usb_interrupt_write(udev,
			armac_endpoint_cache.out_endpoint_address,
			(usb_ctrl_charbuf)tmpbuf, tmpdatalen + 1, 5000);

		read_size = ARMAC_READ_SIZE_FOR_INTERRUPT;
	} else {
		/* Cleanup buffer before sending a new command */
		for (i = 0; i < 10; i++) {
			ret = usb_interrupt_read(udev, 0x81,
				(usb_ctrl_charbuf)tmpbuf, read_size, 100);
			if (ret <= 0) {
				/* Timeout - buffer is clean. */
				break;
			}
			upsdebugx(4, "armac cleanup ret i=%" PRIuSIZE " ret=%d ctrl=%02hhx", i, ret, tmpbuf[0]);
		}

		/* Send command to the UPS in 3-byte chunks. Most fit 1 chunk, except for eg.
		 * parameterized tests. */
		for (i = 0; i < cmddatalen;) {
			const size_t bytes_to_send = (cmddatalen <= (i + 3)) ? (cmddatalen - i) : 3;

			memset(tmpbuf, 0, sizeof(tmpbuf));
			tmpbuf[0] = 0xa0 + bytes_to_send;
			memcpy(tmpbuf + 1, cmd + i, bytes_to_send);
			ret = usb_control_msg(udev,
				USB_ENDPOINT_OUT + USB_TYPE_CLASS + USB_RECIP_INTERFACE,
				0x09, 0x200, 0,
				(usb_ctrl_charbuf)tmpbuf, 4, 5000);
			i += bytes_to_send;
		}
	}

	if (ret <= 0) {
		upsdebugx(1,
			"send control: %s (%d)",
			ret ? nut_usb_strerror(ret) : "timeout",
			ret);
		return ret;
	}

	/* Wait for response to buffer */
	usleep(2000);
	memset(buf, 0, buflen);

	bufpos = 0;
	while (bufpos + read_size + 1 < buflen) {
		size_t bytes_available;

		/* Read data in chunks (read_size handles both 8-byte control and 64-byte interrupt cases) */
		ret = usb_interrupt_read(udev, use_interrupt ? armac_endpoint_cache.in_endpoint_address : 0x81,
			(usb_ctrl_charbuf)tmpbuf, read_size, 1000);

		/* Any errors here mean that we are unable to read a reply
		 * (which will happen after successfully writing a command
		 * to the UPS) */
		if (ret <= 0) {
			/* NOTE: If end condition is invalid for particular UPS we might make one
			 * request more and get this error. If bufpos > (say) 10 this could be ignored
			 * and the reply correctly read. */
			upsdebugx(1,
				"interrupt read error: %s (%d)",
				ret ? nut_usb_strerror(ret) : "timeout",
				ret);
			return ret < 0 ? ret : (int)bufpos;
		}

		upsdebugx(4,
			"read: ret %d buf %02hhx: %02hhx %02hhx %02hhx %02hhx %02hhx  >%c%c%c%c%c<",
			ret,
			tmpbuf[0], tmpbuf[1], tmpbuf[2], tmpbuf[3], tmpbuf[4], tmpbuf[5],
			tmpbuf[1], tmpbuf[2], tmpbuf[3], tmpbuf[4], tmpbuf[5]);

		/*
		 * On most tested devices (including R/2000I/PSW) this was equal to the number of
		 * bytes returned in the buffer, but on some newer UPS (R/3000I/PF1) it was 1 more
		 * (1 control + 5 bytes transferred and bytes_available equal to 6 instead of 5).
		 *
		 * Current assumption is that this is number of bytes available on the UPS side
		 * with up to 5 (ret - 1) transferred.
		 */
		bytes_available = (unsigned char)tmpbuf[0] & 0x3f;
		if (bytes_available == 0) {
			/* This bridge can emit idle HID reports before UART data. */
			if (use_richcomm_svc && bufpos == 0) {
				if (++idle_reports > 5) {
					upsdebugx(4, "richcomm-svc: no UART reply after idle HID reports");
					break;
				}
				upsdebugx(4, "richcomm-svc: ignoring idle HID report before response");
				continue;
			}
			/* End of transfer */
			break;
		}

		if (bytes_available > (unsigned)ret - 1) {
			/* Do not read past what we actually received */
			bytes_available = ret - 1;
		}

		/* Copy bytes into the final buffer while detecting end of line - \r */
		for (i = 0; i < bytes_available; i++) {
			if (tmpbuf[i + 1] == 0x00 && bufpos == 0) {
				/* Happens when a manually turned off UPS is connected to the USB */
				upsdebugx(3, "null byte read - is UPS off?");
				return 0;
			}

			/* Vultech V2000 seems to use 0x00 within status bits. This might mean "unsupported".
			 * or something else completely. */
			if (tmpbuf[i + 1] == 0x00) {
				if (bufpos >= 38) {
					upsdebugx(3, "found null byte in status bits at %" PRIuSIZE " byte, assuming 0.", bufpos);
					buf[bufpos++] = '0';
					continue;
				} else {
					upsdebugx(3, "found null byte in data stream - interrupting read.");
					/* Break through two loops */
					goto end_of_message;
				}
			}

			buf[bufpos++] = tmpbuf[i + 1];

			if (tmpbuf[i + 1] == 0x0d) {
				if (i + 1 != bytes_available) {
					upsdebugx(3, "trailing bytes in serial transmission found: %" PRIuSIZE "  copied out of %" PRIuSIZE,
						i + 1, bytes_available
					);
				}
				/* Break through two loops */
				goto end_of_message;
			}
		}

		if (bytes_available <= 2) {
			/* Slow down, let the UPS buffer more bytes */
			usleep(10000);
		}
	}
end_of_message:

	if (bufpos + read_size >= buflen) {
		upsdebugx(2, "Protocol error, too much data read.");
		return -1;
	}

	upsdebugx(3, "armac command %.*s response read: '%.*s'",
		(int)strcspn(cmd, "\r"), cmd,
		(int)strcspn(buf, "\r"), buf
		);

	return (int)bufpos;
}

static int	armac_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	return armac_command_internal(cmd, cmdlen, buf, buflen, FALSE);
}

static int	richcomm_svc_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
	/* The bridge needs one-time transport initialization, then uses the
	 * existing Armac command framing with the Megatec protocol. */
	return armac_command_internal(cmd, cmdlen, buf, buflen, TRUE);
}


static void	*cypress_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &cypress_command;
	return NULL;
}

static void	*sgs_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &sgs_command;
	return NULL;
}

static void	*ippon_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &ippon_command;
	return NULL;
}

/* Note: the "omron_subdriver" name is taken by the subdriver_t structure */
static void	*omron_usb_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &omron_command;
	return NULL;
}

static void	*krauler_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &krauler_command;
	return NULL;
}

static void	*phoenix_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &phoenix_command;
	return NULL;
}

static void	*fabula_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &fabula_command;
	return NULL;
}

static void	*phoenixtec_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &phoenixtec_command;
	return NULL;
}

/* Note: the "hunnox_subdriver" name is taken by the subdriver_t structure */
static void *fabula_hunnox_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &hunnox_command;
	return NULL;
}

static void	*fuji_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &fuji_command;
	return NULL;
}

static void	*snr_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &snr_command;
	return NULL;
}

static void	*armac_subdriver(USBDevice_t *device)
{
	NUT_UNUSED_VARIABLE(device);

	subdriver_command = &armac_command;
	return NULL;
}

/* USB device match structure */
typedef struct {
	const int	vendorID;		/* USB device's VendorID */
	const int	productID;		/* USB device's ProductID */
	const char	*vendor;		/* USB device's iManufacturer string */
	const char	*product;		/* USB device's iProduct string */
	void		*(*fun)(USBDevice_t *);	/* Handler for specific processing */
} qx_usb_device_id_t;

/* Unregistered vendor 0x0001 (commonly identified as Fry's Electronics) */
#define NONAME0001_VENDORID	0x0001

/* Unregistered vendor 0xFFFF */
#define NONAMEFFFF_VENDORID	0xffff

/* ST Microelectronics */
#define STMICRO_VENDORID	0x0483

/* OMRON Corporation */
#define OMRON_VENDORID	0x0590

/* Sysgration Ltd. */
#define SYSGRATION_VENDORID	0x05b8

/* Cypress Semiconductor */
#define CYPRESS_VENDORID	0x0665

/* Phoenixtec Power Co., Ltd */
#define PHOENIXTEC_VENDORID	0x06da

/* Lakeview Research */
#define LAKEVIEW_VENDORID	0x0925

/* Unitek UPS Systems */
#define UNITEK_VENDORID	0x0f03

/* GE */
#define GE_VENDORID	0x14f0

/* QinHeng Electronics */
#define QINHENG_VENDORID	0x1a86

/* Legrand */
#define LEGRAND_VENDORID	0x1cb0

/* USB VendorID/ProductID/iManufacturer/iProduct match - note: rightmost comment is used for naming rules by tools/nut-usbinfo.pl */
static qx_usb_device_id_t	qx_usb_id[] = {
	{ USB_DEVICE(SYSGRATION_VENDORID,	0x0000),	NULL,		NULL,			&cypress_subdriver },	/* Agiler UPS */
	{ USB_DEVICE(NONAMEFFFF_VENDORID,	0x0000),	NULL,		NULL,			&ablerex_subdriver_fun },	/* Ablerex 625L USB (Note: earlier best-fit was "krauler_subdriver" before PR #1135) */
	{ USB_DEVICE(LEGRAND_VENDORID,	0x0035),	NULL,		NULL,			&krauler_subdriver },	/* Legrand Daker DK / DK Plus */
	{ USB_DEVICE(CYPRESS_VENDORID,	0x5161),	NULL,		NULL,			&cypress_subdriver },	/* Belkin F6C1200-UNV/Voltronic Power UPSes */
	{ USB_DEVICE(PHOENIXTEC_VENDORID,	0x0002),	"Phoenixtec Power","USB Cable (V2.00)",	&phoenixtec_subdriver },/* Masterguard A Series */
	{ USB_DEVICE(PHOENIXTEC_VENDORID,	0x0002),	NULL,		NULL,			&cypress_subdriver },	/* Online Yunto YQ450 */
	{ USB_DEVICE(PHOENIXTEC_VENDORID,	0x0003),	NULL,		NULL,			&ippon_subdriver },	/* Mustek Powermust */
	{ USB_DEVICE(PHOENIXTEC_VENDORID,	0x0004),	NULL,		NULL,			&cypress_subdriver },	/* Phoenixtec Innova 3/1 T */
	{ USB_DEVICE(PHOENIXTEC_VENDORID,	0x0005),	NULL,		NULL,			&cypress_subdriver },	/* Phoenixtec Innova RT */
	{ USB_DEVICE(PHOENIXTEC_VENDORID,	0x0201),	NULL,		NULL,			&cypress_subdriver },	/* Phoenixtec Innova T */
	{ USB_DEVICE(PHOENIXTEC_VENDORID,	0x0601),	NULL,		NULL,			&phoenix_subdriver },	/* Online Zinto A */
	{ USB_DEVICE(UNITEK_VENDORID,	0x0001),	NULL,		NULL,			&cypress_subdriver },	/* Unitek Alpha 1200Sx */
	{ USB_DEVICE(GE_VENDORID,	0x00c9),	NULL,		NULL,			&phoenix_subdriver },	/* GE EP series */
	{ USB_DEVICE(QINHENG_VENDORID,	0x7523),	NULL,		NULL,			NULL },	/* NOTE: VID:PID may be used by non-UPS devices with CH340/341 chips! But also Ippon Innova TAE series, using QinHeng Electronics CH340 serial converter; no specific "USB subdriver" handler defined at the moment */
	{ USB_DEVICE(STMICRO_VENDORID,	0x0035),	NULL,		NULL,			&sgs_subdriver },	/* TS Shara UPSes; vendor ID 0x0483 is from ST Microelectronics - with product IDs delegated to different OEMs */
	{ USB_DEVICE(OMRON_VENDORID,	0x004b),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BZ50T */
	{ USB_DEVICE(OMRON_VENDORID,	0x004f),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BZ50LT */
	{ USB_DEVICE(OMRON_VENDORID,	0x0050),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BZ35T */
	{ USB_DEVICE(OMRON_VENDORID,	0x0057),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BX50F */
	{ USB_DEVICE(OMRON_VENDORID,	0x0058),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BX35F */
	{ USB_DEVICE(OMRON_VENDORID,	0x0065),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BY50FW */
	{ USB_DEVICE(OMRON_VENDORID,	0x0066),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BY75SW */
	{ USB_DEVICE(OMRON_VENDORID,	0x006b),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU1002SW */
	{ USB_DEVICE(OMRON_VENDORID,	0x006c),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU3002SW */
	{ USB_DEVICE(OMRON_VENDORID,	0x006e),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN50S */
	{ USB_DEVICE(OMRON_VENDORID,	0x006f),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN75S */
	{ USB_DEVICE(OMRON_VENDORID,	0x0070),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN100S */
	{ USB_DEVICE(OMRON_VENDORID,	0x0071),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN150S */
	{ USB_DEVICE(OMRON_VENDORID,	0x0072),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN220S */
	{ USB_DEVICE(OMRON_VENDORID,	0x0073),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN300S */
	{ USB_DEVICE(OMRON_VENDORID,	0x0075),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU100RW */
	{ USB_DEVICE(OMRON_VENDORID,	0x0076),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU200RW */
	{ USB_DEVICE(OMRON_VENDORID,	0x0077),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU300RW */
	{ USB_DEVICE(OMRON_VENDORID,	0x0080),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BY35S */
	{ USB_DEVICE(OMRON_VENDORID,	0x0081),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BY50S */
	{ USB_DEVICE(OMRON_VENDORID,	0x0083),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU75RW */
	{ USB_DEVICE(OMRON_VENDORID,	0x0086),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BZ35LT2 */
	{ USB_DEVICE(OMRON_VENDORID,	0x0087),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BZ50LT2 */
	{ USB_DEVICE(OMRON_VENDORID,	0x00a1),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BY80S */
	{ USB_DEVICE(OMRON_VENDORID,	0x00a3),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BY120S */
	{ USB_DEVICE(OMRON_VENDORID,	0x00ad),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN75R */
	{ USB_DEVICE(OMRON_VENDORID,	0x00ae),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN150R */
	{ USB_DEVICE(OMRON_VENDORID,	0x00af),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN300R */
	{ USB_DEVICE(OMRON_VENDORID,	0x00b4),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN50T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00b5),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN75T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00b6),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN100T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00b7),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN150T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00b8),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN220T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00b9),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BN300T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00c5),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU50T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00c6),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU75T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00c7),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BU150T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00cb),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BL50T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00cc),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BL75T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00cd),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BL100T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00cf),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BW40T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00d0),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BW55T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00d1),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BW100T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00d2),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BW120T */
	{ USB_DEVICE(OMRON_VENDORID,	0x00d3),	NULL,		NULL,			&omron_usb_subdriver },	/* OMRON BW100TW */
	{ USB_DEVICE(NONAME0001_VENDORID,	0x0000),	"MEC",		"MEC0003",		&fabula_subdriver },	/* Fideltronik/MEC LUPUS 500 USB */
	{ USB_DEVICE(NONAME0001_VENDORID,	0x0000),	NULL,		"MEC0003",		&fabula_hunnox_subdriver },	/* Hunnox HNX 850, reported to also help support Powercool and some other devices; closely related to fabula with tweaks */
	{ USB_DEVICE(NONAME0001_VENDORID,	0x0000),	"ATCL FOR UPS",	"ATCL FOR UPS",		&fuji_subdriver },	/* Fuji UPSes */
	{ USB_DEVICE(NONAME0001_VENDORID,	0x0000),	NULL,		NULL,			&krauler_subdriver },	/* Krauler UP-M500VA */
	{ USB_DEVICE(NONAME0001_VENDORID,	0x0000),	NULL,		"MEC0003",		&snr_subdriver },	/* SNR-UPS-LID-XXXX UPSes */
	{ USB_DEVICE(LAKEVIEW_VENDORID,	0x1234),	NULL,		NULL,			&armac_subdriver },	/* Armac UPS and maybe other richcomm-like or using old PowerManagerII software */
	/* End of list */
	{ -1,	-1,	NULL,	NULL,	NULL }
};

static int qx_is_usb_device_supported(qx_usb_device_id_t *usb_device_id_list, USBDevice_t *device)
{
	int			retval = NOT_SUPPORTED;
	qx_usb_device_id_t	*usbdev;

	for (usbdev = usb_device_id_list; usbdev->vendorID != -1; usbdev++) {

		if (usbdev->vendorID != device->VendorID)
			continue;

		/* Flag as possibly supported if we see a known vendor */
		retval = POSSIBLY_SUPPORTED;

		if (usbdev->productID != device->ProductID)
			continue;

		if (usbdev->vendor
		&& (!device->Vendor || strcasecmp(usbdev->vendor, device->Vendor))
		) {
			continue;
		}

		if (usbdev->product
		&& (!device->Product || strcasecmp(usbdev->product, device->Product))
		) {
			continue;
		}

		/* Call the specific handler, if it exists */
		if (usbdev->fun != NULL)
			(*usbdev->fun)(device);

		if (subdriver_command)
			return SUPPORTED;

	}

	return retval;
}

static int	device_match_func(USBDevice_t *hd, void *privdata)
{
	NUT_UNUSED_VARIABLE(privdata);

	if (subdriver_command) {
		return 1;
	}

	switch (qx_is_usb_device_supported(qx_usb_id, hd))
	{
	case SUPPORTED:
		return 1;

	case POSSIBLY_SUPPORTED:
	case NOT_SUPPORTED:
	default:
		return 0;
	}
}

static USBDeviceMatcher_t	device_matcher = {
	&device_match_func,
	NULL,
	NULL
};
#endif	/* QX_USB && !TESTING */


/* == Driver functions implementations == */

/* See header file for details. */
int	instcmd(const char *cmdname, const char *extradata)
{
	item_t	*item;
	char	value[SMALLBUF];

	if (!strcasecmp(cmdname, "beeper.off")) {
		/* Compatibility mode for old command */
		upslogx(LOG_WARNING,
			"The 'beeper.off' command has been renamed to 'beeper.disable'");
		return instcmd("beeper.disable", NULL);
	}

	if (!strcasecmp(cmdname, "beeper.on")) {
		/* Compatibility mode for old command */
		upslogx(LOG_WARNING,
			"The 'beeper.on' command has been renamed to 'beeper.enable'");
		return instcmd("beeper.enable", NULL);
	}

	upsdebug_INSTCMD_STARTING(cmdname, extradata);

	/* Historically we did user-visible LOG_INFO in this driver
	 * with this markup, so we still do */
	upslogx(LOG_INFO, "%s(%s, %s)",
		__func__, NUT_STRARG(cmdname),
		extradata ? extradata : "[NULL]");

	/* Retrieve item by command name */
	item = find_nut_info(cmdname, QX_FLAG_CMD, QX_FLAG_SKIP);

	/* Check for fallback if not found */
	if (item == NULL) {
		/* Process aliases/fallbacks */

		if (!strcasecmp(cmdname, "load.on")) {
			return instcmd("load.on.delay", "0");
		}

		if (!strcasecmp(cmdname, "load.off")) {
			return instcmd("load.off.delay", "0");
		}

		if (!strcasecmp(cmdname, "shutdown.return")) {

			int	ret;

			/* Ensure "ups.start.auto" is set to "yes", if supported */
			if (dstate_getinfo("ups.start.auto")) {
				if (setvar("ups.start.auto", "yes") != STAT_SET_HANDLED) {
					upslogx(LOG_INSTCMD_FAILED, "%s: FAILED", __func__);
					return STAT_INSTCMD_FAILED;
				}
			}

			ret = instcmd("load.on.delay", dstate_getinfo("ups.delay.start"));
			if (ret != STAT_INSTCMD_HANDLED) {
				return ret;
			}

			return instcmd("load.off.delay",
				dstate_getinfo("ups.delay.shutdown"));

		}

		if (!strcasecmp(cmdname, "shutdown.stayoff")) {

			int	ret;

			/* Ensure "ups.start.auto" is set to "no", if supported */
			if (dstate_getinfo("ups.start.auto")) {
				if (setvar("ups.start.auto", "no") != STAT_SET_HANDLED) {
					upslogx(LOG_INSTCMD_FAILED, "%s: FAILED", __func__);
					return STAT_INSTCMD_FAILED;
				}
			}

			ret = instcmd("load.on.delay", "-1");
			if (ret != STAT_INSTCMD_HANDLED) {
				return ret;
			}

			return instcmd("load.off.delay",
				dstate_getinfo("ups.delay.shutdown"));

		}

		upsdebugx(2, "%s: command %s unavailable", __func__, cmdname);
		return STAT_INSTCMD_INVALID;
	}

	/* If extradata is empty, use the default value
	 * from the QX to NUT table, if any */
	extradata = extradata ? extradata : item->dfl;
	snprintf(value, sizeof(value), "%s", extradata ? extradata : "");

	errno = 0;
	/* Preprocess command */
	if (item->preprocess != NULL
	&&  item->preprocess(item, value, sizeof(value))
	) {
		/* Something went wrong */
		upslogx(LOG_INSTCMD_FAILED, "%s: FAILED", __func__);
		return (errno == EINVAL ? STAT_INSTCMD_CONVERSION_FAILED : STAT_INSTCMD_FAILED);
	}

	/* No preprocess function -> nothing to do with extradata */
	if (item->preprocess == NULL)
		snprintf(value, sizeof(value), "%s", "");

	/* Send the command, get the reply */
	upslog_INSTCMD_POWERSTATE_CHECKED(cmdname, extradata);
	errno = 0;
	if (qx_process(item, strlen(value) > 0 ? value : NULL)) {
		/* Something went wrong */
		upslogx(LOG_INSTCMD_FAILED, "%s: FAILED", __func__);
		return (errno == EINVAL ? STAT_INSTCMD_CONVERSION_FAILED : STAT_INSTCMD_FAILED);
	}

	/* We got a reply from the UPS:
	 * either subdriver->accepted (-> command handled)
	 * or the command itself echoed back (-> command failed)
	 */
	if (strlen(item->value) > 0) {

		if (subdriver->accepted != NULL
		&& !strcasecmp(item->value, subdriver->accepted)
		) {
			upslogx(LOG_INFO, "%s: SUCCEED", __func__);
			/* Set the status so that SEMI_STATIC vars are polled */
			data_has_changed = TRUE;
			return STAT_INSTCMD_HANDLED;
		}

		upslogx(LOG_INSTCMD_FAILED, "%s: FAILED", __func__);
		return STAT_INSTCMD_FAILED;

	}

	/* No reply from the UPS -> command handled */
	upslogx(LOG_INFO, "%s: SUCCEED", __func__);
	/* Set the status so that SEMI_STATIC vars are polled */
	data_has_changed = TRUE;
	return STAT_INSTCMD_HANDLED;
}

/* See header file for details. */
int	setvar(const char *varname, const char *val)
{
	item_t		*item;
	char		value[SMALLBUF];
	st_tree_t	*root = (st_tree_t *)dstate_getroot();
	int		ok = 0;

	upsdebug_SET_STARTING(varname, val);

	/* Retrieve variable */
	item = find_nut_info(varname, QX_FLAG_SETVAR, QX_FLAG_SKIP);

	if (item == NULL) {
		upsdebugx(2, "%s: element %s unavailable", __func__, varname);
		return STAT_SET_UNKNOWN;
	}

	/* No NUT variable is available for this item, so we're handling
	 * a one-time setvar from ups.conf */
	if (item->qxflags & QX_FLAG_NONUT) {

		const char	*userval;

		/* Nothing to do */
		if (!testvar(item->info_type)) {
			upsdebugx(2, "%s: nothing to do... [%s]",
				__func__, item->info_type);
			return STAT_SET_HANDLED;
		}

		userval = getval(item->info_type);

		upslogx(LOG_INFO, "%s(%s, %s)",
			__func__, varname,
			userval ? userval : "[NULL]");

		snprintf(value, sizeof(value), "%s", userval ? userval : "");

	/* This item is available in NUT */
	} else {

		upslogx(LOG_INFO, "%s(%s, %s)",
			__func__, varname,
			strlen(val) ? val : "[NULL]");

		if (!strlen(val)) {
			/* FIXME: ..._INVALID? ..._CONVERSION_FAILED? */
			upslogx(LOG_SET_UNKNOWN, "%s: value not given for %s",
				__func__, item->info_type);
			return STAT_SET_UNKNOWN;	/* TODO: HANDLED but FAILED, not UNKNOWN! */
		}

		snprintf(value, sizeof(value), "%s", val);

		/* Nothing to do */
		if (!strcasecmp(dstate_getinfo(item->info_type), value)) {
			upslogx(LOG_INFO, "%s: nothing to do... [%s]",
				__func__, item->info_type);
			return STAT_SET_HANDLED;
		}

	}

	/* Check if given value is in the range of accepted values (range) */
	if (item->qxflags & QX_FLAG_RANGE) {

		long	valuetoset, min, max;

		if (strspn(value, "0123456789 .") != strlen(value)) {
			/* FIXME: ..._CONVERSION_FAILED? */
			upslogx(LOG_SET_UNKNOWN, "%s: non numerical value [%s: %s]",
				__func__, item->info_type, value);
			return STAT_SET_UNKNOWN;	/* TODO: HANDLED but FAILED, not UNKNOWN! */
		}

		valuetoset = strtol(value, NULL, 10);

		/* No NUT var is available for this item, so
		 * take its range from qx2nut table */
		if (item->qxflags & QX_FLAG_NONUT) {

			info_rw_t	*rvalue;

			if (!strlen(value)) {
				/* FIXME: ..._INVALID? ..._CONVERSION_FAILED? */
				upslogx(LOG_SET_UNKNOWN, "%s: value not given for %s",
					__func__, item->info_type);
				return STAT_SET_UNKNOWN;	/* TODO: HANDLED but FAILED, not UNKNOWN! */
			}

			min = max = -1;

			/* Loop on all existing values */
			for (rvalue = item->info_rw; rvalue != NULL && strlen(rvalue->value) > 0; rvalue++) {

				if (rvalue->preprocess
				&&  rvalue->preprocess(rvalue->value, sizeof(rvalue->value))
				) {
					continue;
				}

				if (min < 0) {
					min = strtol(rvalue->value, NULL, 10);
					continue;
				}

				max = strtol(rvalue->value, NULL, 10);

				/* valuetoset is in the range */
				if (min <= valuetoset && valuetoset <= max) {
					ok = 1;
					break;
				}

				min = -1;
				max = -1;

			}

		/* We have a NUT var for this item, so check given value
		 * against the already set range */
		} else {

			const range_t	*range = state_getrangelist(root, item->info_type);

			/* Unable to find tree node for var */
			if (!range) {
				upsdebugx(2, "%s: unable to find tree node for %s",
					__func__, item->info_type);
				return STAT_SET_UNKNOWN;
			}

			while (range) {

				min = range->min;
				max = range->max;

				/* valuetoset is in the range */
				if (min <= valuetoset && valuetoset <= max) {
					ok = 1;
					break;
				}
				range = range->next;
			}

		}

		if (!ok) {
			/* FIXME: ..._INVALID? ..._CONVERSION_FAILED? */
			upslogx(LOG_SET_UNKNOWN, "%s: value out of range [%s: %s]",
				__func__, item->info_type, value);
			return STAT_SET_UNKNOWN;	/* TODO: HANDLED but FAILED, not UNKNOWN! */
		}

	/* Check if given value is in the range of accepted values (enum) */
	} else if (item->qxflags & QX_FLAG_ENUM) {

		/* No NUT var is available for this item, so
		 * take its range from qx2nut table */
		if (item->qxflags & QX_FLAG_NONUT) {

			info_rw_t	*envalue;

			if (!strlen(value)) {
				/* FIXME: ..._INVALID? ..._CONVERSION_FAILED? */
				upslogx(LOG_SET_UNKNOWN, "%s: value not given for %s",
					__func__, item->info_type);
				return STAT_SET_UNKNOWN;	/* TODO: HANDLED but FAILED, not UNKNOWN! */
			}

			/* Loop on all existing values */
			for (envalue = item->info_rw; envalue != NULL && strlen(envalue->value) > 0; envalue++) {

				if (envalue->preprocess
				&&  envalue->preprocess(envalue->value, sizeof(envalue->value))
				) {
					continue;
				}

				if (strcasecmp(envalue->value, value))
					continue;

				/* value found */
				ok = 1;
				break;

			}

		/* We have a NUT var for this item, so check given value
		 * against the already set range */
		} else {

			const enum_t	*enumlist = state_getenumlist(root, item->info_type);

			/* Unable to find tree node for var */
			if (!enumlist) {
				upsdebugx(2, "%s: unable to find tree node for %s",
					__func__, item->info_type);
				return STAT_SET_UNKNOWN;
			}

			while (enumlist) {

				/* If this is not the right value, go on to the next */
				if (strcasecmp(enumlist->val, value)) {
					enumlist = enumlist->next;
					continue;
				}

				/* value found in enumlist */
				ok = 1;
				break;
			}

		}

		if (!ok) {
			/* FIXME: ..._INVALID? ..._CONVERSION_FAILED? */
			upslogx(LOG_SET_UNKNOWN, "%s: value out of range [%s: %s]",
				__func__, item->info_type, value);
			return STAT_SET_UNKNOWN;	/* TODO: HANDLED but FAILED, not UNKNOWN! */
		}

	/* Check if given value is not too long (string) */
	} else if (item->info_flags & ST_FLAG_STRING) {

		const long	aux = state_getaux(root, item->info_type);

		/* Unable to find tree node for var */
		if (aux < 0) {
			upsdebugx(2, "%s: unable to find tree node for %s",
				__func__, item->info_type);
			return STAT_SET_UNKNOWN;
		}

		/* FIXME? Should this cast to "long"?
		 * An int-size string is quite a lot already,
		 * even on architectures with a moderate INTMAX
		 */
		if (aux < (int)strlen(value)) {
			/* FIXME: ..._INVALID? ..._CONVERSION_FAILED? */
			upslogx(LOG_SET_UNKNOWN, "%s: value is too long [%s: %s]",
				__func__, item->info_type, value);
			return STAT_SET_UNKNOWN;	/* TODO: HANDLED but FAILED, not UNKNOWN! */
		}

	}

	/* Preprocess value: from NUT-compliant to UPS-compliant */
	errno = 0;
	if (item->preprocess != NULL
	&&  item->preprocess(item, value, sizeof(value))
	) {
		/* Something went wrong */
		/* FIXME: Actually ..._FAILED? */
		upslogx(LOG_SET_UNKNOWN, "%s: FAILED", __func__);
		/* TODO: HANDLED but FAILED, not UNKNOWN! */
		return (errno == EINVAL ? STAT_SET_CONVERSION_FAILED : STAT_SET_UNKNOWN);
	}

	/* Handle server side variable */
	if (item->qxflags & QX_FLAG_ABSENT) {
		upsdebugx(2, "%s: setting server side variable %s",
			__func__, item->info_type);
		dstate_setinfo(item->info_type, "%s", value);
		upslogx(LOG_INFO, "%s: SUCCEED", __func__);
		return STAT_SET_HANDLED;
	}

	/* No preprocess function -> nothing to do with val */
	if (item->preprocess == NULL)
		snprintf(value, sizeof(value), "%s", "");

	/* Actual variable setting */
	errno = 0;
	if (qx_process(item, strlen(value) > 0 ? value : NULL)) {
		/* Something went wrong */
		/* FIXME: Actually ..._FAILED? */
		upslogx(LOG_SET_UNKNOWN, "%s: FAILED", __func__);
		/* TODO: HANDLED but FAILED, not UNKNOWN! */
		return (errno == EINVAL ? STAT_SET_CONVERSION_FAILED : STAT_SET_UNKNOWN);
	}

	/* We got a reply from the UPS:
	 * either subdriver->accepted (-> command handled)
	 * or the command itself echoed back (-> command failed) */
	if (strlen(item->value) > 0) {

		if (subdriver->accepted != NULL
		&&  !strcasecmp(item->value, subdriver->accepted)
		) {
			upslogx(LOG_INFO, "%s: SUCCEED", __func__);
			/* Set the status so that SEMI_STATIC vars are polled */
			data_has_changed = TRUE;
			return STAT_SET_HANDLED;
		}

		/* FIXME: Actually ..._FAILED? */
		upslogx(LOG_SET_UNKNOWN, "%s: FAILED", __func__);
		return STAT_SET_UNKNOWN;	/* TODO: HANDLED but FAILED, not UNKNOWN! */

	}

	/* No reply from the UPS -> command handled */
	upslogx(LOG_INFO, "%s: SUCCEED", __func__);
	/* Set the status so that SEMI_STATIC vars are polled */
	data_has_changed = TRUE;
	return STAT_SET_HANDLED;
}

/* Try to shutdown the UPS */
void	upsdrv_shutdown(void)
{
	/* Only implement "shutdown.default"; do not invoke
	 * general handling of other `sdcommands` here */

	int		retry;
	item_t		*item;
	const char	*val;

	upsdebugx(1, "%s...", __func__);

	/* FIXME: Use common "sdcommands" feature to
	 * replace tunables used below ("stayoff" etc).
	 */

	/* Get user-defined delays */

	/* Start delay */
	item = find_nut_info("ups.delay.start", 0, QX_FLAG_SKIP);

	/* Don't know what happened */
	if (!item) {
		upslogx(LOG_ERR, "Unable to set start delay");
		if (handling_upsdrv_shutdown > 0)
			set_exit_flag(EF_EXIT_FAILURE);
		return;
	}

	/* Set the default value */
	dstate_setinfo(item->info_type, "%s", item->dfl);

	/* Set var flags/range/enum */
	qx_set_var(item);

	/* Retrieve user defined delay settings */
	val = getval(QX_VAR_ONDELAY);

	if (val && setvar(item->info_type, val) != STAT_SET_HANDLED) {
		upslogx(LOG_ERR, "Start delay '%s' out of range", val);
		if (handling_upsdrv_shutdown > 0)
			set_exit_flag(EF_EXIT_FAILURE);
		return;
	}

	/* Shutdown delay */
	item = find_nut_info("ups.delay.shutdown", 0, QX_FLAG_SKIP);

	/* Don't know what happened */
	if (!item) {
		upslogx(LOG_ERR, "Unable to set shutdown delay");
		if (handling_upsdrv_shutdown > 0)
			set_exit_flag(EF_EXIT_FAILURE);
		return;
	}

	/* Set the default value */
	dstate_setinfo(item->info_type, "%s", item->dfl);

	/* Set var flags/range/enum */
	qx_set_var(item);

	/* Retrieve user defined delay settings */
	val = getval(QX_VAR_OFFDELAY);

	if (val && setvar(item->info_type, val) != STAT_SET_HANDLED) {
		upslogx(LOG_ERR, "Shutdown delay '%s' out of range", val);
		if (handling_upsdrv_shutdown > 0)
			set_exit_flag(EF_EXIT_FAILURE);
		return;
	}

	/* Stop pending shutdowns */
	if (find_nut_info("shutdown.stop", QX_FLAG_CMD, QX_FLAG_SKIP)) {
		for (retry = 1; retry <= MAXTRIES; retry++) {

			if (instcmd("shutdown.stop", NULL) != STAT_INSTCMD_HANDLED) {
				continue;
			}

			break;

		}

		if (retry > MAXTRIES) {
			upslogx(LOG_NOTICE, "No shutdown pending");
		}
	}

	/* Shutdown */
	for (retry = 1; retry <= MAXTRIES; retry++) {
		if (testvar("stayoff")) {
			if (instcmd("shutdown.stayoff", NULL) != STAT_INSTCMD_HANDLED) {
				continue;
			}
		} else {
			if (instcmd("shutdown.return", NULL) != STAT_INSTCMD_HANDLED) {
				continue;
			}
		}

		upslogx(LOG_ERR, "Shutting down in %s seconds",
			dstate_getinfo("ups.delay.shutdown"));
		if (handling_upsdrv_shutdown > 0)
			set_exit_flag(EF_EXIT_SUCCESS);
		return;
	}

	upslogx(LOG_ERR, "Shutdown failed!");
	if (handling_upsdrv_shutdown > 0)
		set_exit_flag(EF_EXIT_FAILURE);
}

#ifdef QX_USB
#	ifndef TESTING
		static const struct {
			const char	*name;
			int		(*command)(const char *cmd, size_t cmdlen, char *buf, size_t buflen);
		} usbsubdriver[] = {
			{ "cypress", &cypress_command },
			{ "phoenixtec", &phoenixtec_command },
			{ "phoenix", &phoenix_command },
			{ "ippon", &ippon_command },
			{ "omron", &omron_command },
			{ "krauler", &krauler_command },
			{ "fabula", &fabula_command },
			{ "hunnox", &hunnox_command },
			{ "ebkpro", &ebkpro_command },
			{ "fuji", &fuji_command },
			{ "sgs", &sgs_command },
			{ "snr", &snr_command },
			{ "ablerex", &ablerex_command },
			{ "armac", &armac_command },
			{ "richcomm-svc", &richcomm_svc_command },
			{ "gtec", &gtec_command },
			{ NULL, NULL }
		};
#	endif
#endif


void	upsdrv_help(void)
{
#ifndef TESTING
	size_t i;
	size_t len = 0, maxlen_prot = 0;
	char	subdrv_name[SMALLBUF], *p;

# ifdef QX_USB
	/* Subdrivers have special SOMETHING_command() handling and
	 * are listed in usbsubdriver[] array (just above in this
	 * source file).
	 */
	size_t maxlen_usb = 0;

	printf("\nAcceptable values for USB 'subdriver' via -x or ups.conf in this driver:\n");

	/* Calculate the longest USB subdriver name for print alignment */
	for (i = 0; usbsubdriver[i].name != NULL; i++) {
		len = strlen(usbsubdriver[i].name);
		if (len > maxlen_usb)
			maxlen_usb = len;
	}

	for (i = 0; usbsubdriver[i].name != NULL; i++) {
		printf("  %*s\n", (int)maxlen_usb, usbsubdriver[i].name);
	}
# endif	/* QX_USB*/

	/* Protocols are the first token from "name" field in
	 * subdriver_t instances in files like nutdrv_qx_mecer.c
	 */
	printf("\nAcceptable values for 'protocol' via -x or ups.conf in this driver:\n");

	/* Calculate the longest protocol name for print alignment */
	for (i = 0; subdriver_list[i] != NULL; i++) {
		snprintf(subdrv_name, sizeof(subdrv_name), "%.*s",
			(int)strcspn(subdriver_list[i]->name, " "),
			subdriver_list[i]->name);
		len = strlen(subdrv_name);
		if (len > maxlen_prot)
			maxlen_prot = len;
	}

	for (i = 0; subdriver_list[i] != NULL; i++) {
		snprintf(subdrv_name, sizeof(subdrv_name), "%.*s",
			(int)strcspn(subdriver_list[i]->name, " "),
			subdriver_list[i]->name);

		/* lowercase the (ASCII) string */
		for (p = subdrv_name; *p; ++p)
			*p = tolower((unsigned char)(*p));

		printf("  %*s\n", (int)maxlen_prot, subdrv_name);
	}
#endif	/* TESTING */
}

/* optionally tweak prognames[] entries */
void upsdrv_tweak_prognames(void)
{
}

/* Adding flags/vars */
void	upsdrv_makevartable(void)
{
	char	temp[SMALLBUF];
	int	i;

	upsdebugx(1, "%s...", __func__);

	snprintf(temp, sizeof(temp),
		"Set shutdown delay, in seconds (default=%s)", DEFAULT_OFFDELAY);
	addvar(VAR_VALUE, QX_VAR_OFFDELAY, temp);

	snprintf(temp, sizeof(temp),
		"Set startup delay, in seconds (default=%s)", DEFAULT_ONDELAY);
	addvar(VAR_VALUE, QX_VAR_ONDELAY, temp);

	addvar(VAR_FLAG, "stayoff",
		"If invoked the UPS won't return after a shutdown when FSD arises");

	snprintf(temp, sizeof(temp),
		"Set polling frequency, in seconds, to reduce data flow (default=%d)",
		DEFAULT_POLLFREQ);
	addvar(VAR_VALUE, QX_VAR_POLLFREQ, temp);

	addvar(VAR_VALUE, "protocol",
		"Preselect communication protocol (skip autodetection)");

	/* battery.{charge,runtime} guesstimation */
	addvar(VAR_VALUE, "runtimecal",
		"Parameters used for runtime calculation");
	addvar(VAR_VALUE, "chargetime",
		"Nominal charge time for UPS battery");
	addvar(VAR_VALUE, "idleload",
		"Minimum load to be used for runtime calculation");

	addvar(VAR_FLAG, "battery_voltage_reports_one_pack",
		"If your device natively reports battery.voltage of a single cell/pack, "
		"multiply that into voltage of the whole battery assembly. "
		"You may need an override.battery.packs=N setting also.");

#ifdef QX_USB
	addvar(VAR_VALUE, "subdriver", "Serial-over-USB subdriver selection");

	/* allow -x vendor=X, vendorid=X, product=X, productid=X, serial=X */
	nut_usb_addvars();

	addvar(VAR_VALUE, "langid_fix",
		"Apply the language ID workaround to the krauler subdriver "
		"(0x409 or 0x4095)");
	addvar(VAR_FLAG, "noscanlangid", "Don't autoscan valid range for langid");

	addvar(VAR_VALUE, "cypress_drain_quirk",
		"Enable or disable USB buffer drain from stale data for devices "
		"with cypress subdriver (default: enabled for 0665:5161)");
#endif	/* QX_USB */

#ifdef QX_SERIAL
	addvar(VAR_VALUE, "cablepower", "Set cable power for serial interface");
#endif	/* QX_SERIAL */

	/* Subdrivers flags/vars */
	for (i = 0; subdriver_list[i] != NULL; i++) {

		if (subdriver_list[i]->makevartable != NULL)
			subdriver_list[i]->makevartable();

	}
}

/* Update UPS status/infos */
void	upsdrv_updateinfo(void)
{
	time_t		now;
	static int	retry = 0;

	upsdebugx(1, "%s...", __func__);

	time(&now);

	/* Only EBKPRO retries missing F nominal ratings at 5/10/20/60s. */
	if (subdriver == &ebkpro_subdriver)
		ebkpro_retry_ratings(now);

	/* Clear status buffer before beginning */
	status_init();
	buzzmode_init();

	/* Do a full update (polling) every pollfreq or upon data change
	 * (i.e. setvar/instcmd) */
	if ((now > (lastpoll + pollfreq)) || (data_has_changed == TRUE)) {

		upsdebugx(1, "Full update...");

		/* Clear ups_status */
		ups_status = 0;

		alarm_init();

		if (qx_ups_walk(QX_WALKMODE_FULL_UPDATE) == FALSE) {

			if (retry < MAXTRIES || retry == MAXTRIES) {
				upsdebugx(1,
					"Communications with the UPS lost: status read failed!");
				retry++;
			} else {
				dstate_datastale();
			}

			return;
		}

		lastpoll = now;
		data_has_changed = FALSE;

		ups_alarm_set();
		alarm_commit();

	} else {

		upsdebugx(1, "Quick update...");

		/* Quick poll data only to see if the UPS is still connected */
		if (qx_ups_walk(QX_WALKMODE_QUICK_UPDATE) == FALSE) {

			if (retry < MAXTRIES || retry == MAXTRIES) {
				upsdebugx(1,
					"Communications with the UPS lost: status read failed!");
				retry++;
			} else {
				dstate_datastale();
			}

			return;
		}

	}

	ups_status_set();
	buzzmode_commit();
	status_commit();

	if (retry > MAXTRIES) {
		upslogx(LOG_NOTICE, "Communications with the UPS re-established");
	}

	retry = 0;

	dstate_dataok();

	upsdebugx(1, "%s finished", __func__);
}

/* Initialise data from UPS */
void	upsdrv_initinfo(void)
{
	char	*val;

	upsdebugx(1, "%s...", __func__);

	dstate_setinfo("driver.version.data", "%s", subdriver->name);

	/* Initialise data */
	if (qx_ups_walk(QX_WALKMODE_INIT) == FALSE) {
		fatalx(EXIT_FAILURE, "Can't initialise data from the UPS");
	}

	analyze_mapping_usage();

	/* Init battery guesstimation */
	qx_initbattery();

	if (dstate_getinfo("ups.delay.start")) {

		/* Retrieve user defined delay settings */
		val = getval(QX_VAR_ONDELAY);

		if (val && setvar("ups.delay.start", val) != STAT_SET_HANDLED) {
			fatalx(EXIT_FAILURE, "Start delay '%s' out of range", val);
		}

	}

	if (dstate_getinfo("ups.delay.shutdown")) {

		/* Retrieve user defined delay settings */
		val = getval(QX_VAR_OFFDELAY);

		if (val && setvar("ups.delay.shutdown", val) != STAT_SET_HANDLED) {
			fatalx(EXIT_FAILURE, "Shutdown delay '%s' out of range", val);
		}

	}

	if (!find_nut_info("load.off", QX_FLAG_CMD, QX_FLAG_SKIP)
	&&  find_nut_info("load.off.delay", QX_FLAG_CMD, QX_FLAG_SKIP)
	) {
		/* Adds default with a delay value of '0' (= immediate) */
		dstate_addcmd("load.off");
	}

	if (!find_nut_info("load.on", QX_FLAG_CMD, QX_FLAG_SKIP)
	&&  find_nut_info("load.on.delay", QX_FLAG_CMD, QX_FLAG_SKIP)
	) {
		/* Adds default with a delay value of '0' (= immediate) */
		dstate_addcmd("load.on");
	}

	/* Init polling frequency */
	val = getval(QX_VAR_POLLFREQ);
	if (val)
		pollfreq = strtol(val, NULL, 10);

	dstate_setinfo("driver.parameter.pollfreq", "%ld", pollfreq);

	time(&lastpoll);

	/* Install handlers */
	upsh.setvar = setvar;
	upsh.instcmd = instcmd;

	/* Subdriver initinfo */
	if (subdriver->initinfo != NULL) {
		upsdebugx(2, "%s calling subdriver-specific initinfo()...", __func__);
		subdriver->initinfo();
	} else {
		upsdebugx(2, "%s there is no subdriver-specific initinfo() to call", __func__);
	}

	upsdebugx(1, "%s finished", __func__);
}

/* Open the port and the like and choose the subdriver */
void	upsdrv_initups(void)
{
#ifdef QX_USB
# ifndef TESTING
	int	ret, langid;
	char	tbuf[255];	/* Some devices choke on size > 255 */
	char	*regex_array[USBMATCHER_REGEXP_ARRAY_LIMIT];
	char	*subdrv;
# endif
#endif
	const char	*val;

	upsdebugx(1, "%s...", __func__);

#if defined(QX_SERIAL) && defined(QX_USB)

	/* Whether the device is connected through USB or serial */
	if (
		!strcasecmp(device_path, "auto") ||
		getval("subdriver") ||
		getval("vendorid") ||
		getval("productid") ||
		getval("vendor") ||
		getval("product") ||
		getval("serial") ||
		getval("bus") ||
		getval("langid_fix") ||
		getval("cypress_drain_quirk")
# if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
		|| getval("busport")
# endif
	) {
		/* USB */
		is_usb = 1;

		/* FIXME: Revise when/if we add support for port devfs paths */
		/* NOTE: We also get a more detailed message below with
		 * the warn_if_bad_usb_port_filename() method */
		if (strcasecmp(device_path, "auto")) {
			upslogx(LOG_WARNING, "WARNING: port='%s' would be ignored, since other options indicate USB mode", device_path);
		}
	} else {
		/* Serial */
		is_usb = 0;
	}

#endif	/* QX_SERIAL && QX_USB */

/* Serial */
#ifdef QX_SERIAL

#	ifdef QX_USB
	if (!is_usb) {
#	else
	{ /* scoping */
#	endif	/* QX_USB */

#	ifndef TESTING

		const struct {
			const char	*val;
			const int	dtr;
			const int	rts;
		} cablepower[] = {
			{ "normal",	1, 0 },	/* Default */
			{ "reverse",	0, 1 },
			{ "both",	1, 1 },
			{ "none",	0, 0 },
			{ NULL, 0, 0 }
		};

		int		i;
		struct termios	tio;

		/* Open and lock the serial port and set the speed to 2400 baud. */
		upsfd = ser_open(device_path);
		ser_set_speed(upsfd, device_path, B2400);

		if (tcgetattr(upsfd, &tio)) {
			fatal_with_errno(EXIT_FAILURE, "tcgetattr");
		}

		/* Use canonical mode input processing (to read reply line) */
		tio.c_lflag |= ICANON;	/* Canonical input (erase and kill processing) */

		tio.c_cc[VEOF] = _POSIX_VDISABLE;
		tio.c_cc[VEOL] = '\r';
		tio.c_cc[VERASE] = _POSIX_VDISABLE;
		tio.c_cc[VINTR] = _POSIX_VDISABLE;
		tio.c_cc[VKILL] = _POSIX_VDISABLE;
		tio.c_cc[VQUIT] = _POSIX_VDISABLE;
		tio.c_cc[VSUSP] = _POSIX_VDISABLE;
		tio.c_cc[VSTART] = _POSIX_VDISABLE;
		tio.c_cc[VSTOP] = _POSIX_VDISABLE;

		if (tcsetattr(upsfd, TCSANOW, &tio)) {
			fatal_with_errno(EXIT_FAILURE, "tcsetattr");
		}

		val = getval("cablepower");
		for (i = 0; val && cablepower[i].val; i++) {

			if (!strcasecmp(val, cablepower[i].val)) {
				break;
			}
		}

		if (!cablepower[i].val) {
			fatalx(EXIT_FAILURE, "Value '%s' not valid for 'cablepower'", val);
		}

		ser_set_dtr(upsfd, cablepower[i].dtr);
		ser_set_rts(upsfd, cablepower[i].rts);

		/* Allow some time to settle for the cablepower */
		usleep(1100000);

#	endif	/* TESTING */

#	ifdef QX_USB
	} else {	/* is_usb */
#	else
	} /* end of scoping */
#	endif	/* QX_USB */

#endif	/* QX_SERIAL */

/* USB */
#ifdef QX_USB

		warn_if_bad_usb_port_filename(device_path);

# ifndef TESTING
		subdrv = getval("subdriver");

		regex_array[0] = getval("vendorid");
		regex_array[1] = getval("productid");
		regex_array[2] = getval("vendor");
		regex_array[3] = getval("product");
		regex_array[4] = getval("serial");
		regex_array[5] = getval("bus");
		regex_array[6] = getval("device");
#  if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
		regex_array[7] = getval("busport");
#  else
		if (getval("busport")) {
			upslogx(LOG_WARNING, "\"busport\" is configured for the device, but is not actually handled by current build combination of NUT and libusb (ignored)");
		}
#  endif

		/* Check for language ID workaround (#1) */
		if (getval("langid_fix")) {
			/* Skip "0x" prefix and set back to hexadecimal */
			unsigned int u_langid_fix;
			if ( (sscanf(getval("langid_fix") + 2, "%x", &u_langid_fix) != 1)
			||   (u_langid_fix > INT_MAX)
			) {
				upslogx(LOG_NOTICE, "Error enabling language ID workaround");
			} else {
				langid_fix = (int)u_langid_fix;
				upsdebugx(2,
					"Language ID workaround enabled (using '0x%x')",
					(unsigned int)langid_fix);
			}
		}

		if ((val = getval("cypress_drain_quirk"))) {
			if (!strcmp(val, "1") || !strcasecmp(val, "on") || !strcasecmp(val, "yes") || !strcasecmp(val, "true")) {
				upsdebugx(2, "cypress_drain_quirk explicitly enabled: %s", val);
				cypress_drain_quirk_setting = 1;
			} else if (!strcmp(val, "0") || !strcasecmp(val, "off") || !strcasecmp(val, "no") || !strcasecmp(val, "false")) {
				upsdebugx(2, "cypress_drain_quirk explicitly disabled: %s", val);
				cypress_drain_quirk_setting = 0;
			} else if (!strcmp(val, "-1") || !strcasecmp(val, "null")) {
				upsdebugx(2, "cypress_drain_quirk ignored (driver will choose by USB ID): %s", val);
				cypress_drain_quirk_setting = -1;
			} else {
				upslogx(LOG_NOTICE, "Error enabling cypress_drain_quirk: unsupported value, ignored");
			}
		}

		/* Pick up the subdriver name if set explicitly */
		if (subdrv) {

			int	i;

			if (!regex_array[0] || !regex_array[1]) {
				fatalx(EXIT_FAILURE,
					"When specifying a USB 'subdriver', "
					"'vendorid' and 'productid' are mandatory.");
			}

			for (i = 0; usbsubdriver[i].name; i++) {

				if (strcasecmp(subdrv, usbsubdriver[i].name)) {
					continue;
				}

				subdriver_command = usbsubdriver[i].command;
				break;
			}

			if (!subdriver_command) {
				fatalx(EXIT_FAILURE, "Subdriver '%s' not found!", subdrv);
			}

		}

		ret = USBNewRegexMatcher(&regex_matcher,
			regex_array,
			REG_ICASE | REG_EXTENDED);
		switch (ret)
		{
		case -1:
			fatal_with_errno(EXIT_FAILURE, "USBNewRegexMatcher");
		case 0:
			break;	/* All is well */
		default:
			fatalx(EXIT_FAILURE,
				"Invalid regular expression: %s",
				regex_array[ret]);
		}

		/* Link the matchers */
		regex_matcher->next = &device_matcher;

		ret = usb->open_dev(&udev, &usbdevice, regex_matcher, NULL);
		if (ret < 0) {
			fatalx(EXIT_FAILURE,
				"No supported devices found. "
				"Please check your device availability with 'lsusb'\n"
				"and make sure you have an up-to-date version of NUT. "
				"If this does not help,\n"
				"try running the driver with at least 'subdriver', "
				"'vendorid' and 'productid'\n"
				"options specified. Please refer to the man page "
				"for details about these options\n"
				"(man 8 nutdrv_qx).\n");
		}

		if (!subdriver_command) {
			fatalx(EXIT_FAILURE, "No subdriver selected");
		}

		/* The cypress_drain_quirk setting, or else the default for the
		 * device's USB ID (whether the subdriver was chosen explicitly
		 * or by the USB ID) */
		if (subdriver_command == &cypress_command) {
			switch (cypress_drain_quirk_setting) {
				case 0: cypress_0665_5161_quirk = FALSE; break;
				case 1: cypress_0665_5161_quirk = TRUE; break;
				default:
					cypress_0665_5161_quirk =
						(usbdevice.VendorID == CYPRESS_VENDORID
						 && usbdevice.ProductID == 0x5161) ? TRUE : FALSE;
			}
		}

		/* Create a new matcher for later reopening */
		ret = USBNewExactMatcher(&reopen_matcher, &usbdevice);
		if (ret) {
			fatal_with_errno(EXIT_FAILURE, "USBNewExactMatcher");
		}

		/* Link the matchers */
		reopen_matcher->next = regex_matcher;

		dstate_setinfo("ups.vendorid", "%04x", usbdevice.VendorID);
		dstate_setinfo("ups.productid", "%04x", usbdevice.ProductID);

		/* Check for language ID workaround (#2) */
		if ((langid_fix != -1) && (!getval("noscanlangid"))) {
			/* Future improvement:
			 *   Asking for the zero'th index is special - it returns
			 *       a string descriptor that contains all the language
			 *       IDs supported by the device.
			 *   Typically there aren't many - often only one.
			 *   The language IDs are 16 bit numbers, and they start at
			 *       the third byte in the descriptor.
			 *   See USB 2.0 specification, section 9.6.7, for more
			 *       information on this.
			 * This should allow automatic application of the workaround */
			ret = usb_get_string(udev, 0, 0,
				(usb_ctrl_charbuf)tbuf, sizeof(tbuf));
			if (ret >= 4) {
				langid = ((uint8_t)tbuf[2]) | (((uint8_t)tbuf[3]) << 8);
				upsdebugx(1,
					"First supported language ID: 0x%x "
					"(please report to the NUT maintainer!)",
					(unsigned int)langid);
			}
		}

# endif	/* TESTING */

# ifdef QX_SERIAL
	}	/* is_usb */
# endif	/* QX_SERIAL */

#endif	/* QX_USB */

	/* Choose subdriver */
#if defined(QX_SERIAL) && defined(QX_USB)
	upsdebugx(1, "%s: trying to match the handler for %s device", __func__, is_usb ? "USB" : "Serial");
#else
# ifdef QX_SERIAL
	upsdebugx(1, "%s: trying to match the handler for Serial device", __func__);
# endif
# ifdef QX_USB
	upsdebugx(1, "%s: trying to match the handler for USB device", __func__);
# endif
# if !(defined(QX_SERIAL)) && !(defined(QX_USB))
	/* Should not get here... so it is even more interesting to see this */
	upsdebugx(1, "%s: trying to match the handler for a device (weird build of the driver does not discern Serial/USB)", __func__);
# endif
#endif
	if (!subdriver_matcher())
		fatalx(EXIT_FAILURE, "Device not supported!");

	/* Subdriver initups */
	if (subdriver->initups != NULL) {
		upsdebugx(2, "%s calling subdriver-specific initups()...", __func__);
		subdriver->initups();
	} else {
		upsdebugx(2, "%s there is no subdriver-specific initups() to call", __func__);
	}

	upsdebugx(1, "%s finished", __func__);
}

/* Close the ports and the like */
void	upsdrv_cleanup(void)
{
	upsdebugx(1, "%s...", __func__);

#ifndef TESTING

# ifdef QX_SERIAL

#  ifdef QX_USB
	if (!is_usb) {
#  endif	/* QX_USB */

		ser_set_dtr(upsfd, 0);
		ser_close(upsfd, device_path);

#  ifdef QX_USB
	} else {	/* is_usb */
#  endif	/* QX_USB */

# endif	/* QX_SERIAL */

# ifdef QX_USB
		usb->close_dev(udev);
		USBFreeExactMatcher(reopen_matcher);
		USBFreeRegexMatcher(regex_matcher);
		free(usbdevice.Vendor);
		free(usbdevice.Product);
		free(usbdevice.Serial);
		free(usbdevice.Bus);
		free(usbdevice.Device);
#  if (defined WITH_USB_BUSPORT) && (WITH_USB_BUSPORT)
		free(usbdevice.BusPort);
#  endif

#  ifdef QX_SERIAL
	}	/* is_usb */
#  endif	/* QX_SERIAL */

# endif	/* QX_USB */

#endif	/* TESTING */

	upsdebugx(1, "%s finished", __func__);
}


/* == Support functions == */

/* Generic command processing function: send a command and read a reply.
 * Returns < 0 on error, 0 on timeout and the number of bytes read on success. */
/* Consecutive LIBUSB_ERROR_OVERFLOW results on the interrupt-IN endpoint
 * tolerated before escalating from "retry on the next poll" to a USB-level
 * device reset. A one-off oversized frame is transient; a sustained run means
 * the bridge firmware has wedged the endpoint and only re-enumeration clears
 * it (e.g. the 0665:5161 Cypress USB-serial family: Salicru SPS, Ippon,
 * ViewPower, various Voltronic Power). See NUT issue #598. */
#define QX_USB_OVERFLOW_RESET_TRIES	3

/* USB device resets tried in a row when a transport reports that the device's
 * replies stay out of step with the commands (QX_USB_ERROR_DESYNC), before
 * giving up on the device. */
#define QX_USB_DESYNC_RESET_TRIES	3

static ssize_t	qx_command(const char *cmd, size_t cmdlen, char *buf, size_t buflen)
{
#ifndef TESTING
	ssize_t	ret = -1;
# ifdef QX_USB
	/* Persists across calls; only consecutive overflows accumulate (any clean
	 * read zeroes it, see the switch on `ret` below). */
	static int	overflow_tries = 0;
	/* Likewise for resets after QX_USB_ERROR_DESYNC */
	static int	desync_resets = 0;
	int	reconnecting = (udev == NULL);
# endif
#endif

/* NOTE: Could not find in which ifdef-ed codepath, but clang complained
 * about unused parameters here. Reference them just in case...
 */
	NUT_UNUSED_VARIABLE(cmd);
	NUT_UNUSED_VARIABLE(buf);
	NUT_UNUSED_VARIABLE(buflen);

#ifndef TESTING

# ifdef QX_USB

#  ifdef QX_SERIAL
	/* Communication: USB */
	if (is_usb) {
#  endif	/* QX_SERIAL (&& QX_USB)*/

		if (reconnecting) {
			reconnect_trying(RECONNECT_TRYING);

			ret = usb->open_dev(&udev, &usbdevice, reopen_matcher, NULL);

			if (ret < 1) {
				return ret;
			}

			if (subdriver_command == &richcomm_svc_command) {
				richcomm_svc_baud_initialized = FALSE;
				richcomm_svc_session_initialized = FALSE;
			}

			reconnect_trying(RECONNECT_UPDATEINFO);
		}

		ret = (*subdriver_command)(cmd, cmdlen, buf, buflen);

		if (ret >= 0) {
			overflow_tries = 0;	/* clean read: forget any overflow streak */
			desync_resets = 0;
			if (reconnecting) {
				reconnect_trying(RECONNECT_SUCCESS);
			}
			return ret;
		}

		switch (ret)
		{
		case LIBUSB_ERROR_BUSY:	/* Device or resource busy */
			fatal_with_errno(EXIT_FAILURE, "Got disconnected by another driver");
#ifndef HAVE___ATTRIBUTE__NORETURN
# if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunreachable-code"
# endif
			exit(EXIT_FAILURE);	/* Should not get here in practice, but compiler is afraid we can fall through */
# if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE)
#  pragma GCC diagnostic pop
# endif
#endif

#	if WITH_LIBUSB_0_1			/* limit to libusb 0.1 implementation */
		case -EPERM:		/* Operation not permitted */
			fatal_with_errno(EXIT_FAILURE, "Permissions problem");
#ifndef HAVE___ATTRIBUTE__NORETURN
# if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunreachable-code"
# endif
			exit(EXIT_FAILURE);	/* Should not get here in practice, but compiler is afraid we can fall through */
# if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE)
#  pragma GCC diagnostic pop
# endif
#endif
#	endif	/* WITH_LIBUSB_0_1 */

		case LIBUSB_ERROR_PIPE:	/* Broken pipe */
			if (usb_clear_halt(udev, 0x81) == 0) {
				upsdebugx(1, "Stall condition cleared");
				break;
			}
#if (defined ETIME) && ETIME && WITH_LIBUSB_0_1		/* limit to libusb 0.1 implementation */
			goto fallthrough_case_ETIME;
		case -ETIME:		/* Timer expired */
		fallthrough_case_ETIME:
#endif	/* ETIME && WITH_LIBUSB_0_1 */
		fallthrough_case_reset:
			if (usb_reset(udev) == 0) {
				upsdebugx(1, "Device reset handled");
			}
			goto fallthrough_case_reconnect;
		case LIBUSB_ERROR_NO_DEVICE:	/* No such device */
		case LIBUSB_ERROR_ACCESS:	/* Permission denied */
		case LIBUSB_ERROR_IO:		/* I/O error */
#if WITH_LIBUSB_0_1			/* limit to libusb 0.1 implementation */
		case -ENXIO:		/* No such device or address */
#endif	/* WITH_LIBUSB_0_1 */
		case LIBUSB_ERROR_NOT_FOUND:	/* No such file or directory */
		fallthrough_case_reconnect:
			/* Uh oh, got to reconnect! */
			/* Not accounting just yet with reconnect_trying(RECONNECT_TRYING),
			 * to avoid off-by-one counter errors */
			dstate_setinfo("driver.state", "reconnect.trying");
			usb->close_dev(udev);
			udev = NULL;
			break;

		case LIBUSB_ERROR_OVERFLOW:	/* Value too large for defined data type:
						 * an oversized interrupt-IN frame. A one-off is
						 * transient (retry on the next poll); a sustained
						 * run means the bridge firmware has wedged the
						 * endpoint and only a USB-level reset recovers it.
						 * See NUT issue #598. */
			if (++overflow_tries < QX_USB_OVERFLOW_RESET_TRIES) {
				upsdebugx(2, "Got OVERFLOW on EP 0x81 (%d/%d), retrying on next poll",
					overflow_tries, QX_USB_OVERFLOW_RESET_TRIES);
				break;
			}
			upsdebugx(1, "OVERFLOW on EP 0x81 persisted for %d polls; resetting device",
				overflow_tries);
			overflow_tries = 0;
			if (usb_reset(udev) == 0) {
				upsdebugx(1, "Device reset handled");
			}
			goto fallthrough_case_reconnect;

		case QX_USB_ERROR_DESYNC:	/* Replies stay out of step with commands */
			if (++desync_resets > QX_USB_DESYNC_RESET_TRIES) {
				fatalx(EXIT_FAILURE,
					"Replies from the UPS stayed out of step with commands after %d USB device resets in a row",
					QX_USB_DESYNC_RESET_TRIES);
			}
			upslogx(LOG_WARNING,
				"Replies from the UPS are out of step with commands, resetting the USB device (%d/%d)",
				desync_resets, QX_USB_DESYNC_RESET_TRIES);
			goto fallthrough_case_reset;

		case LIBUSB_ERROR_TIMEOUT:	/* Connection timed out */
#if EPROTO && WITH_LIBUSB_0_1		/* limit to libusb 0.1 implementation */
		case -EPROTO:		/* Protocol error */
#endif
		default:
			break;
		}

		/* Unless the device was just closed for another reconnection */
		if (reconnecting && udev != NULL) {
			/* Success after updateinfo in the bulk of this method body */
			upsdebugx(1, "%s: libusb returned %" PRIiSIZE
				" which was not classified as a known error, assuming reconnection succeeded",
				__func__, ret);
			reconnect_trying(RECONNECT_SUCCESS);
		}

#  ifdef QX_SERIAL
	/* Communication: serial */
	} else {	/* !is_usb */
#  endif	/* QX_SERIAL (&& QX_USB) */

# endif	/* QX_USB (&& TESTING) */

# ifdef QX_SERIAL

		ser_flush_io(upsfd);

		ret = ser_send_buf(upsfd, cmd, cmdlen);

		if (ret <= 0) {
			/* TOTHINK: Is any special reconnect logic/tracking needed? */
			upsdebugx(3, "send: %s (%" PRIiSIZE ")",
				ret ? strerror(errno) : "timeout", ret);
			return ret;
		}

		upsdebugx(3, "send: '%.*s'",
			(int)strcspn(cmd, "\r"), cmd);

		ret = ser_get_buf(upsfd, buf, buflen, SER_WAIT_SEC, 0);

		if (ret <= 0) {
			upsdebugx(3, "read: %s (%" PRIiSIZE ")",
				ret ? strerror(errno) : "timeout", ret);
			return ret;
		}

		upsdebug_hex(5, "read", buf, (size_t)ret);
		upsdebugx(3, "read: '%.*s'", (int)strcspn(buf, "\r"), buf);

#  ifdef QX_USB
	}	/* !is_usb */
#  endif	/* QX_USB (&& QX_SERIAL) */

# endif	/* QX_SERIAL (&& TESTING) */

	return ret;

#else	/* TESTING */

	testing_t	*testing = subdriver->testing;
	int		i;

	memset(buf, 0, buflen);

	upsdebugx(3, "send: '%.*s'", (int)strcspn(cmd, "\r"), cmd);

	for (i = 0; cmd && testing[i].cmd; i++) {

		if (strcasecmp(cmd, testing[i].cmd)) {
			continue;
		}

		upsdebugx(3, "read: '%.*s'",
			(int)strcspn(testing[i].answer, "\r"),
			testing[i].answer);

		/* If requested to do so and this is the case, try to preserve inner '\0's (treat answer as a sequence of bytes) */
		if (testing[i].answer_len > 0 && strlen(testing[i].answer) < (size_t)testing[i].answer_len) {

			size_t	len;

			len = buflen <= (size_t)testing[i].answer_len ? buflen - 1 : (size_t)testing[i].answer_len;
			len = len <= sizeof(testing[i].answer) ? len : sizeof(testing[i].answer);

			memcpy(buf, testing[i].answer, len);
			upsdebug_hex(4, "read", buf, (int)len);

			return len;

		}

		return snprintf(buf, buflen, "%s", testing[i].answer);

	}

	/* If the driver expects some kind of reply in case of error.. */
	if (subdriver->rejected != NULL) {

		/* ..fulfill its expectations.. */
		upsdebugx(3, "read: '%.*s'",
			(int)strcspn(subdriver->rejected, "\r"),
			subdriver->rejected);
		return snprintf(buf, buflen, "%s", subdriver->rejected);

	/* ..otherwise.. */
	} else {

		/* ..echo back the command */
		upsdebugx(3, "read: '%.*s'", (int)strcspn(cmd, "\r"), cmd);
		return snprintf(buf, buflen, "%s", cmd);

	}

#endif	/* TESTING */
}

/* See header file for details.
 * Interpretation is done in ups_status_set(). */
void	update_status(const char *value)
{
	status_lkp_t	*status_item;
	int		clear = 0;

	upsdebugx(5, "%s: %s", __func__, value);

	if (*value == '!') {
		value++;
		clear = 1;
	}

	for (status_item = status_info; status_item->status_str != NULL ; status_item++) {

		if (strcasecmp(status_item->status_str, value))
			continue;

		if (clear) {
			ups_status &= ~status_item->status_mask;
		} else {
			ups_status |= status_item->status_mask;
		}

		return;
	}

	upsdebugx(5, "%s: Warning! %s not in list of known values",
		__func__, value);
}

/* Choose subdriver */
static int	subdriver_matcher(void)
{
	const char	*protocol = getval("protocol");
	int		i;

#ifdef QX_USB
#ifndef TESTING
	/* The MegaUSB transport must use its dedicated Qx mapping.  Existing
	 * installations often specify protocol=q1; preserve that configuration
	 * when subdriver=ebkpro was explicitly selected.
	 */
	if (getval("subdriver") &&
	    !strcasecmp(getval("subdriver"), "ebkpro") &&
	    (!protocol || !strcasecmp(protocol, "q1"))) {
		protocol = "ebkpro";
		upsdebugx(2, "EBKPRO: selecting dedicated Qx mapping");
	}
#endif
#endif

	upsdebugx(2, "%s...", __func__);

	/* Select the subdriver for this device */
	for (i = 0; subdriver_list[i] != NULL; i++) {

		int	j;

		/* If protocol is set in ups.conf, use it */
		if (protocol) {

			char	subdrv_name[SMALLBUF];

			/* Get rid of subdriver version */
			snprintf(subdrv_name, sizeof(subdrv_name), "%.*s",
				(int)strcspn(subdriver_list[i]->name, " "),
				subdriver_list[i]->name);

			if (strcasecmp(subdrv_name, protocol)) {
				upsdebugx(2, "Skipping protocol %s",
					subdriver_list[i]->name);
				continue;
			}

		}

		/* Give every subdriver some tries */
		for (j = 0; j < MAXTRIES; j++) {

			subdriver = subdriver_list[i];

			upsdebugx(2, "%s: Trying protocol %s...", __func__, subdriver->name);
			if (subdriver->claim()) {
				upsdebugx(1, "%s: Trying protocol %s: claim succeeded", __func__, subdriver->name);
				break;
			}

			upsdebugx(2, "%s: Trying protocol %s: claim failed", __func__, subdriver->name);
			subdriver = NULL;

		}

		if (subdriver != NULL)
			break;

	}

	if (!subdriver) {
		upslogx(LOG_ERR, "Device not supported!");
		upsdebugx(2, "%s finished", __func__);
		return 0;
	}

	upslogx(LOG_INFO, "Using protocol: %s", subdriver->name);

	upsdebugx(2, "%s finished", __func__);

	return 1;
}

/* Set vars boundaries */
static void	qx_set_var(item_t *item)
{
	if (!(item->qxflags & QX_FLAG_NONUT))
		dstate_setflags(item->info_type, item->info_flags);

	/* Set max length for strings, if needed */
	if (item->info_flags & ST_FLAG_STRING && !(item->qxflags & QX_FLAG_NONUT))
		dstate_setaux(item->info_type, strtol(item->info_rw[0].value, NULL, 10));

	/* Set enum list */
	if (item->qxflags & QX_FLAG_ENUM) {

		info_rw_t	*envalue;
		char		buf[LARGEBUF] = "";

		/* Loop on all existing values */
		for (envalue = item->info_rw; envalue != NULL && strlen(envalue->value) > 0; envalue++) {

			if (envalue->preprocess
			&&  envalue->preprocess(envalue->value, sizeof(envalue->value))
			) {
				continue;
			}

			/* This item is not available yet in NUT, so publish these data in the logs */
			if (item->qxflags & QX_FLAG_NONUT) {

				snprintfcat(buf, sizeof(buf), " %s", envalue->value);

			/* This item is available in NUT, add its enum to the variable */
			} else {

				dstate_addenum(item->info_type, "%s", envalue->value);

			}

		}

		if (item->qxflags & QX_FLAG_NONUT)
			upslogx(LOG_INFO, "%s, settable values:%s",
				item->info_type,
				strlen(buf) > 0 ? buf : " none");

	}

	/* Set range */
	if (item->qxflags & QX_FLAG_RANGE) {

		info_rw_t	*rvalue, *from = NULL, *to = NULL;
		int		ok = 0;

		/* Loop on all existing values */
		for (rvalue = item->info_rw; rvalue != NULL && strlen(rvalue->value) > 0; rvalue++) {

			if (rvalue->preprocess
			&&  rvalue->preprocess(rvalue->value, sizeof(rvalue->value))
			) {
				continue;
			}

			if (!from) {
				from = rvalue;
				continue;
			}

			to = rvalue;

			/* This item is not available yet in NUT, so
			 * publish these data in the logs */
			if (item->qxflags & QX_FLAG_NONUT) {

				upslogx(LOG_INFO, "%s, settable range: %s..%s",
					item->info_type, from->value, to->value);
				ok++;

			/* This item is available in NUT, add its range to the variable */
			} else {
				long lFrom = strtol(from->value, NULL, 10),
					lTo = strtol(to->value, NULL, 10);

				if (lFrom > INT_MAX || lTo > INT_MAX) {
					upslogx(LOG_INFO,
						"%s, settable range exceeds INT_MAX: %ld..%ld",
						item->info_type, lFrom, lTo);
				} else {
					dstate_addrange(item->info_type, (int)lFrom, (int)lTo);
				}
			}

			from = NULL;
			to = NULL;

		}

		/* This item is not available yet in NUT and we weren't able to
		 * get its range; let people know it */
		if ((item->qxflags & QX_FLAG_NONUT) && !ok)
			upslogx(LOG_INFO, "%s, settable range: none", item->info_type);

	}
}

/* Remember that the UPS answered command during QX_WALKMODE_INIT. */
static void	qx_init_note_answered(qx_answered_t *answered, const char *command)
{
	size_t	i;

	if (command == NULL)
		return;

	for (i = 0; i < answered->count; i++) {
		if (!strcasecmp(answered->commands[i], command))
			return;
	}

	if (answered->count == answered->size) {
		answered->size = answered->size ? 2 * answered->size : 8;
		answered->commands = (const char **)xrealloc(answered->commands,
			answered->size * sizeof(*answered->commands));
	}

	answered->commands[answered->count++] = command;
}

/* At the end of QX_WALKMODE_INIT, skip from now on the items whose query got
 * no answer, as any other item which failed, unless the UPS answered the same
 * command for another item: then the failure was transient (e.g. a USB
 * timeout), so they keep QX_FLAG_UNANSWERED and are polled again. */
static void	qx_init_skip_unanswered(qx_answered_t *answered)
{
	item_t	*item;
	size_t	i;

	for (item = subdriver->qx2nut; item->info_type != NULL; item++) {

		if (!(item->qxflags & QX_FLAG_UNANSWERED))
			continue;

		for (i = 0; i < answered->count; i++) {
			if (!strcasecmp(answered->commands[i], item->command))
				break;
		}

		if (i < answered->count) {
			upsdebugx(2, "%s: %s got no answer, but the UPS answered its command: will poll it again",
				__func__, item->info_type);
			continue;
		}

		item->qxflags &= ~QX_FLAG_UNANSWERED;
		item->qxflags |= QX_FLAG_SKIP;
	}

	free(answered->commands);
	answered->commands = NULL;
	answered->count = 0;
	answered->size = 0;
}

/* Walk UPS variables and set elements of the qx2nut array. */
static bool_t	qx_ups_walk(walkmode_t mode)
{
	item_t	*item;
	int	retcode, unanswered;
	qx_answered_t	init_answered = { NULL, 0, 0 };

	/* Clear batt.{chrg,runt}.act for guesstimation */
	if (mode == QX_WALKMODE_FULL_UPDATE) {
		batt.runt.act = -1;
		batt.chrg.act = -1;
		battery_voltage_reports_one_pack_considered = 0;
	}

	/* Clear data from previous_item */
	memset(previous_item.command, 0, sizeof(previous_item.command));
	memset(previous_item.answer, 0, sizeof(previous_item.answer));

	/* 3 modes: QX_WALKMODE_INIT, QX_WALKMODE_QUICK_UPDATE
	 *      and QX_WALKMODE_FULL_UPDATE */

	/* Device data walk */
	for (item = subdriver->qx2nut; item->info_type != NULL; item++) {

		/* Skip this item */
		if (item->qxflags & QX_FLAG_SKIP)
			continue;

		upsdebugx(10, "%s: processing: %s", __func__, item->info_type);

		/* Filter data according to mode */
		switch (mode)
		{
		/* Device capabilities enumeration */
		case QX_WALKMODE_INIT:

			/* Special case for handling server side variables */
			if (item->qxflags & QX_FLAG_ABSENT) {

				/* Already set */
				if (dstate_getinfo(item->info_type))
					continue;

				dstate_setinfo(item->info_type, "%s", item->dfl);

				/* Set var flags/range/enum */
				qx_set_var(item);

				continue;
			}

			/* Allow duplicates for these NUT variables */
			if (!strncmp(item->info_type, "ups.alarm", 9)
			||  !strncmp(item->info_type, "ups.status", 10)
			) {
				break;
			}

			/* This one doesn't exist yet */
			if (dstate_getinfo(item->info_type) == NULL)
				break;

			continue;

		case QX_WALKMODE_QUICK_UPDATE:

			/* Quick update only deals with status and alarms! */
			if (!(item->qxflags & QX_FLAG_QUICK_POLL))
				continue;

			break;

		case QX_WALKMODE_FULL_UPDATE:

			/* These don't need polling after initinfo() */
			if (item->qxflags & (QX_FLAG_ABSENT | QX_FLAG_CMD | QX_FLAG_SETVAR))
				continue;

			/* Nor these, once they got an answer */
			if ((item->qxflags & QX_FLAG_STATIC)
			&&  !(item->qxflags & QX_FLAG_UNANSWERED)
			) {
				continue;
			}

			/* These need to be polled after user changes (setvar / instcmd) */
			if ((item->qxflags & QX_FLAG_SEMI_STATIC)
			&&  !(item->qxflags & QX_FLAG_UNANSWERED)
			&&  (data_has_changed == FALSE)
			) {
				continue;
			}

			break;

#include "nut-pragmas-covered-switch-default.h"
	/* All enum cases defined as of the time of coding
	 * have been covered above. Handle later definitions,
	 * memory corruptions and buggy inputs below...
	 */
		default:
			fatalx(EXIT_FAILURE, "%s: unknown update mode!", __func__);
#include "nut-pragmas-covered-switch-default-end.h"

		}

		/* Instant commands */
		if (item->qxflags & QX_FLAG_CMD) {
			dstate_addcmd(item->info_type);
			continue;
		}

		/* Setvars */
		if (item->qxflags & QX_FLAG_SETVAR) {

			if (item->qxflags & QX_FLAG_NONUT) {
				setvar(item->info_type, NULL);
				item->qxflags |= QX_FLAG_SKIP;
			}

			continue;

		}

		/* Check whether the previous item uses the same command
		 * and then use its answer, if available.. */
		if (strlen(previous_item.command) > 0
		&&  strlen(previous_item.answer) > 0
		&&  !strcasecmp(previous_item.command, item->command)
		) {

			snprintf(item->answer, sizeof(item->answer), "%s",
				previous_item.answer);

			/* Process the answer */
			errno = 0;
			retcode = qx_process_answer(item, strlen(item->answer));

		/* ..otherwise: execute command to get answer from the UPS */
		} else {

			retcode = qx_process(item, NULL);

		}

		/* A query which got no answer (e.g. it timed out), or whose answer
		 * the subdriver discarded (e.g. on a CRC error), does not tell
		 * whether the UPS supports it, unlike one which the UPS rejected
		 * or answered unexpectedly */
		unanswered = (retcode && (!strlen(item->answer) || errno == ETIMEDOUT));

		/* Record item as previous_item */
		snprintf(previous_item.command, sizeof(previous_item.command), "%s",
			item->command);
		snprintf(previous_item.answer, sizeof(previous_item.answer), "%s",
			item->answer);

		if (mode == QX_WALKMODE_INIT && !retcode)
			qx_init_note_answered(&init_answered, item->command);

		if (retcode) {

			/* Clear data from the item */
			memset(item->answer, 0, sizeof(item->answer));
			memset(item->value, 0, sizeof(item->value));

			if (item->qxflags & QX_FLAG_QUICK_POLL) {
				free(init_answered.commands);
				return FALSE;
			}

			if (mode == QX_WALKMODE_INIT) {
				/* Skip this item from now on; for a query
				 * with no answer, only decided at the end
				 * of the walk */
				if (unanswered)
					item->qxflags |= QX_FLAG_UNANSWERED;
				else
					item->qxflags |= QX_FLAG_SKIP;
			}

			/* Don't know what happened, try again later... */
			continue;

		}

		/* Process the value we got back (set status bits
		 * and set the value of other parameters) */
		retcode = ups_infoval_set(item);

		/* Clear data from the item */
		memset(item->answer, 0, sizeof(item->answer));
		memset(item->value, 0, sizeof(item->value));

		/* Uh-oh! Some error! */
		if (retcode == -1) {

			if (item->qxflags & QX_FLAG_QUICK_POLL) {
				free(init_answered.commands);
				return FALSE;
			}

			continue;

		}

		/* Set var flags/range/enum (not for ups.{alarm.status},
		 * hence the retcode check), also for an item which gets
		 * its first answer only after QX_WALKMODE_INIT */
		if (retcode
		&&  (mode == QX_WALKMODE_INIT || (item->qxflags & QX_FLAG_UNANSWERED))
		) {
			qx_set_var(item);
		}

		item->qxflags &= ~QX_FLAG_UNANSWERED;

	}

	if (mode == QX_WALKMODE_INIT)
		qx_init_skip_unanswered(&init_answered);

	/* Update battery guesstimation */
	if (mode == QX_WALKMODE_FULL_UPDATE
	&&  (d_equal(batt.runt.act, -1) || d_equal(batt.chrg.act, -1))
	) {

		if (getval("runtimecal")) {
			const char	*val;
			time_t	battery_now;

			time(&battery_now);

			/* OL */
			if (ups_status & STATUS(OL)) {

				batt.runt.est += batt.runt.nom * difftime(battery_now, battery_lastpoll) / batt.chrg.time;
				if (batt.runt.est > batt.runt.nom) {
					batt.runt.est = batt.runt.nom;
				}

			/* OB */
			} else {

				batt.runt.est -= load.eff * difftime(battery_now, battery_lastpoll);
				if (batt.runt.est < 0) {
					batt.runt.est = 0;
				}

			}

			val = dstate_getinfo("battery.voltage");

			if (!val) {
				upsdebugx(2, "%s: unable to get battery.voltage", __func__);
			} else {
				/* For age-corrected estimates below,
				 * see theory and experimental graphs at
				 * https://github.com/networkupstools/nut/pull/1027
				 */

				batt.volt.act = strtod(val, NULL);
				if (!battery_voltage_reports_one_pack_considered) {
					batt.volt.act *= batt.packs;
				}

				if (batt.volt.act > 0 && batt.volt.low > 0 && batt.volt.high > batt.volt.low) {

					double voltage_battery_charge = (batt.volt.act - batt.volt.low) / (batt.volt.high - batt.volt.low);

					if (voltage_battery_charge < 0) {
						voltage_battery_charge = 0;
					}

					if (voltage_battery_charge > 1) {
						voltage_battery_charge = 1;
					}

					/* Correct estimated runtime remaining for old batteries:
					 * this value replacement only happens if the actual
					 * voltage_battery_charge is smaller than expected by
					 * previous (load-based) estimation, thus adapting to a
					 * battery too old and otherwise behaving non-linearly
					 */
					if (voltage_battery_charge < (batt.runt.est / batt.runt.nom)) {
						double estPrev = batt.runt.est;
						batt.runt.est = voltage_battery_charge * batt.runt.nom;
						upsdebugx(3, "%s: updating batt.runt.est from '%g' to '%g'",
							__func__, estPrev, batt.runt.est);
					}

				}
			}

			if (d_equal(batt.chrg.act, -1))
				dstate_setinfo("battery.charge", "%.0f",
					100 * batt.runt.est / batt.runt.nom);

			if (d_equal(batt.runt.act, -1) && !qx_load())
				dstate_setinfo("battery.runtime", "%.0f",
					batt.runt.est / load.eff);

			battery_lastpoll = battery_now;

		} else {

			qx_battery();

		}
	}

	return TRUE;
}

/* Convert the local status information to NUT format and set NUT alarms. */
static void	ups_alarm_set(void)
{
	if (ups_status & STATUS(RB)) {
		alarm_set("Replace battery!");
	}
	if (ups_status & STATUS(FSD)) {
		alarm_set("Shutdown imminent!");
	}
}

/* Convert the local status information to NUT format and set NUT status. */
static void	ups_status_set(void)
{
	if (ups_status & STATUS(OL)) {
		status_set("OL");		/* On line */
	} else {
		status_set("OB");		/* On battery */
	}
	if (ups_status & STATUS(DISCHRG)) {
		status_set("DISCHRG");		/* Discharging */
	}
	if (ups_status & STATUS(CHRG)) {
		status_set("CHRG");		/* Charging */
	}
	if (ups_status & STATUS(LB)) {
		status_set("LB");		/* Low battery */
	}
	if (ups_status & STATUS(OVER)) {
		status_set("OVER");		/* Overload */
	}
	if (ups_status & STATUS(RB)) {
		status_set("RB");		/* Replace battery */
	}
	if (ups_status & STATUS(TRIM)) {
		status_set("TRIM");		/* SmartTrim */
	}
	if (ups_status & STATUS(BOOST)) {
		status_set("BOOST");		/* SmartBoost */
	}
	if (ups_status & STATUS(BYPASS)) {
		status_set("BYPASS");		/* On bypass */
	}
	if (ups_status & STATUS(OFF)) {
		status_set("OFF");		/* UPS is off */
	}
	if (ups_status & STATUS(CALIB)) {
		status_set("CAL");		/* Calibration */
	}
	if (ups_status & STATUS(FSD)) {
		status_set("FSD");		/* Forced shutdown */
	}
}

/* See header file for details. */
item_t	*find_nut_info(const char *varname, const unsigned long flag, const unsigned long noflag)
{
	item_t	*item;

	for (item = subdriver->qx2nut; item->info_type != NULL; item++) {

		if (strcasecmp(item->info_type, varname))
			continue;

		if (flag && ((item->qxflags & flag) != flag))
			continue;

		if (noflag && (item->qxflags & noflag))
			continue;

		return item;
	}

	upsdebugx(2, "%s: info type %s not found", __func__, varname);
	return NULL;
}

/* Process the answer we got back from the UPS
 * Return -1 on errors, 0 on success
 * Can set errno, note that EINVAL means unsupported
 * parameter value here, and ETIMEDOUT can be passed
 * from previous context for short reads, or set
 * unilaterally for zero-length reads!
 */
static int	qx_process_answer(item_t *item, const size_t len)
{
	/* Initial errno inherited from caller, e.g. may be qx_command()
	 * in qx_process(), but may be from other memset() etc. after it
	 */

	/* Query rejected by the UPS */
	if (subdriver->rejected && !strcasecmp(item->answer, subdriver->rejected)) {
		upsdebugx(2, "%s: query rejected by the UPS (%s)",
			__func__, item->info_type);
		errno = EINVAL;
		return -1;
	}

	/* Short reply */
	if (item->answer_len && len < item->answer_len) {
		upsdebug_with_errno(2, "%s: short reply (%s) %" PRIuSIZE "<%" PRIuSIZE,
			__func__, item->info_type, len, item->answer_len);
		if (len == 0 || errno == ETIMEDOUT) {
			errno = ETIMEDOUT;
		} else {
			errno = EINVAL;
		}
		return -1;
	}

	/* Not a systemic error by default */
	errno = 0;

	/* Wrong leading character */
	if (item->leading && item->answer[0] != item->leading) {
		upsdebugx(2,
			"%s: %s - invalid start character [%02x], expected [%02x]",
			__func__, item->info_type, item->answer[0], item->leading);
		return -1;
	}

	/* Check boundaries */
	if (item->to && item->to < item->from) {
		upsdebugx(1,
			"%s: in %s, starting char's position (%d) "
			"follows ending char's one (%d)",
			__func__, item->info_type, item->from, item->to);
		return -1;
	}

	/* Get value */
	if (strlen(item->answer)) {
		snprintf(item->value, sizeof(item->value), "%.*s",
			item->to ? 1 + item->to - item->from : (int)strcspn(item->answer, "\r") - item->from,
			item->answer + item->from);
	} else {
		snprintf(item->value, sizeof(item->value), "%s", "");
	}

	/* Reset the common error level, if some method above raised it */
	errno = 0;
	return 0;
}

/* See header file for details. */
int	qx_process(item_t *item, const char *command)
{
	char	buf[sizeof(item->answer) - 1] = "", *cmd;
	ssize_t	len;
	size_t	cmdlen = command ?
		(strlen(command) >= SMALLBUF ? strlen(command) + 1 : SMALLBUF) :
		(item->command && strlen(item->command) >= SMALLBUF ? strlen(item->command) + 1 : SMALLBUF);
	size_t	cmdsz = (sizeof(char) * cmdlen); /* in bytes, to be pedantic */
	int	cmd_len;

	if ( !(cmd = (char *)xmalloc(cmdsz)) ) {
		upslogx(LOG_ERR, "qx_process() failed to allocate buffer");
		return -1;
	}

	/* Prepare the command to be used */
	memset(cmd, 0, cmdsz);
	cmd_len = snprintf(cmd, cmdsz, "%s", command ? command : item->command);

	/* Whether the sub-driver code sets errno or not, so be it;
	 * note that EINVAL means unsupported parameter value here!
	 */

	/* Preprocess the command */
	if (
		item->preprocess_command != NULL &&
		(cmd_len = item->preprocess_command(item, cmd, cmdsz)) == -1
	) {
		upsdebugx(4, "%s: failed to preprocess command [%s]",
			__func__, item->info_type);
		free (cmd);
		return -1;
	}

	/* Send the command */
	len = qx_command(cmd, cmd_len, buf, sizeof(buf));

	memset(item->answer, 0, sizeof(item->answer));

	if (len < 0 || len > INT_MAX) {
		upsdebugx(4, "%s: failed to preprocess answer [%s]",
			__func__, item->info_type);
		free (cmd);
		return -1;
	}

	memcpy(item->answer, buf, sizeof(buf));

	/* Preprocess the answer */
	if (item->preprocess_answer != NULL) {
		len = item->preprocess_answer(item, (int)len);
		if (len < 0 || len > INT_MAX) {
			upsdebugx(4, "%s: failed to preprocess answer [%s]",
				__func__, item->info_type);
			/* Clear the failed answer, preventing it from
			 * being reused by next items with same command */
			memset(item->answer, 0, sizeof(item->answer));
			free (cmd);
			return -1;
		}
	}

	free (cmd);

	/* Process the answer to get the value */
	return qx_process_answer(item, (size_t)len);
}

/* See header file for details. */
static int	ups_infoval_process(item_t *item, bool_t publish)
{
	char	value[SMALLBUF] = "";

	/* Item need to be preprocessed? */
	if (item->preprocess != NULL){

		/* Process the value returned by the UPS to NUT standards */
		if (item->preprocess(item, value, sizeof(value))) {
			upsdebugx(4, "%s: failed to preprocess value [%s: %s]",
				__func__, item->info_type, item->value);
			return -1;
		}

		/* Deal with status items */
		if (!strncmp(item->info_type, "ups.status", 10)) {
			if (publish && strlen(value) > 0)
				update_status(value);
			return 0;
		}

		/* Deal with alarm items */
		if (!strncmp(item->info_type, "ups.alarm", 9)) {
			if (publish && strlen(value) > 0)
				alarm_set(value);
			return 0;
		}

	} else {

		snprintf(value, sizeof(value), "%s", item->value);

		/* Cover most of the cases: either left/right filled with hashes,
		 * spaces or a mix of both */
		if (item->qxflags & QX_FLAG_TRIM)
			str_trim_m(value, "# ");

		if (strcasecmp(item->dfl, "%s")) {

			if (strspn(value, "0123456789 .") != strlen(value)) {
				upsdebugx(2, "%s: non numerical value [%s: %s]",
					__func__, item->info_type, value);
				return -1;
			}

			snprintf_dynamic(value, sizeof(value), item->dfl, "%f", strtod(value, NULL));
		}

	}

	if (item->qxflags & QX_FLAG_NONUT) {
		/* Hides QX_FLAG_NONUT variables from syslog unless the debug level is raised */
		upsdebugx(2, "%s: %s", item->info_type, value);
		return 1;
	}

	if (!strlen(value)) {
		upsdebugx(1, "%s: non significant value [%s]",
			__func__, item->info_type);
		return -1;
	}

	if (!publish)
		return 1;

	item->qxflags |= QX_FLAG_MAPPING_HANDLED;
	dstate_setinfo(item->info_type, "%s", value);

	/* Fill batt.{chrg,runt}.act for guesstimation */
	if (!strcasecmp(item->info_type, "battery.charge"))
		batt.chrg.act = strtol(value, NULL, 10);
	else if (!strcasecmp(item->info_type, "battery.runtime"))
		batt.runt.act = strtol(value, NULL, 10);

	return 1;
}

/* Validate claim-time values before publishing a complete mandatory set. */
int	ups_infoval_check(item_t *item)
{
	return ups_infoval_process(item, FALSE);
}

/* See header file for details. */
int	ups_infoval_set(item_t *item)
{
	return ups_infoval_process(item, TRUE);
}

/* See header file for details. */
unsigned int	qx_status(void)
{
	return ups_status;
}
