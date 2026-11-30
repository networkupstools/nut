/* Exercise successive snmp-ups alarm polls with scripted Net-SNMP responses.
 * Copyright (C) 2026 Network UPS Tools contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"
#include "main.h"
#include "dstate.h"
#include "snmp-ups.h"
#include "ietf-mib.h"

#define GROUP ".1.3.6.1.4.1.534.1.7"
#define COLUMN GROUP ".2.1.2"
#define BESTGROUP ".1.3.6.1.4.1.2947.1.8"
#define BESTCOLUMN BESTGROUP ".3.1.2"

typedef struct {
	const char *request;
	const char *name;
	const char *value;
} alarm_reply_t;

static const alarm_reply_t *rows;
static size_t remaining;
static long reported_count, final_count;
static int count_requests, end_requests;
static const char *last_name;
static char xups_group[] = GROUP, rfc_group[] = IETF_OID_ALARM_GROUP;
static char best_group[] = BESTGROUP;
static char *alarm_group = xups_group;
static int long_table, long_rows;
static int v1_end, wrong_count, text_description;
static int failures;

static size_t parse(const char *text, oid *dest)
{
	size_t len = MAX_OID_LEN;
	char name[SU_INFOSIZE];
	if (!strncmp(text, GROUP, strlen(GROUP))) {
		snprintf(name, sizeof(name), "%s%s", alarm_group, text + strlen(GROUP));
		text = name;
	}
	if (!snmp_parse_oid(text, dest, &len))
		fatalx(EXIT_FAILURE, "Could not parse test OID %s", text);
	return len;
}

int snmp_ups_test_response(struct snmp_session *session, struct snmp_pdu *request,
	struct snmp_pdu **response)
{
	oid name[MAX_OID_LEN], value[MAX_OID_LEN];
	size_t name_len, value_len;
	int command = request->command;
	int result = STAT_SUCCESS;

	NUT_UNUSED_VARIABLE(session);
	*response = snmp_pdu_create(SNMP_MSG_RESPONSE);
	(*response)->errstat = SNMP_ERR_NOERROR;
	if (command == SNMP_MSG_GET) {
		long count = count_requests++ ? final_count : reported_count;
		name_len = parse(GROUP ".1.0", name);
		if (wrong_count)
			snmp_pdu_add_variable(*response, name, name_len, ASN_OCTET_STR, (const u_char *)"busy", 4);
		else
			snmp_pdu_add_variable(*response, name, name_len, ASN_GAUGE, (const u_char *)&count, sizeof(count));
	} else {
		oid reply_name[MAX_OID_LEN];
		size_t reply_len;
		if (command != SNMP_MSG_GETNEXT)
			fatalx(EXIT_FAILURE, "Expected GETNEXT for alarm description");
		if (long_table) {
			char text[SU_INFOSIZE];
			if (long_rows > 257)
				fatalx(EXIT_FAILURE, "Alarm row limit exceeded");
			snprintf(text, sizeof(text), COLUMN ".%d", long_rows);
			name_len = parse(long_rows ? text : COLUMN, name);
			snprintf(text, sizeof(text), COLUMN ".%d", ++long_rows);
			reply_len = parse(text, reply_name);
			value_len = parse(GROUP ".99", value);
			snmp_pdu_add_variable(*response, reply_name, reply_len, ASN_OBJECT_ID,
				(const u_char *)value, value_len * sizeof(*value));
		} else if (!remaining) {
			if (end_requests++)
				fatalx(EXIT_FAILURE, "Walk continued after end of MIB");
			name_len = parse(last_name, name);
			if (v1_end)
				(*response)->errstat = SNMP_ERR_NOSUCHNAME;
			else
				snmp_pdu_add_variable(*response, name, name_len, SNMP_ENDOFMIBVIEW, NULL, 0);
		} else {
			name_len = parse(rows->request, name);
			if (!rows->name) {
				snmp_free_pdu(*response);
				*response = NULL;
				result = STAT_TIMEOUT;
			} else {
				reply_len = parse(rows->name, reply_name);
				if (rows->value && alarm_group == best_group && rows->value[0] != '.') {
					long code = strtol(rows->value, NULL, 10);
					snmp_pdu_add_variable(*response, reply_name, reply_len, ASN_INTEGER,
						(const u_char *)&code, sizeof(code));
				} else if (rows->value) {
					value_len = parse(rows->value, value);
					snmp_pdu_add_variable(*response, reply_name, reply_len, ASN_OBJECT_ID,
						(const u_char *)value, value_len * sizeof(*value));
				} else if (text_description) {
					snmp_pdu_add_variable(*response, reply_name, reply_len, ASN_OCTET_STR,
						(const u_char *)"On Battery", 10);
				} else {
					long bad = 42;
					snmp_pdu_add_variable(*response, reply_name, reply_len, ASN_INTEGER,
						(const u_char *)&bad, sizeof(bad));
				}
				last_name = rows->name;
			}
			rows++;
			remaining--;
		}
	}

	if (netsnmp_oid_equals(request->variables->name, request->variables->name_length, name, name_len))
		fatalx(EXIT_FAILURE, "Wrong alarm request OID");
	snmp_free_pdu(request);
	return result;
}

static void poll_table(const char *name, long before, long after, const alarm_reply_t *replies, size_t num,
	bool_t expected_result, const char *expected_status, const char *expected_alarm)
{
	static snmp_info_t group = snmp_info_default("ups.alarms", 0, 1.0, GROUP, NULL, 0, NULL);
	const char *status, *alarm;
	bool_t result;

	group.OID = alarm_group;
	rows = replies;
	remaining = num;
	reported_count = before;
	final_count = after;
	count_requests = end_requests = 0;
	last_name = alarm_group == best_group ? BESTCOLUMN : COLUMN;
	alarm_init();
	status_init();
	status_set("OB");
	result = su_ups_get(&group);
	alarm_commit();
	status_commit();
	status = dstate_getinfo("ups.status");
	alarm = dstate_getinfo("ups.alarm");
	if (result != expected_result || remaining || !status || strcmp(status, expected_status)
	 || ((expected_alarm || alarm) && (!expected_alarm || !alarm || strcmp(alarm, expected_alarm)))) {
		fprintf(stderr, "%s: result %d, rows left %" PRIuSIZE ", status '%s', alarm '%s'\n",
			name, result, remaining, NUT_STRARG(status), NUT_STRARG(alarm));
		failures++;
	}
}

int main(void)
{
	static alarms_info_t known[] = {
		{ "1.3.6.1.4.1.534.1.7.4", "LB", NULL },
		{ GROUP ".7", "OVER", "Output overload!" },
		{ NULL, NULL, NULL }
	};
	static alarms_info_t rfc_known[] = {
		{ IETF_OID_ALARM_GROUP ".3.8", "OVER", NULL },
		{ NULL, NULL, NULL }
	};
	static const alarm_table_t known_table = { ".2.1.2", ASN_OBJECT_ID, known };
	static const alarm_table_t rfc_table = { ".2.1.2", ASN_OBJECT_ID, rfc_known };
	static const alarms_info_t best_known[] = {
		{ "3", "LB", NULL }, { "4", "LB", NULL }, { NULL, NULL, NULL }
	};
	static const alarm_table_t best_table = { ".3.1.2", ASN_INTEGER, best_known };
	static const alarm_reply_t near_low[] = {
		{ BESTCOLUMN, BESTCOLUMN ".17", "10" },
		{ BESTCOLUMN ".17", BESTCOLUMN ".59", "3" }
	};
	static const alarm_reply_t stopped[] = {
		{ BESTCOLUMN, BESTCOLUMN ".101", "4" }
	};
	static const alarm_reply_t hung[] = {
		{ BESTCOLUMN, BESTCOLUMN ".17", "10" },
		{ BESTCOLUMN ".17", NULL, NULL }
	};
	static const alarm_reply_t bad_wire_type[] = {
		{ BESTCOLUMN, BESTCOLUMN ".17", BESTGROUP ".4.3" }
	};
	static const alarm_reply_t both[] = {
		{ COLUMN, COLUMN ".17", GROUP ".4" },
		{ COLUMN ".17", COLUMN ".59", GROUP ".7" }
	};
	static const alarm_reply_t outside[] = {
		{ COLUMN, GROUP ".2.1.3.59", GROUP ".4" }
	};
	static const alarm_reply_t partial[] = {
		{ COLUMN, COLUMN ".101", GROUP ".7" },
		{ COLUMN ".101", NULL, NULL }
	};
	static const alarm_reply_t repeated[] = {
		{ COLUMN, COLUMN ".17", GROUP ".99" },
		{ COLUMN ".17", COLUMN ".17", GROUP ".4" }
	};

	static const alarm_reply_t wrong_type[] = {
		{ COLUMN, COLUMN ".17", NULL },
		{ COLUMN ".17", COLUMN ".37", GROUP ".7" }
	};
	static const alarm_reply_t bad_index[] = {
		{ COLUMN, COLUMN ".0", GROUP ".4" }
	};
	static const alarm_reply_t rfc_mixed[] = {
		{ COLUMN, COLUMN ".1", NULL },
		{ COLUMN ".1", COLUMN ".7", ".1.3.6.1.2.1.33.1.6.3.8" }
	};
	static const alarm_reply_t distinct_oid[] = {
		{ COLUMN, COLUMN ".17", GROUP ".4.0" }
	};

	init_mib();
	alarm_table = &known_table;
	poll_table("empty", 0, 0, NULL, 0, TRUE, "OB", NULL);
	poll_table("outside description column", 2, 2, outside, 1, FALSE, "OB", NULL);
	poll_table("sparse simultaneous alarms", 2, 2, both, 2, TRUE, "ALARM OB LB OVER", "Output overload!");
	poll_table("short walk retains known alarms", 2, 2, outside, 1, FALSE, "ALARM OB LB OVER", "Output overload!");
	poll_table("overload cleared", 1, 1, both, 1, TRUE, "OB LB", NULL);
	poll_table("timeout after new overload", 2, 2, partial, 2, FALSE, "ALARM OB LB OVER", "Output overload!");
	poll_table("empty again", 0, 0, NULL, 0, TRUE, "OB", NULL);
	poll_table("repeated row", 2, 2, repeated, 2, FALSE, "OB", NULL);

	poll_table("table grew during poll", 0, 2, both, 2, TRUE, "ALARM OB LB OVER", "Output overload!");
	poll_table("table shrank during poll", 2, 1, both, 1, TRUE, "OB LB", NULL);
	poll_table("wrong type and a confirmed overload", 2, 2, wrong_type, 2, FALSE,
		"ALARM OB LB OVER", "Output overload!");
	wrong_count = 1;
	poll_table("invalid count", 0, 0, NULL, 0, FALSE, "ALARM OB LB OVER", "Output overload!");
	wrong_count = 0;
	poll_table("invalid row index", 1, 1, bad_index, 1, FALSE, "ALARM OB LB OVER", "Output overload!");
	v1_end = 1;
	poll_table("unknown identifier with an extra component", 1, 1, distinct_oid, 1, TRUE, "OB", NULL);
	v1_end = 0;
	long_table = 1;
	poll_table("bounded table", 100000, 100000, NULL, 0, FALSE, "OB", NULL);
	if (long_rows != 257)
		failures++;
	long_table = 0;

	alarm_group = rfc_group;
	alarm_table = &rfc_table;
	text_description = 1;
	poll_table("textual RFC alarm", 1, 1, rfc_mixed, 1, TRUE, "OB", NULL);
	poll_table("text and RFC overload", 2, 2, rfc_mixed, 2, TRUE, "OB OVER", NULL);
	poll_table("text cannot clear overload", 1, 1, rfc_mixed, 1, FALSE, "OB OVER", NULL);
	poll_table("empty clears RFC overload", 0, 0, NULL, 0, TRUE, "OB", NULL);

	alarm_group = best_group;
	alarm_table = &best_table;
	poll_table("BestLink near low battery", 2, 2, near_low, 2, TRUE, "OB LB", NULL);
	poll_table("BestLink timeout retains low battery", 2, 2, hung, 2, FALSE, "OB LB", NULL);
	poll_table("BestLink unrelated alarm clears low battery", 1, 1, near_low, 1, TRUE, "OB", NULL);
	poll_table("BestLink inverter cutoff", 1, 1, stopped, 1, TRUE, "OB LB", NULL);
	poll_table("BestLink rejects OID descriptions", 1, 1, bad_wire_type, 1, FALSE, "OB LB", NULL);
	poll_table("BestLink empty clears low battery", 0, 0, NULL, 0, TRUE, "OB", NULL);

	upsdrv_cleanup();
	dstate_free();
	shutdown_mib();
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
