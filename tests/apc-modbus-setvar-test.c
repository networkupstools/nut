/* SPDX-License-Identifier: GPL-2.0-or-later
 * Exercise the production setter with simulated Modbus register I/O.
 * No device is opened by this test.
 */
#include "config.h"
#define modbus_write_registers sim_write_registers
#define modbus_read_registers sim_read_registers
#include "apc_modbus.c"

static int writes, reads, last_addr, last_count, fail_write, failures;
static uint16_t last_value[16];

int sim_write_registers(modbus_t *ctx, int addr, int nb, const uint16_t *src)
{
	NUT_UNUSED_VARIABLE(ctx);
	writes++;
	last_addr = addr;
	last_count = nb;
	memcpy(last_value, src, (size_t)nb * sizeof(*src));
	if (fail_write) {
		errno = EIO;
		return -1;
	}
	return nb;
}

int sim_read_registers(modbus_t *ctx, int addr, int nb, uint16_t *dest)
{
	NUT_UNUSED_VARIABLE(ctx);
	reads++;
	assert(addr == last_addr && nb == last_count);
	memcpy(dest, last_value, (size_t)nb * sizeof(*dest));
	return nb;
}

static void check(int ok, const char *description)
{
	printf("%s: %s\n", ok ? "PASS" : "FAIL", description);
	if (!ok) {
		failures++;
	}
}

int main(void)
{
	apc_modbus_register_t *reg;
	size_t i, j;
	int result;

	device_path = "simulated";
	result = _apc_modbus_setvar("ups.delay.start", "180");
	check(result == STAT_SET_HANDLED && writes == 1 && reads == 1 &&
		last_addr == 1030 && last_count == 1 && last_value[0] == 180,
		"available startup delay is written and read back");
	check(dstate_getinfo("ups.delay.start") &&
		!strcmp(dstate_getinfo("ups.delay.start"), "180"),
		"read-back updates the exported startup delay");

	writes = reads = 0;
	result = _apc_modbus_setvar("battery.date", "2026-11-18");
	check(result == STAT_SET_HANDLED && writes == 1 && reads == 1 &&
		last_addr == 595 && last_count == 1 && last_value[0] == 9818,
		"available battery date uses the real date converter");

	/* Model the flag applied when the driver discovers a missing group. */
	reg = NULL;
	for (i = 0; i < SIZEOF_ARRAY(apc_modbus_register_maps); i++) {
		for (j = 0; apc_modbus_register_maps[i][j].nut_variable_name; j++) {
			if (!strcmp(apc_modbus_register_maps[i][j].nut_variable_name, "ups.delay.start")) {
				reg = &apc_modbus_register_maps[i][j];
			}
		}
	}
	assert(reg != NULL);
	reg->value_flags |= APC_VF_UNAVAILABLE;
	writes = reads = 0;
	result = _apc_modbus_setvar("ups.delay.start", "15");
	check(result == STAT_SET_INVALID && writes == 0 && reads == 0,
		"unavailable writable variable performs no register I/O");
	reg->value_flags = (apc_modbus_value_flags)(reg->value_flags & ~APC_VF_UNAVAILABLE);

	writes = reads = 0;
	result = _apc_modbus_setvar("ups.mfr.date", "2026-11-18");
	check(result == STAT_SET_INVALID && writes == 0 && reads == 0,
		"read-only variable performs no register I/O");
	result = _apc_modbus_setvar("test.unknown", "1");
	check(result == STAT_SET_UNKNOWN && writes == 0 && reads == 0,
		"unknown variable performs no register I/O");

	fail_write = 1;
	result = _apc_modbus_setvar("ups.delay.start", "180");
	check(result == STAT_SET_FAILED && writes == 1 && reads == 0,
		"failed write is reported without read-back");
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
