/* failover_utest.c - unit test for the "noprimarytime" grace period
 *                    of the failover driver
 *
 * Copyright (C) 2026 Network UPS Tools contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "config.h"
#include "main.h"
#include "timehead.h"
#include "upsdrvquery.h"

/* The driver under test sees this clock and this connection */
static time_t	test_now = 1000000;
static const char	*test_input = NULL;

static time_t test_time(time_t *t)
{
	if (t)
		*t = test_now;
	return test_now;
}

static udq_pipe_conn_t *test_connect(const char *sockname)
{
	udq_pipe_conn_t	*conn = xcalloc(1, sizeof(*conn));

	NUT_UNUSED_VARIABLE(sockname);
	return conn;
}

static ssize_t test_write(udq_pipe_conn_t *conn, const char *buf)
{
	NUT_UNUSED_VARIABLE(conn);
	return (ssize_t)strlen(buf);
}

static ssize_t test_read_timeout(udq_pipe_conn_t *conn, struct timeval tv)
{
	NUT_UNUSED_VARIABLE(tv);
	return (ssize_t)snprintf(conn->buf, sizeof(conn->buf), "%s", test_input);
}

static void test_close(udq_pipe_conn_t *conn)
{
	NUT_UNUSED_VARIABLE(conn);
}

static ssize_t test_oneshot_sockfn(const char *sockfn, const char *query,
	char *buf, const size_t bufsz, struct timeval *tv)
{
	NUT_UNUSED_VARIABLE(sockfn);
	NUT_UNUSED_VARIABLE(query);
	NUT_UNUSED_VARIABLE(buf);
	NUT_UNUSED_VARIABLE(bufsz);
	NUT_UNUSED_VARIABLE(tv);
	return -1;
}

int	nut_upsdrvquery_debug_level = 0;

#define time(t)	test_time(t)
#define upsdrvquery_connect	test_connect
#define upsdrvquery_write	test_write
#define upsdrvquery_read_timeout	test_read_timeout
#define upsdrvquery_close	test_close
#define upsdrvquery_oneshot_sockfn	test_oneshot_sockfn
#include "failover.c"
#undef time

#define POLL_SECONDS	2

static int	failures = 0;

/* Poll for the given time while the tracked driver reports this status,
 * return how many seconds passed until FSD was set, or -1 if it was not */
static int run_for(const char *status, int seconds)
{
	int	elapsed;
	int	fsd_after = -1;
	static char	line[SMALLBUF];

	snprintf(line, sizeof(line), "SETINFO ups.status \"%s\"\nDUMPDONE\nDATAOK\n", status);
	test_input = line;

	for (elapsed = 0; elapsed < seconds; elapsed += POLL_SECONDS) {
		const char	*val;

		upsdrv_updateinfo();
		val = dstate_getinfo("ups.status");
		if (fsd_after < 0 && val && strstr(val, "FSD"))
			fsd_after = elapsed;
		test_now += POLL_SECONDS;
	}

	return fsd_after;
}

static void check(int condition, const char *message)
{
	printf("%s: %s\n", condition ? "PASS" : "FAIL", message);
	if (!condition)
		failures++;
}

int main(void)
{
	static char	online[] = "OL";
	static char	*have_any[] = { online };
	static char	port[] = "dummy-ups-test";
	int	fsd_after;

	device_path = port;
	upsdrv_initups();

	arg_fsdmode = 2;
	arg_strict_filtering = 1;
	arg_status_filters.have_any = have_any;
	arg_status_filters.have_any_count = 1;

	upsdrv_initinfo();

	check(run_for("OL", 10) < 0, "no FSD while the tracked UPS is on line");
	check(run_for("OB", 6) < 0, "no FSD in a first short period without a primary");
	check(run_for("OL", 60) < 0, "no FSD after the primary is back");
	check(run_for("OB", 6) < 0, "no FSD in a second short period without a primary");
	check(run_for("OL", 60) < 0, "no FSD after the primary is back again");

	fsd_after = run_for("OB", 40);
	check(fsd_after > arg_noprimary_timeout
		&& fsd_after <= arg_noprimary_timeout + 2 * POLL_SECONDS,
		"FSD when 'noprimarytime' is over in a long period without a primary");

	check(run_for("OL", 60) < 0, "no FSD after recovery from the FSD mode");
	check(run_for("OB", 6) < 0, "no FSD in a short period after that recovery");

	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
