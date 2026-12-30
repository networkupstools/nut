/*	phoenixtec_modbus.c:
 *	modbus TCP driver for PHOENIXTEC Innova Unity IoT RT series UPSes and
 *	various rebadged brands including CHASE POWER Platinum RT IoT series.
 *
 *	Copyright (C) 2026 Jack Burton <jack@saosce.com.au>
 *
 *	This program is free software: you can redistribute it and/or modify it
 *	under the terms of the GNU General Public License as published by the
 *	Free Software Foundation, either version 2 of the License, or (at your
 *	option) any later version.
 *
 *	This program is distributed in the hope that it will be useful, but
 *	WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 *	General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License along
 *	with this program. If not, see <https://www.gnu.org/licenses/>.
 */

/* NOTE: this driver is for modbus TCP using the built-in ethernet port	only.
 * For use with the built-in USB port, see usbhid-ups(8).
 * For use with the optional SNMP line card, see snmp-ups(8).
 * For use with the built-in RS-232 port, see nutdrv_qx(8).
 * For use with the built-in dry contact ports or optional AS400 line card,
 * see genericups(8).
 *
 * This driver could easily be extended to work with modbus RTU over RS-485
 * (on OSes that support it) using the optional RS-485 line card, but making
 * that work would require an RS-485 line card to test with (and I don't have
 * one here).
 *
 * WARNING: in addition to modbus TCP, the built-in ethernet port on these UPSes
 * also speaks other protocols for integration with the vendors' cloud/app
 * ecosystem.  As such, as soon as you give it an IP address it will attempt to
 * contact remote servers (even if that setting has been disabled from the front
 * panel).  Therefore I would only ever recommend attaching the built-in
 * ethernet port to *isolated* networks, with *no route* to the Internet.
 */

#include "config.h"
#include "main.h"
#include "attribute.h"

#include <errno.h>
#include <limits.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <unistd.h>

#include <modbus.h>

#define DRIVER_NAME	"Phoenixtec Innova Unity IoT RT (Modbus/TCP) UPS driver"
#define DRIVER_VERSION	"0.01"
#define DRIVER_AUTHOR	"Jack Burton <jack@saosce.com.au>"

#define CONFIG_ADDR	0x00e0
#define CONFIG_LEN	0x0d
#define INV		0xffff
#define MEASURE_ADDR	0x0080
#define MEASURE_LEN	0x31
#define SETTING_ADDR	0x00f0
#define SETTING_LEN	0x14
#define STATUS_ADDR	0x0070
#define STATUS_LEN	0x05
#define WARN_ADDR	0x0060
#define WARN_LEN	0x03

#define MAX_IDENT_WORDS	0x40
#define MAX_REG_WORDS	MEASURE_LEN

#define PORT_HOST	0
#define PORT_PORT	1

#define DEFAULT_PORT		"502"
#define DEFAULT_SHUTDOWN_DELAY	20
#define DEFAULT_START_DELAY	30

#define	REG_LSB		0
#define REG_MSB		1
#define REG_16BIT	2

#define SCALE_NONE	0
#define SCALE_DECI	1
#define SCALE_HECTO	2
#define SCALE_TIME	3
#define SCALE_DECIN	4
#define SCALE_YN	5

#define SIDE_N	0	/* NONE */
#define SIDE_I	1	/* INPUT */
#define SIDE_O	2	/* OUTPUT */

/* XXX: this works but is messy; an autoconf macro might be cleaner... */
#if defined WIN32
/* ancient 7th edition Unix API still in use today */
# define SWAB_SRC_T	char *
# define SWAB_DST_T	char *
# define SWAB_LEN_T	int
#elif (defined __SVR4 && !defined _POSIX_SOURCE && !defined _POSIX_C_SOURCE)
/* comforms to SVID (required for OpenIndiana/Solaris unless in POSIX mode) */
# define SWAB_SRC_T	const char *
# define SWAB_DST_T	char *
# define SWAB_LEN_T	ssize_t
#elif (defined sun && !defined __SVR4)
/* SunOS 4: probably none left in the wild, but just to be complete... */
# define SWAB_SRC_T	void *
# define SWAB_DST_T	void *
# define SWAB_LEN_T	size_t
#else
/* conforms to POSIX / XPG4 or later: should be the default everywhere else */
# define SWAB_SRC_T	const void *
# define SWAB_DST_T	void *
# define SWAB_LEN_T	ssize_t
#endif

