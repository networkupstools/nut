#ifndef IETF_MIB_H
#define IETF_MIB_H

#include "main.h"
#include "snmp-ups.h"

#define IETF_OID_BATTERY_STATUS	"1.3.6.1.2.1.33.1.2.1.0"	/* UPS-MIB::upsBatteryStatus.0 */

extern info_lkp_t	ietf_battery_info[];

extern mib2nut_info_t	ietf;
extern mib2nut_info_t	tripplite_ietf;

#endif /* IETF_MIB_H */
