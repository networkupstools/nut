/*	vertiv-psi5-mib.h - Driver for Vertiv Liebert PSI5 UPS
 *
 *	Copyright (C)
 *		2026       jawz101 <jawz101@users.noreply.github.com> + Gemini
 *
 *	This program is free software; you can redistribute it and/or modify
 *	it under the terms of the GNU General Public License as published by
 *	the Free Software Foundation; either version 2 of the License, or
 *	(at your option) any later version.
 *
 *	This program is distributed in the hope that it will be useful,
 *	but WITHOUT ANY WARRANTY; without even the implied warranty of
 *	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *	GNU General Public License for more details.
 *
 *	You should have received a copy of the GNU General Public License
 *	along with this program; if not, write to the Free Software
 *	Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
 */

#ifndef VERTIV_PSI5_MIB_H
#define VERTIV_PSI5_MIB_H

#include "main.h"
#include "snmp-ups.h"

#define VERTIV_BASEOID ".1.3.6.1.4.1.476.1.42"
#define VERTIV_VAL_OID VERTIV_BASEOID ".3.9.30.1.20.1.2.1"
#define VERTIV_OUTPUT_WATTS VERTIV_VAL_OID ".4208"
#define VERTIV_OUTPUT_VA VERTIV_VAL_OID ".4209"

extern mib2nut_info_t	vertiv;
bool_t vertiv_get_output_power(snmp_info_t *info);

#endif /* VERTIV_PSI5_MIB_H */