struct ident_item {
	uint16_t	 addr;
	const char	*name;
	const char	*alias;
	uint8_t		 qty;
};

struct ident_pair {
	const char	*mfr;
	const char	*model;
};

struct flags {
	size_t		 offset;
	int		 byte;	/* REG_* */
	uint16_t	 mask;	/* set to zero if using val instead */
	uint8_t		 val;	/* set to 0xff if using mask instead */
	const char	*status;
	const char	*alarm;
	const char	*dkey;
	const char	*dval;
};

struct meas {
	size_t		 offset;
	int		 scale;
	int		 side;
	const char	*dkey;
	const char	*p1dkey;
	const char	*p3dkey;
};

/*
 * Identifiers frame at 0x0000
 * Using all registers from documentation here; 0x0048 & above are reserved.
 */
static struct ident_item idents[] = {
	{0x0000, "device.mfr",    "ups.mfr",    0x10},
	{0x0010, "device.model",  "ups.model",  0x20},
	{0x0030, "ups.firmware",  NULL,         0x08},
	{0x0038, "device.serial", "ups.serial", 0x08},
};

/*
 * TODO: support more models
 * I have only tested with Chase Power Platinum RT IoT 3K, but it *should* work
 * with the whole Innova Unity IoT RT series from Phoenixtec themselves or any
 * rebadged equivalent like Chase Power's Platinum RT IoT range.
 * I have listed only the 1K through 10K single phase models here (even though
 * all the documented three phase features are included in the driver), simply
 * because I don't know how Phoenixtec's three phase models (10K, 15K and 20K,
 * each available in 3/1 and 3/3 variants) report themselves over modbus (the
 * model idents are not documented, but it seems reasonable to assume that at
 * least the rest of the single phase models will follow the same scheme used
 * for the 3K model).
 */
static struct ident_pair sm[] = {
	{"PHOENIXTEC", "RT 1K"},
	{"PHOENIXTEC", "RT 2K"},
	{"PHOENIXTEC", "RT 3K"},
	{"PHOENIXTEC", "RT 6K"},
	{"PHOENIXTEC", "RT 10K"},
};

/*
 * Warning code area at 0x0060.
 * Using all registers from documentation.
 * Unused bits in registers are all reserved.
 */
static struct flags wflags[] = {
/* 0x0060 */
 {0, REG_16BIT, 0x8000, 0xff, "OB",     NULL,                       NULL, NULL},
 {0, REG_16BIT, 0x4000, 0xff, "LB",     NULL,                       NULL, NULL},
 {0, REG_16BIT, 0x2000, 0xff, NULL,     "SEVERE UPS fault!",        NULL, NULL},
 {0, REG_16BIT, 0x1000, 0xff, "OB",     NULL,                       NULL, NULL},
 {0, REG_16BIT, 0x0800, 0xff, "TEST",   NULL,                       NULL, NULL},
 {0, REG_16BIT, 0x0400, 0xff, "BYPASS", NULL,                       NULL, NULL},
 {0, REG_16BIT, 0x0200, 0xff, NULL,     "Communication lost!",      NULL, NULL},
 {0, REG_16BIT, 0x0100, 0xff, NULL,     "UPS is going to shutdown", NULL, NULL},
 {0, REG_16BIT, 0x0010, 0xff, NULL,     "Temperature too high!",    NULL, NULL},
 {0, REG_16BIT, 0x0008, 0xff, "OVER",   NULL,                       NULL, NULL},
/* 0x0061 */
 {1, REG_16BIT, 0x0400, 0xff, NULL,     "EPO active",               NULL, NULL},
 {1, REG_16BIT, 0x0100, 0xff, NULL,     "Main 1 neutral loss",      NULL, NULL},
 {1, REG_16BIT, 0x0080, 0xff, NULL,     "Main 1 phase error",       NULL, NULL},
 {1, REG_16BIT, 0x0040, 0xff, NULL,     "Site fault",               NULL, NULL},
 {1, REG_16BIT, 0x0020, 0xff, NULL,     "Bypass abnormal",          NULL, NULL},
 {1, REG_16BIT, 0x0010, 0xff, NULL,     "Bypass phase error",       NULL, NULL},
 {1, REG_16BIT, 0x0008, 0xff, NULL,     "Battery open",             NULL, NULL},
 {1, REG_16BIT, 0x0004, 0xff, NULL,     "Battery over charge",      NULL, NULL},
/* 0x0062 */
 {2, REG_16BIT, 0x8000, 0xff, "OVER",   NULL,                       NULL, NULL},
 {2, REG_16BIT, 0x4000, 0xff, NULL,     "Fan lock",                 NULL, NULL},
 {2, REG_16BIT, 0x2000, 0xff, NULL,     "Maintenance cover open",   NULL, NULL},
 {2, REG_16BIT, 0x1000, 0xff, NULL,     "Charger fault",            NULL, NULL},
};

