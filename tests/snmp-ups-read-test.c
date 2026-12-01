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

enum reply_kind {
	GOOD, NO_OBJECT, NO_INSTANCE, NO_NAME, WRONG_TYPE,
	WRONG_OID, END_OF_VIEW, TIMEOUT, AGENT_ERROR, NEGATIVE
};
static enum reply_kind reply;
static int failed;

int nut_snmp_test_response(struct snmp_pdu *request, struct snmp_pdu **response)
{
	struct variable_list *var;
	static const oid requested[] = { 1, 3, 6, 1, 4, 1, 13742, 6, 1, 0 };
	static const oid other[] = { 1, 3, 6, 1, 4, 1, 13742, 6, 2, 0 };

	var = request->variables;
	if (request->command != SNMP_MSG_GET || !var || var->next_variable
	 || snmp_oid_compare(var->name, var->name_length, requested, SIZEOF_ARRAY(requested))) {
		fprintf(stderr, "Unexpected SNMP request\n");
		failed++;
	}
	if (reply == TIMEOUT) {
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

int main(void)
{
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

	return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
