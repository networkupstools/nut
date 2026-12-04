#ifndef IETF_MIB_H
#define IETF_MIB_H

#include "main.h"
#include "snmp-ups.h"

#define IETF_OID_UPS_MIB	"1.3.6.1.2.1.33.1."
#define IETF_OID_ALARM_GROUP	IETF_OID_UPS_MIB "6"

extern mib2nut_info_t	ietf;
extern mib2nut_info_t	tripplite_ietf;

#endif /* IETF_MIB_H */
