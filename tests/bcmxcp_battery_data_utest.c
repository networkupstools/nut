/* bcmxcp_battery_data_utest.c - unit tests for BCM/XCP Battery Data parsing
 *
 * Copyright (C) 2026 Network UPS Tools contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include "config.h"

#include "bcmxcp.c"

upsdrv_info_t comm_upsdrv_info = {
	"BCMXCP test transport",
	"0.01",
	NULL,
	0,
	{ NULL }
};

ssize_t command_read_sequence(unsigned char command, unsigned char *data)
{
	NUT_UNUSED_VARIABLE(command);
	NUT_UNUSED_VARIABLE(data);
	return -1;
}

ssize_t command_write_sequence(unsigned char *command, size_t command_length, unsigned char *answer)
{
	NUT_UNUSED_VARIABLE(command);
	NUT_UNUSED_VARIABLE(command_length);
	NUT_UNUSED_VARIABLE(answer);
	return -1;
}

void send_read_command(unsigned char command)
{
	NUT_UNUSED_VARIABLE(command);
}

void send_write_command(unsigned char *command, size_t command_length)
{
	NUT_UNUSED_VARIABLE(command);
	NUT_UNUSED_VARIABLE(command_length);
}

ssize_t get_answer(unsigned char *data, unsigned char command)
{
	NUT_UNUSED_VARIABLE(data);
	NUT_UNUSED_VARIABLE(command);
	return -1;
}

void upsdrv_comm_good(void)
{
}

void upsdrv_reconnect(void)
{
}

/* Powerware 5110i response, ending after the first ABM status byte. */
static const unsigned char response_5110i[] = {
	0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x01, 0x01
};

/* Battery Data Block examples previously documented in bcmxcp.c. */
/* Powerware 5115 RM. No external strings. */
static const unsigned char response_5115rm[] = {
	0x02, 0x00, 0x78, 0x1d, 0x42, 0x00, 0xe0, 0x17,
	0x42, 0x1e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x01, 0x03
};

/* Powerware 9130. One external string. */
static const unsigned char response_9130[] = {
	0x03, 0x0a, 0xd7, 0x25, 0x42, 0x0a, 0xd7, 0x25,
	0x42, 0x00, 0x9a, 0x19, 0x6d, 0x43, 0xcd, 0xcc,
	0x4c, 0x3e, 0x01, 0x00, 0x01, 0x03
};

static int check_value(const char *name, const char *expected, const char *scenario)
{
	const char *actual = dstate_getinfo(name);

	if (actual == expected || (actual && expected && !strcmp(actual, expected))) {
		return 0;
	}

	fprintf(stderr, "FAIL: %s (%s): expected %s, got %s\n", scenario, name,
		expected ? expected : "(absent)", actual ? actual : "(absent)");
	return 1;
}

int main(void)
{
	static const struct {
		ssize_t len;
		unsigned char strings, count, status;
		const char *scenario;
	} invalid_cases[] = {
		{ 0, 0, 1, 1, "empty response" },
		{ 1, 0, 1, 1, "test status alone" },
		{ 18, 0, 1, 1, "missing string count" },
		{ 19, 0, 1, 1, "missing ABM count" },
		{ 20, 1, 1, 1, "missing ABM count after a string" },
		{ 21, 0, 0, 1, "no ABM entries" },
		{ 20, 0, 1, 1, "missing first ABM entry" },
		{ 21, 0, 2, 1, "incomplete ABM list" },
		{ 21, 0, 1, 0, "zero ABM status" },
		{ 21, 0, 1, 5, "unknown ABM status" },
		{ 21, 0, 1, 6, "unrecognized ABM status" }
	};
	unsigned char response[sizeof(response_5110i)];
	size_t i;
	int failures = 0;

	update_battery_data(response_5110i, (ssize_t)sizeof(response_5110i));
	failures += check_value("battery.charger.status", "charging", "5110i capture");
	failures += check_value("ups.test.result", "Done and passed", "5110i capture");

	update_battery_data(response_5110i, -1);
	failures += check_value("battery.charger.status", NULL, "failed read");
	failures += check_value("ups.test.result", "Done and passed", "failed read");

	update_battery_data(response_5110i, (ssize_t)sizeof(response_5110i));
	failures += check_value("battery.charger.status", "charging", "recovery after failed read");

	/* Start with the 5110i response and vary its length and ABM fields. */
	memcpy(response, response_5110i, sizeof(response));

	for (i = 0; i < SIZEOF_ARRAY(invalid_cases); i++) {
		response[18] = invalid_cases[i].strings;
		response[19] = invalid_cases[i].count;
		response[20] = invalid_cases[i].status;
		dstate_setinfo("battery.charger.status", "%s", "charging");
		update_battery_data(response, invalid_cases[i].len);
		failures += check_value("battery.charger.status", NULL, invalid_cases[i].scenario);
		failures += check_value("ups.test.result", "Done and passed", invalid_cases[i].scenario);
	}

	update_battery_data(response_5115rm, (ssize_t)sizeof(response_5115rm));
	failures += check_value("battery.charger.status", "floating", "5115 RM with no external strings");

	dstate_delinfo("battery.charger.status");
	update_battery_data(response_9130, (ssize_t)sizeof(response_9130));
	failures += check_value("battery.charger.status", "floating", "9130 with one external string");

	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