/*
 * Status data area at 0x0070.
 * Using all registers from documentation except for the low byte of
 * 0x0073 (number of bypass phases): cannot see any obvious dstate
 * variable to use for that. 0x0074 high needs special handling (scalar value).
 * The region 0x0075 to 0x007f is reserved.
 */
static struct flags sflags[] = {
/* 0x0070 */
 {0,REG_MSB,0,0,NULL,NULL,"ups.mode","online"},
 {0,REG_MSB,0,1,NULL,NULL,"ups.mode","line-interactive"}, /* "offline" */
 {0,REG_LSB,0,1,NULL,NULL,"experimental.ups.mode.buzzwords","vendor:PHOENIXTEC:power-on"},
 {0,REG_LSB,0,2,NULL,NULL,"experimental.ups.mode.buzzwords","vendor:PHOENIXTEC:stand-by"},
 {0,REG_LSB,0,3,"BYPASS",NULL,NULL,NULL},
 {0,REG_LSB,0,4,"OL",NULL,NULL,NULL},
 {0,REG_LSB,0,5,"OB",NULL,NULL,NULL},
 {0,REG_LSB,0,6,"TEST",NULL,NULL,NULL},
 {0,REG_LSB,0,7,"OB LB",NULL,"experimental.ups.mode.buzzwords","vendor:PHOENIXTEC:reserve"},
 {0,REG_LSB,0,8,"OL",NULL,"experimental.ups.mode.buzzwords","vendor:PHOENIXTEC:converter"},
 {0,REG_LSB,0,9,"OL",NULL,"experimental.ups.mode.buzzwords","vendor:PHOENIXTEC:eco"},
 {0,REG_LSB,0,10,NULL,"shutdown",NULL,NULL},
 {0,REG_LSB,0,11,"OL BOOST",NULL,NULL,NULL},
 {0,REG_LSB,0,12,"OL TRIM",NULL,NULL,NULL},
 {0,REG_LSB,0,13,NULL,NULL,"experimental.ups.mode.buzzwords","vendor:PHOENIXTEC:other"},
/* 0x0071 */
 {1,REG_MSB,0,1,NULL,NULL,"input.phases", "1"},
 {1,REG_MSB,0,3,NULL,NULL,"input.phases", "3"},
 {1,REG_LSB,0,1,NULL,NULL,"output.phases","1"},
 {1,REG_LSB,0,3,NULL,NULL,"output.phases","3"},
/* 0x0072 */
 {2,REG_MSB,0,1,NULL,NULL,"battery.status","reserve"},
 {2,REG_MSB,0,2,NULL,NULL,"battery.status","batteryNormal"},
 {2,REG_MSB,0,3,"LB",NULL,"battery.status","batteryLow"},
 {2,REG_MSB,0,4,"LB",NULL,"battery.status","batteryDepleted"},
 {2,REG_MSB,0,5,"OB",NULL,"battery.status","batteryDischarging"},
 {2,REG_MSB,0,6,NULL,"battery failure","battery.status","batteryFailure"},
 {2,REG_LSB,0,1,NULL,NULL,"ups.test.result","idle"},
 {2,REG_LSB,0,2,NULL,NULL,"ups.test.result","processing"},
 {2,REG_LSB,0,3,NULL,NULL,"ups.test.result","noFailure"},
 {2,REG_LSB,0,4,"LB",NULL,"ups.test.result","failureOrWarning"},
 {2,REG_LSB,0,5,NULL,NULL,"ups.test.result","reserve"},
 {2,REG_LSB,0,6,NULL,NULL,"ups.test.result","testCancel"},
/* 0x0073 high */
 {3,REG_MSB,0,1,NULL,NULL,"input.source","1"},
 {3,REG_MSB,0,2,NULL,NULL,"input.source","2"},
/* 0x0074 low */
 {4,REG_LSB,0,1,NULL,NULL,"battery.charger.status","charging"},
 {4,REG_LSB,0,2,NULL,NULL,"battery.charger.status","floating"},
 {4,REG_LSB,0,3,NULL,NULL,"battery.charger.status","resting"},
 {4,REG_LSB,0,4,NULL,NULL,"battery.charger.status","discharging"},
 /* ignore 5=disable */
};

