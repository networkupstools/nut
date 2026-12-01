/* snmp-ups-read-test.c - typed scalar reads and decimal sensor values
 *
 * Copyright (C) 2026 Network UPS Tools contributors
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
 */

#include "config.h"
#include "main.h"
#include "snmp-ups.h"
#include "vertiv-mib.h"

enum reply_kind {
	GOOD, NO_OBJECT, NO_INSTANCE, NO_NAME, WRONG_TYPE,
	WRONG_OID, END_OF_VIEW, TIMEOUT, AGENT_ERROR, NEGATIVE, EMBEDDED_NUL
};
static enum reply_kind reply;
static int failed;

typedef struct {
	const char *object;
	u_char type;
	long number;
	const char *text;
} meter_cell_t;
static const meter_cell_t *next_cell;

/* The Vertiv cases check each request against its point and column. */
static void set_meter_cell(struct variable_list *var)
{
	oid name[MAX_OID_LEN];
	size_t len = SIZEOF_ARRAY(name);
	const meter_cell_t *cell = next_cell;

	if (!cell->object || !snmp_parse_oid(cell->object, name, &len)
	 || snmp_oid_compare(var->name, var->name_length, name, len)) {
		fprintf(stderr, "Unexpected Vertiv meter request\n");
		failed++;
		return;
	}
	next_cell++;
	if (cell->text)
		snmp_set_var_typed_value(var, ASN_OCTET_STR,
			(const u_char *)cell->text, strlen(cell->text));
	else if (cell->type == SNMP_NOSUCHINSTANCE)
		snmp_set_var_typed_value(var, cell->type, NULL, 0);
	else
		snmp_set_var_typed_integer(var, cell->type, cell->number);
}

int nut_snmp_test_response(struct snmp_pdu *request, struct snmp_pdu **response)
{
	struct variable_list *var;
	static const oid requested[] = { 1, 3, 6, 1, 4, 1, 13742, 6, 1, 0 };
	static const oid other[] = { 1, 3, 6, 1, 4, 1, 13742, 6, 2, 0 };

	var = request->variables;
	if (request->command != SNMP_MSG_GET || !var || var->next_variable
	 || (!next_cell && snmp_oid_compare(var->name, var->name_length, requested, SIZEOF_ARRAY(requested)))) {
		fprintf(stderr, "Unexpected SNMP request\n");
		failed++;
	}
	if (!next_cell && reply == TIMEOUT) {
		snmp_free_pdu(request);
		*response = NULL;
		return STAT_TIMEOUT;
	}
	/* Reuse the request's one varbind and transfer ownership to the reader. */
	*response = request;
	request->command = SNMP_MSG_RESPONSE;
	request->version = SNMP_VERSION_2c;
	request->errstat = SNMP_ERR_NOERROR;
	request->errindex = 0;
	if (next_cell) {
		set_meter_cell(var);
		return STAT_SUCCESS;
	}
	switch ((int)reply) {
	case NO_NAME:
		request->version = SNMP_VERSION_1;
		request->errstat = SNMP_ERR_NOSUCHNAME;
		request->errindex = 1;
		break;
	case NO_OBJECT:
		snmp_set_var_typed_value(var, SNMP_NOSUCHOBJECT, NULL, 0);
		break;
	case NO_INSTANCE:
		snmp_set_var_typed_value(var, SNMP_NOSUCHINSTANCE, NULL, 0);
		break;
	case END_OF_VIEW:
		snmp_set_var_typed_value(var, SNMP_ENDOFMIBVIEW, NULL, 0);
		break;
	case EMBEDDED_NUL:
		snmp_set_var_typed_value(var, ASN_OCTET_STR, (const u_char *)"W\0x", 3);
		break;
	case WRONG_TYPE:
		snmp_set_var_typed_value(var, ASN_OCTET_STR, (const u_char *)"3", 1);
		break;
	case WRONG_OID:
		snmp_set_var_objid(var, other, SIZEOF_ARRAY(other));
		break;
	case AGENT_ERROR:
		request->errstat = SNMP_ERR_GENERR;
		break;
	case NEGATIVE:
		snmp_set_var_typed_integer(var, ASN_INTEGER, -1);
		break;
	case GOOD:
		snmp_set_var_typed_integer(var, ASN_GAUGE, 1424);
		break;
	case TIMEOUT:	/* Handled above, without a response. */
	default:
		failed++;
		break;
	}
	return STAT_SUCCESS;
}

/* The shared driver test objects substitute the SET transport. */
bool_t nut_snmp_set(const char *OID, char type, const char *value)
{
	NUT_UNUSED_VARIABLE(OID);
	NUT_UNUSED_VARIABLE(type);
	NUT_UNUSED_VARIABLE(value);
	failed++;
	return FALSE;
}

static void check_read(enum reply_kind scenario, u_char type, snmp_read_result_t expected)
{
	uint32_t value = 123;
	snmp_read_result_t got;

	reply = scenario;
	got = nut_snmp_get_uint32(".1.3.6.1.4.1.13742.6.1.0", type, &value);

	if (got != expected || value != (expected == SNMP_READ_VALUE ? 1424U : 123U)) {
		fprintf(stderr, "Read case %d: result %d, value %" PRIu32 "\n", (int)reply, (int)got, value);
		failed++;
	}
}