/*
 * Measurement data area at 0x0080.
 * Using all registers from documentation.
 * 0x0082, 0x0083, 0x0087 through 0x0092, 0x0096 through 0x0098,
 * 0x00a7, 0x00a8, 0x00ac, 0x00ae through 0x00af and
 * 0x00b1 through 0x00cf are reserved.
 */
static struct meas measures[] = {
    /* 0x0080 through 0x0086 */
	{0x00,SCALE_DECI,SIDE_N,"ups.temperature",NULL,NULL},
	{0x01,SCALE_DECI,SIDE_I,NULL,"input.frequency","input.L1.frequency"},
	{0x04,SCALE_DECI,SIDE_I,NULL,"input.voltage","input.L1-N.voltage"},
	{0x05,SCALE_DECI,SIDE_I,NULL,NULL,"input.L2-N.voltage"},
	{0x06,SCALE_DECI,SIDE_I,NULL,NULL,"input.L3-N.voltage"},
    /* 0x0093 through 0x0095 */
	{0x13,SCALE_DECI,SIDE_O,NULL,"output.voltage", "output.L1-N.voltage"},
	{0x14,SCALE_DECI,SIDE_O,NULL,NULL,"output.L2-N.voltage"},
	{0x15,SCALE_DECI,SIDE_O,NULL,NULL,"output.L3-N.voltage"},
    /* 0x0099 through 0x00a6 */
	{0x19,SCALE_DECI,SIDE_O,NULL,"output.current","output.L1.current"},
	{0x1a,SCALE_DECI,SIDE_O,NULL,NULL,"output.L2.current"},
	{0x1b,SCALE_DECI,SIDE_O,NULL,NULL,"output.L3.current"},
	{0x1c,SCALE_HECTO,SIDE_O,NULL,"ups.realpower","ups.L1.realpower"},
	{0x1d,SCALE_HECTO,SIDE_O,NULL,NULL,"ups.L2.realpower"},
	{0x1e,SCALE_HECTO,SIDE_O,NULL,NULL,"ups.L3.realpower"},
	{0x1f,SCALE_HECTO,SIDE_O,NULL,"ups.power","ups.L1.power"},
	{0x20,SCALE_HECTO,SIDE_O,NULL,NULL,"ups.L2.power"},
	{0x21,SCALE_HECTO,SIDE_O,NULL,NULL,"ups.L3.power"},
	{0x22,SCALE_NONE,SIDE_O,NULL,"ups.load","ups.L1.load"},
	{0x23,SCALE_NONE,SIDE_O,NULL,NULL,"ups.L2.load"},
	{0x24,SCALE_NONE,SIDE_O,NULL,NULL,"ups.L3.load"},
	{0x25,SCALE_TIME,SIDE_N,"battery.runtime",NULL,NULL},
    /* 0x00a9 to 0x00ab */
	{0x29,SCALE_NONE,SIDE_N,"battery.charge", NULL,NULL},
	{0x2a,SCALE_DECI,SIDE_N,"battery.voltage",NULL,NULL},
	{0x2b,SCALE_DECIN,SIDE_N,"battery.voltage",NULL,NULL},
    /* 0x00ad */
	{0x2d,SCALE_DECI,SIDE_N,"input.bypass.frequency",NULL,NULL},
    /* 0x00b0 */
	{0x30,SCALE_DECI,SIDE_N,"input.bypass.voltage",NULL,NULL},
};

/*
 * Configuration data area at 0x00e0.
 * Using all registers from documentation.
 * 0x00e0, 0x00e7 through 0x00ea and 0x00ec through 0x00ef are reserved.
 */
static struct meas configs[] = {
    /* 0x00e1 to 0x00e2 */
	{0x01,SCALE_HECTO,SIDE_N,"ups.power.nominal",NULL,NULL},
	/* this always shows 2.0V which is clearly wrong */
	{0x02,SCALE_DECI,SIDE_N,"battery.voltage.nominal",NULL,NULL},
    /* 0x00e4 to 0x00e6 */
	{0x04,SCALE_DECI,SIDE_O,"output.voltage.nominal",NULL,NULL},
	{0x05,SCALE_DECI,SIDE_O,"output.frequency.nominal",NULL,NULL},
	{0x06,SCALE_HECTO,SIDE_O,"ups.realpower.nominal",NULL,NULL},
    /* 0x00eb to 0x00ec */
	/*
	 * XXX: these are output load SEGMENTS, rather than individual outlets,
	 * so not sure whether they really belong here or not.  These units
	 * only support switching whole segments, not individual outlets
	 * within any segment.  Note also that non-switchable (always-on)
	 * segments do not show up in the count.  It is a bit of a moot point
	 * though, since the documentation does not list any commands for
	 * switching segments on or off over modbus.
	 */
	{0x0b,SCALE_YN,SIDE_O,"outlet.switchable",NULL,NULL},
	{0x0c,SCALE_NONE,SIDE_O,"outlet.count",NULL,NULL},
};

upsdrv_info_t upsdrv_info = {
	DRIVER_NAME,
	DRIVER_VERSION,
	DRIVER_AUTHOR,
	DRV_BETA,
	{ NULL }
};

static modbus_t *_mb = NULL;
static int _connected = 0;

static int _reconnect(void);
static int chk_read(uint16_t, uint8_t, uint16_t *, const char *);
static int instcmd(const char *, const char *);
static char *port_get(int);
static int setvar(const char *, const char *);

static int _reconnect(void)
{
	if (_connected)
		modbus_close(_mb);
	_connected = 0;
	if (modbus_connect(_mb)) {
		upslogx(1, "cannot connect to %s: %s",
		    device_path, modbus_strerror(errno));
		return 1;
	}
	_connected++;
	return 0;
}

static int chk_read(uint16_t addr, uint8_t len, uint16_t *reg, const char *what)
{
	int r;

	memset(reg, 0, len << 1);
	if ((r = modbus_read_registers(_mb, addr, len, reg)) == -1) {
		upslogx(LOG_ERR, "%s: modbus_read_registers: %s",
		    what, modbus_strerror(errno));
		return 1;
	} else if (r != len) {
		upslogx(LOG_ERR, "%s: got %d words, expecting %d",
		    what, r, len);
		return 1;
	}
	return 0;
}

static char *port_get(int what)
{
	char *host, *p;

	if (*device_path == '[' && (p = strchr(device_path, ']')) != NULL) {
		/* IPv6 literal */
		host = xstrdup(device_path + 1);
		host[p - device_path - 1] = '\0';
		if (*(p + 1) == ':')
			p++;
		else
			p = NULL;
	} else {
		/* IPv4 literal or hostname */
		host = xstrdup(device_path);
		if ((p = strchr(device_path, ':')) != NULL)
			host[p - device_path] = '\0';
	}
	switch(what) {
	case PORT_HOST:	return host;
	case PORT_PORT: free(host);
			return xstrdup(p ? p + 1 : DEFAULT_PORT);
	default:	free(host);
			errno = EINVAL;
			return NULL;
	}
}