static void check_decimal(uint32_t value, uint32_t digits, size_t size, const char *expected)
{
	char buf[32];
	bool_t ok = nut_snmp_format_decimal(buf, size, value, digits);

	if (expected ? (!ok || strcmp(expected, buf)) : ok) {
		fprintf(stderr, "Unexpected decimal for %" PRIu32 " / 10^%" PRIu32 "\n", value, digits);
		failed++;
	}
}

static void check_text(enum reply_kind scenario, size_t size, snmp_read_result_t expected)
{
	char buf[4] = "old";
	snmp_read_result_t got;

	reply = scenario;
	got = nut_snmp_get_text(".1.3.6.1.4.1.13742.6.1.0", buf, size);
	if (got != expected || strcmp(buf, expected == SNMP_READ_VALUE ? "3" : "old")) {
		fprintf(stderr, "Unexpected text read result %d in case %d\n", (int)got, (int)reply);
		failed++;
	}
}

static void check_vertiv(const char *key, const meter_cell_t *cells, const char *expected)
{
	snmp_info_t *info;
	const char *value;

	for (info = vertiv.snmp_info; info->info_type; info++)
		if (!strcmp(info->info_type, key))
			break;
	next_cell = cells;
	if (!info->info_type || !vertiv_get_output_power(info) || next_cell->object) {
		fprintf(stderr, "Incomplete Vertiv read for %s\n", key);
		failed++;
	}
	next_cell = NULL;
	value = dstate_getinfo(key);
	if (expected ? (!value || strcmp(expected, value)) : value != NULL) {
		fprintf(stderr, "%s: got %s, expected %s\n", key, NUT_STRARG(value), NUT_STRARG(expected));
		failed++;
	}
}

int main(void)
{
	static const meter_cell_t watts[] = {
		{ VERTIV_BASEOID ".3.9.30.1.20.1.2.1.4208", ASN_GAUGE, 12345, NULL },
		{ VERTIV_BASEOID ".3.9.30.1.30.1.2.1.4208", ASN_GAUGE, 5, NULL },
		{ VERTIV_BASEOID ".3.9.30.1.60.1.2.1.4208", ASN_INTEGER, 4115, NULL },
		{ NULL, 0, 0, NULL }
	};
	static const meter_cell_t apparent[] = {
		{ VERTIV_BASEOID ".3.9.30.1.20.1.2.1.4209", SNMP_NOSUCHINSTANCE, 0, NULL },
		{ VERTIV_BASEOID ".3.9.20.1.20.1.2.1.4209", ASN_OCTET_STR, 0, "023.0045" },
		{ VERTIV_BASEOID ".3.9.20.1.30.1.2.1.4209", ASN_OCTET_STR, 0, "kVA" },
		{ NULL, 0, 0, NULL }
	};
	static const meter_cell_t wrong_unit[] = {
		{ VERTIV_BASEOID ".3.9.30.1.20.1.2.1.4209", SNMP_NOSUCHINSTANCE, 0, NULL },
		{ VERTIV_BASEOID ".3.9.20.1.20.1.2.1.4209", ASN_OCTET_STR, 0, "23" },
		{ VERTIV_BASEOID ".3.9.20.1.30.1.2.1.4209", ASN_OCTET_STR, 0, "W" },
		{ NULL, 0, 0, NULL }
	};

	/* Numeric OID parsing needs the Net-SNMP MIB internals, but these
	 * tests do not require installed MIBs or an open SNMP session. */
	init_mib_internals();
	check_read(GOOD, ASN_GAUGE, SNMP_READ_VALUE);
	check_read(NO_NAME, ASN_GAUGE, SNMP_READ_MISSING);
	check_read(NO_OBJECT, ASN_INTEGER, SNMP_READ_MISSING);
	check_read(NO_INSTANCE, ASN_INTEGER, SNMP_READ_MISSING);
	check_read(WRONG_TYPE, ASN_GAUGE, SNMP_READ_INVALID);
	check_read(END_OF_VIEW, ASN_GAUGE, SNMP_READ_INVALID);
	check_read(WRONG_OID, ASN_GAUGE, SNMP_READ_ERROR);
	check_read(AGENT_ERROR, ASN_GAUGE, SNMP_READ_ERROR);
	check_read(TIMEOUT, ASN_INTEGER, SNMP_READ_ERROR);
	check_read(NEGATIVE, ASN_INTEGER, SNMP_READ_INVALID);

	check_decimal(1424, 3, 6, "1.424");
	check_decimal(1424, 3, 5, NULL);
	check_decimal(1, 4, 7, "0.0001");
	check_decimal(0, 3, 6, "0.000");
	check_decimal(UINT32_MAX, 0, 11, "4294967295");
	check_decimal(0, UINT32_MAX, 32, NULL);

	check_text(WRONG_TYPE, 2, SNMP_READ_VALUE); /* one-byte OCTET STRING */
	check_text(WRONG_TYPE, 1, SNMP_READ_INVALID);
	check_text(EMBEDDED_NUL, 4, SNMP_READ_INVALID);
	check_text(GOOD, 4, SNMP_READ_INVALID); /* Gauge32 */
	check_text(NO_INSTANCE, 4, SNMP_READ_MISSING);
	check_text(TIMEOUT, 4, SNMP_READ_ERROR);

	check_vertiv("output.realpower", watts, "123.45");
	check_vertiv("output.power", apparent, "23004.5");
	check_vertiv("output.power", wrong_unit, NULL);
	check_vertiv("output.power", apparent, "23004.5");

	return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