void upsdrv_initinfo(void)
{
	size_t			 i;
	struct ident_item	 p;
	int			 r, range_max;
	const char		*s[2];
	uint16_t		 reg[MAX_IDENT_WORDS];
	uint8_t			 val[MAX_IDENT_WORDS << 1];

	if (!_connected && _reconnect())
		fatalx(EXIT_FAILURE, "cannot connect to UPS %s: %s",
		    device_path, modbus_strerror(errno));

	for (i = 0; i < (sizeof(idents) / sizeof(*idents)); i++) {
		p = idents[i];
		if (chk_read(p.addr, p.qty, reg, __func__))
			fatalx(EXIT_FAILURE, "cannot read %s", p.name);
		swab((SWAB_SRC_T)reg, (SWAB_DST_T)val, (SWAB_LEN_T)(p.qty<<1));
		dstate_setinfo(p.name, "%s", val);
		if (p.alias != NULL)
			dstate_setinfo(p.alias, "%s", val);
	}
	s[0] = dstate_getinfo("ups.mfr");
	s[1] = dstate_getinfo("ups.model");
	for (i = 0, r = 0; i < (sizeof(sm) / sizeof(*sm)); i++) {
		if (!strcmp(s[0], sm[i].mfr) && !strcmp(s[1], sm[i].model)) {
			r++;
			break;
		}
	}
	if (r == 0)
		fatalx(EXIT_FAILURE, "UPS %s %s not supported", s[0], s[1]);

	dstate_setinfo("ups.delay.shutdown", "%d", DEFAULT_SHUTDOWN_DELAY);
	dstate_setinfo("ups.delay.start", "%d", DEFAULT_START_DELAY);

	dstate_setflags("ups.delay.shutdown", ST_FLAG_RW);
	dstate_setflags("ups.delay.start", ST_FLAG_RW);

#if INT_MAX < 0xffffffff
	range_max = INT_MAX;
#else
	range_max = 0xffffffff;
#endif
	dstate_addrange("ups.delay.shutdown", 0, range_max);
	dstate_addrange("ups.delay.start", 0, range_max);

	dstate_addcmd("test.battery.start");
	dstate_addcmd("test.battery.start.deep");
	dstate_addcmd("test.battery.stop");

	upsh.instcmd = instcmd;
	upsh.setvar = setvar;
}

void upsdrv_updateinfo(void)
{
	uint8_t		 b;
	size_t		 i;
	uint8_t		 iphases, ophases;
	struct flags	 p;
	struct meas	 pm;
	int		 r;
	uint16_t	 reg[MAX_REG_WORDS];
	char		*s;

	if (!_connected)
		goto err;
	status_init();
	alarm_init();

	if (chk_read(WARN_ADDR, WARN_LEN, reg, "warning code area"))
		goto err;
	for (i = 0; i < (sizeof(wflags) / sizeof(*wflags)); i++) {
		p = wflags[i];	/* all REG_16BIT with mask not val */
		if (reg[p.offset] & p.mask) {
			if (p.status)
				status_set(p.status);
			if (p.alarm)
				alarm_set(p.alarm);
		}
	}

	if (chk_read(STATUS_ADDR, STATUS_LEN, reg, "status data area"))
		goto err;
	iphases = MODBUS_GET_HIGH_BYTE(reg[1]);
	ophases = MODBUS_GET_LOW_BYTE(reg[1]);
	for (i = 0; i < (sizeof(sflags) / sizeof(*sflags)); i++) {
		p = sflags[i];	/* all 8bit with val not mask */
		if (p.byte == REG_MSB)
			b = MODBUS_GET_HIGH_BYTE(reg[p.offset]);
		else
			b = MODBUS_GET_LOW_BYTE(reg[p.offset]);
		if (b == p.val) {
			if (p.status)
				status_set(p.status);
			if (p.alarm)
				alarm_set(p.alarm);
			if (p.dkey)
				dstate_setinfo(p.dkey, "%s", p.dval);
		}
	}
	alarm_commit();
	/* 0x0074 high; note: does not include batteries in external modules */
	dstate_setinfo("battery.packs", "%d", MODBUS_GET_HIGH_BYTE(reg[4]));

	if (chk_read(MEASURE_ADDR, MEASURE_LEN, reg, "measurement data area"))
		goto err;
	for (i = 0; i < (sizeof(measures) / sizeof(*measures)); i++) {
		pm = measures[i];
		if (reg[pm.offset] == INV)
			continue;
		switch(pm.scale) {
		case SCALE_DECI:  r = asprintf(&s, "%.1f", reg[pm.offset]/10.0);
				  break;
		case SCALE_HECTO: r = asprintf(&s, "%d", reg[pm.offset] * 100);
				  break;
		case SCALE_TIME:  r = asprintf(&s, "%d",
				    reg[pm.offset] * 60 + reg[pm.offset + 1]);
				  break;
		case SCALE_DECIN: if (reg[pm.offset] == 0)
					continue;
				  r = asprintf(&s,"-%.1f",reg[pm.offset]/10.0);
				  break;
		default: /* or SCALE_NONE */
				  r = asprintf(&s, "%d", reg[pm.offset]);
				  break;
		}
		if (r == -1)
			goto err;
		if (pm.dkey)
			dstate_setinfo(pm.dkey, "%s", s);
		if (((iphases == 1 && pm.side == SIDE_I) ||
		    (ophases == 1 && pm.side == SIDE_O)) && pm.p1dkey)
			dstate_setinfo(pm.p1dkey, "%s", s);
		if (((iphases > 1 && pm.side == SIDE_I) ||
		    (ophases > 1 && pm.side == SIDE_O)) && pm.p3dkey)
			dstate_setinfo(pm.p3dkey, "%s", s);
		free(s);
	}

	if (chk_read(CONFIG_ADDR, CONFIG_LEN, reg, "configuration data area"))
		goto err;
	for (i = 0; i < (sizeof(configs) / sizeof(*configs)); i++) {
		pm = configs[i];
		if (reg[pm.offset] == INV)
			continue;
		switch(pm.scale) {
		case SCALE_DECI:  r = asprintf(&s, "%.1f", reg[pm.offset]/10.0);
				  break;
		case SCALE_HECTO: r = asprintf(&s, "%d", reg[pm.offset] * 100);
				  break;
		case SCALE_TIME:  r = asprintf(&s, "%d",
				    reg[pm.offset] * 60 + reg[pm.offset + 1]);
				  break;
		case SCALE_DECIN: if (reg[pm.offset] == 0)
					continue;
				  r = asprintf(&s,"-%.1f",reg[pm.offset]/10.0);
				  break;
		case SCALE_YN:	  r = asprintf(&s, "%s",
				      (reg[pm.offset] ? "Yes" : "No"));
				  break;
		default: /* or SCALE_NONE */
				  r = asprintf(&s, "%d", reg[pm.offset]);
				  break;
		}
		if (r == -1)
			goto err;
		dstate_setinfo(pm.dkey, "%s", s);
		free(s);
	}

	/*
	 * Setting parametrs at 0x00f0 (read/write area).
	 * Using all registers from documentation.
	 * 0x00f1 through 0x00ff are reserved.
	 */
	if (chk_read(SETTING_ADDR, SETTING_LEN, reg, "setting parameters"))
		goto err;

	/* 0x00f0: there is no obvious nut-name for this so just log it */
	switch (*reg) {
	case 0: upslogx(LOG_INFO, "battery test general command=none");
		break;	/* 0 not documented, but validated through testing */
	case 1:	upslogx(LOG_INFO, "battery test general command=standard test");
		break;
	case 2: upslogx(LOG_INFO, "battery test general command=reserve");
		break;
	case 3:	upslogx(LOG_INFO, "battery test general command=abort test");
		break;
	case INV: break;	/* don't report deliberately invalid values */
	default: upslogx(LOG_WARNING,
		    "unknown battery test general command: %d", *reg);
		break;
	}

	/* 0x0100 and 0x0101 (32 bit, big endian) */
	if (reg[0x10] != INV && reg[0x11] != INV)
		dstate_setinfo("ups.delay.shutdown", "%d",
		    (reg[0x10] << 16) | reg[0x11]);
	/* 0x0102 and 0x0103 (32 bit, big endian) */
	if (reg[0x12] != INV && reg[0x13] != INV)
		dstate_setinfo("ups.delay.start", "%d",
		    (reg[0x12] << 16) | reg[0x13]);

	status_commit();
	dstate_dataok();
	return;
err:
	dstate_datastale();
	_reconnect();
}

void upsdrv_shutdown(void)
{
	/* no forced shutdown command documented */
	upslogx(LOG_ERR, "shutdown not supported");
	if (handling_upsdrv_shutdown > 0)
		set_exit_flag(EF_EXIT_FAILURE);
}

static int instcmd(const char *cmdname, const char *extra)
{
	uint16_t	reg;

	upsdebug_INSTCMD_STARTING(cmdname, extra);

	/* 0x00f0 (battery test general command) is the only one documented */
	if (!strcasecmp(cmdname, "test.battery.start"))
		reg = 1;	/* standard test */
	else if (!strcasecmp(cmdname, "test.battery.start.deep"))
		reg = 2;	/* reserve */
	else if (!strcasecmp(cmdname, "test.battery.stop"))
		reg = 3;	/* abort test */
	else {
		upslog_INSTCMD_UNKNOWN(cmdname, extra);
		return STAT_INSTCMD_UNKNOWN;
	}
	if (modbus_write_register(_mb, 0x00f0, reg) == -1) {
		upslog_INSTCMD_FAILED(cmdname, modbus_strerror(errno));
		return STAT_INSTCMD_FAILED;
	}
	return STAT_INSTCMD_HANDLED;
}

static int setvar(const char *varname, const char *val)
{
	int		 addr;
	int		 n;
	uint16_t	 reg[2];

	upsdebug_SET_STARTING(varname, val);
	if (!_connected && _reconnect())
		return STAT_SET_FAILED;

	/*
	 * 0x0100-0x0101 (shutdown delay) and 0x0102-0x0103 (startup delay)
	 * are both 32 bit big endian.  For 0x00f0 see instcmds.  The rest of
	 * the setting parameters (0x00f1 through 0x00ff) are reserved.
	 *
	 * WARNING: writing to these variables seems to have the undocumented
	 * side effect of putting the UPS into BYPASS mode the specified number
	 * of seconds after the command is issued: assumed to be a firmware bug.
	 */
	if (!strcasecmp(varname, "ups.delay.start") ||
	    !strcasecmp(varname, "ups.delay.shutdown")) {
		n = atoi(val);
		addr = strcasecmp(varname, "ups.delay.start") ? 0x0100 : 0x0102;
		reg[0] = (((uint32_t)n) >> 16) & 0xffff;
		reg[1] = ((uint32_t)n) & 0xffff;
		if (modbus_write_registers(_mb, addr, 2, reg) == -1) {
			upslogx(LOG_ERR, "%s: %s=%s: %s",
			    __func__, varname, val, modbus_strerror(errno));
			return STAT_SET_FAILED;
		}
		return STAT_SET_HANDLED;
	}

	upslog_SET_UNKNOWN(varname, val);
	return STAT_SET_UNKNOWN;
}

void upsdrv_help(void)
{
}

void upsdrv_tweak_prognames(void)
{
}

void upsdrv_makevartable(void)
{
}

void upsdrv_initups(void)
{
	char	*host;
	char	*port;

	host = port_get(PORT_HOST);
	port = port_get(PORT_PORT);
	if ((_mb = modbus_new_tcp_pi(host, port)) == NULL)
		fatal_with_errno(EXIT_FAILURE,
		    "cannot create modbus context for %s:%s", host, port);
	if (_reconnect())
		fatalx(EXIT_FAILURE, "cannot connect to %s:%s: %s",
		    host, port, modbus_strerror(errno));
	free(host);
	free(port);
}

void upsdrv_cleanup(void)
{
	if (_connected)
		modbus_close(_mb);
	modbus_free(_mb);
}
