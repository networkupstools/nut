/* str.c - Common string-related functions
 *
 * Copyright (C)
 *   2000 Russell Kroll <rkroll@exploits.org>
 *   2015 Daniele Pezzini <hyouko@gmail.com>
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
 *
 */

#include "config.h"	/* must be first */

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>

#ifdef HAVE_STRING_H
#include <string.h>	/* for strdup() and many others */
#endif

#ifdef HAVE_STRINGS_H
#include <strings.h>	/* for strncasecmp() and strcasecmp() */
#endif

/* get the va_* routines */
#ifdef HAVE_STDARG_H
# include <stdarg.h>
#endif
#ifdef HAVE_SYS_STDARG_H
# include <sys/stdarg.h>
#endif

#include "nut_stdint.h"
#include "str.h"

/* Split a LISTEN address in place. Bare IPv6 must never lose its last group.
 * The caller retains ownership of string; outputs point into that buffer.
 * Only the new inline port syntax is checked here, not address resolution. */
int str_split_listen(char *string, char **address, char **port)
{
	char *colon, *end = NULL, *host = string;
	unsigned int number;

	if (!string || !*string || !address || !port) {
		return 0;
	}
	*address = *port = NULL;
	colon = strchr(string, ':');
	if (*string == '[') {
		end = strchr(string, ']');
		if (!end || !colon || colon > end || !strchr(colon + 1, ':')
		|| strchr(colon + 1, ':') > end
		|| strchr(string + 1, '[') || strchr(end + 1, ']')
		) {
			return 0;
		}
		if (!end[1]) {
			/* Preserve bare brackets for resolvers which already accept them. */
			*address = string;
			return 1;
		}
		if (end[1] != ':') {
			return 0;
		}
		host++;
		colon = end + 1;
	} else if (strchr(string, '[') || strchr(string, ']')) {
		return 0;
	} else if (colon) {
		char *triple = strstr(string, ":::");
		if (triple) {
			/* Only an address ending in its sole :: can use this shortcut. */
			if (strstr(string, "::") != triple) {
				return 0;
			}
			colon = triple + 2;
		} else if (strchr(colon + 1, ':')) {
			colon = NULL;
		}
	}

	if (colon) {
		char *p = colon + 1;
		if (colon == host || !*p || strspn(p, "0123456789") != strlen(p)
		|| !str_to_uint_strict(p, &number, 10) || number > 65535
		) {
			return 0;
		}
		if (!end) {
			end = colon;
		}
		*end = '\0';
		*port = p;
	}
	*address = host;
	return 1;
}

char	*str_trim(char *string, const char character)
{
	return str_rtrim(str_ltrim(string, character), character);
}

char	*str_trim_m(char *string, const char *characters)
{
	return str_rtrim_m(str_ltrim_m(string, characters), characters);
}

char	*str_ltrim(char *string, const char character)
{
	char	characters[2] = { character, '\0' };

	return str_ltrim_m(string, characters);
}

char	*str_ltrim_m(char *string, const char *characters)
{
	if (
		string == NULL ||
		*string == '\0' ||
		characters == NULL ||
		*characters == '\0'
	)
		return string;

	while (
		*string != '\0' &&
		strchr(characters, *string) != NULL
	)
		memmove(string, string + 1, strlen(string));

	return string;
}

char	*str_rtrim(char *string, const char character)
{
	char	characters[2] = { character, '\0' };

	return str_rtrim_m(string, characters);
}

char	*str_rtrim_m(char *string, const char *characters)
{
	char	*ptr;

	if (
		string == NULL ||
		*string == '\0' ||
		characters == NULL ||
		*characters == '\0'
	)
		return string;

	ptr = &string[strlen(string) - 1];

	while (
		ptr >= string &&
		strchr(characters, *ptr) != NULL
	)
		*ptr-- = '\0';

	return string;
}

char	*str_trim_space(char *string)
{
	return str_rtrim_space(str_ltrim_space(string));
}

char	*str_ltrim_space(char *string)
{
	if (
		string == NULL ||
		*string == '\0'
	)
		return string;

	while (
		*string != '\0' &&
		isspace((size_t)*string)
	)
		memmove(string, string + 1, strlen(string));

	return string;
}

char	*str_rtrim_space(char *string)
{
	char	*ptr;

	if (
		string == NULL ||
		*string == '\0'
	)
		return string;

	ptr = &string[strlen(string) - 1];

	while (
		ptr >= string &&
		isspace((size_t)*ptr)
	)
		*ptr-- = '\0';

	return string;
}

int	str_is_short(const char *string, const int base)
{
	short	number;

	return str_to_short(string, &number, base);
}

int	str_is_short_strict(const char *string, const int base)
{
	short	number;

	return str_to_short_strict(string, &number, base);
}

int	str_is_ushort(const char *string, const int base)
{
	unsigned short	number;

	return str_to_ushort(string, &number, base);
}

int	str_is_ushort_strict(const char *string, const int base)
{
	unsigned short	number;

	return str_to_ushort_strict(string, &number, base);
}

int	str_is_int(const char *string, const int base)
{
	int	number;

	return str_to_int(string, &number, base);
}

int	str_is_int_strict(const char *string, const int base)
{
	int	number;

	return str_to_int_strict(string, &number, base);
}

int	str_is_uint(const char *string, const int base)
{
	unsigned int	number;

	return str_to_uint(string, &number, base);
}

int	str_is_uint_strict(const char *string, const int base)
{
	unsigned int	number;

	return str_to_uint_strict(string, &number, base);
}

int	str_is_long(const char *string, const int base)
{
	long	number;

	return str_to_long(string, &number, base);
}

int	str_is_long_strict(const char *string, const int base)
{
	long	number;

	return str_to_long_strict(string, &number, base);
}

int	str_is_ulong(const char *string, const int base)
{
	unsigned long	number;

	return str_to_ulong(string, &number, base);
}

int	str_is_ulong_strict(const char *string, const int base)
{
	unsigned long	number;

	return str_to_ulong_strict(string, &number, base);
}

int	str_is_double(const char *string, const int base)
{
	double	number;

	return str_to_double(string, &number, base);
}

int	str_is_double_strict(const char *string, const int base)
{
	double	number;

	return str_to_double_strict(string, &number, base);
}

int	str_to_short(const char *string, short *number, const int base)
{
	long	num;

	*number = 0;

	if (!str_to_long(string, &num, base))
		return 0;

	if (
		num < SHRT_MIN ||
		num > SHRT_MAX
	) {
		errno = ERANGE;
		return 0;
	}

	*number = (short)num;
	return 1;
}

int	str_to_short_strict(const char *string, short *number, const int base)
{
	long	num;

	*number = 0;

	if (!str_to_long_strict(string, &num, base))
		return 0;

	if (
		num < SHRT_MIN ||
		num > SHRT_MAX
	) {
		errno = ERANGE;
		return 0;
	}

	*number = (short)num;
	return 1;
}

int	str_to_ushort(const char *string, unsigned short *number, const int base)
{
	unsigned long	num;

	*number = 0;

	if (!str_to_ulong(string, &num, base))
		return 0;

	if (num > USHRT_MAX) {
		errno = ERANGE;
		return 0;
	}

	*number = (unsigned short)num;
	return 1;
}

int	str_to_ushort_strict(const char *string, unsigned short *number, const int base)
{
	unsigned long	num;

	*number = 0;

	if (!str_to_ulong_strict(string, &num, base))
		return 0;

	if (num > USHRT_MAX) {
		errno = ERANGE;
		return 0;
	}

	*number = (unsigned short)num;
	return 1;
}

int	str_to_int(const char *string, int *number, const int base)
{
	long	num; /* long >= int, make sure we fit well */

	*number = 0;

	if (!str_to_long(string, &num, base))
		return 0;

	if (
		num < INT_MIN ||
		num > INT_MAX
	) {
		errno = ERANGE;
		return 0;
	}

	*number = (int)num;
	return 1;
}

int	str_to_int_strict(const char *string, int *number, const int base)
{
	long	num; /* long >= int, make sure we fit well */

	*number = 0;

	if (!str_to_long_strict(string, &num, base))
		return 0;

	if (
		num < INT_MIN ||
		num > INT_MAX
	) {
		errno = ERANGE;
		return 0;
	}

	*number = (int)num;
	return 1;
}

int	str_to_uint(const char *string, unsigned int *number, const int base)
{
	unsigned long	num; /* long >= int, make sure we fit well */

	*number = 0;

	if (!str_to_ulong(string, &num, base))
		return 0;

	if (num > UINT_MAX) {
		errno = ERANGE;
		return 0;
	}

	*number = (unsigned int)num;
	return 1;
}

int	str_to_uint_strict(const char *string, unsigned int *number, const int base)
{
	unsigned long	num; /* long >= int, make sure we fit well */

	*number = 0;

	if (!str_to_ulong_strict(string, &num, base))
		return 0;

	if (num > UINT_MAX) {
		errno = ERANGE;
		return 0;
	}

	*number = (unsigned int)num;
	return 1;
}

int	str_to_long(const char *string, long *number, const int base)
{
	char	*str;

	*number = 0;

	if (
		string == NULL ||
		*string == '\0'
	) {
		errno = EINVAL;
		return 0;
	}

	str = strdup(string);
	if (str == NULL)
		return 0;

	str_trim_space(str);

	if (!str_to_long_strict(str, number, base)) {
		free(str);
		return 0;
	}

	free(str);
	return 1;
}

int	str_to_long_strict(const char *string, long *number, const int base)
{
	char	*ptr = NULL;

	*number = 0;

	if (
		string == NULL ||
		*string == '\0' ||
		isspace((size_t)*string)
	) {
		errno = EINVAL;
		return 0;
	}

	errno = 0;
	*number = strtol(string, &ptr, base);

	if (
		errno == EINVAL ||
		*ptr != '\0'
	) {
		*number = 0;
		errno = EINVAL;
		return 0;
	}

	if (errno == ERANGE) {
		*number = 0;
		return 0;
	}

	return 1;
}

int	str_to_ulong(const char *string, unsigned long *number, const int base)
{
	char	*str;

	*number = 0;

	if (
		string == NULL ||
		*string == '\0'
	) {
		errno = EINVAL;
		return 0;
	}

	str = strdup(string);
	if (str == NULL)
		return 0;

	str_trim_space(str);

	if (!str_to_ulong_strict(str, number, base)) {
		free(str);
		return 0;
	}

	free(str);
	return 1;
}

int	str_to_ulong_strict(const char *string, unsigned long *number, const int base)
{
	char	*ptr = NULL;

	*number = 0;

	if (
		string == NULL ||
		*string == '\0' ||
		*string == '+' ||
		*string == '-' ||
		isspace((size_t)*string)
	) {
		errno = EINVAL;
		return 0;
	}

	errno = 0;
	*number = strtoul(string, &ptr, base);

	if (
		errno == EINVAL ||
		*ptr != '\0'
	) {
		*number = 0;
		errno = EINVAL;
		return 0;
	}

	if (errno == ERANGE) {
		*number = 0;
		return 0;
	}

	return 1;
}

/* Accumulate in uint64_t so conversion does not depend on the width of long. */
static int str_parse_uint64_strict_internal(const char *string,
	uint64_t *magnitude, int *negative, const int base, const int allow_sign)
{
	const char *ptr, *digits;
	uint64_t limit;
	unsigned int digit;
	int actual_base, overflow;

	*magnitude = 0;
	*negative = 0;

	if (
		string == NULL ||
		*string == '\0' ||
		isspace((unsigned char)*string)
	) {
		errno = EINVAL;
		return 0;
	}

	errno = 0;
	if (base != 0 && (base < 2 || base > 36)) {
		errno = EINVAL;
		return 0;
	}

	ptr = string;
	if (*ptr == '+' || *ptr == '-') {
		if (!allow_sign) {
			errno = EINVAL;
			return 0;
		}
		*negative = (*ptr == '-');
		ptr++;
	}

	if (base == 0) {
		if (ptr[0] == '0' && (ptr[1] == 'x' || ptr[1] == 'X')
		&& ((ptr[2] >= '0' && ptr[2] <= '9')
		|| (ptr[2] >= 'a' && ptr[2] <= 'f')
		|| (ptr[2] >= 'A' && ptr[2] <= 'F'))) {
			actual_base = 16;
			ptr += 2;
		} else if (ptr[0] == '0') {
			actual_base = 8;
		} else {
			actual_base = 10;
		}
	} else {
		actual_base = base;
		if (actual_base == 16 && ptr[0] == '0'
		&& (ptr[1] == 'x' || ptr[1] == 'X')
		&& ((ptr[2] >= '0' && ptr[2] <= '9')
		|| (ptr[2] >= 'a' && ptr[2] <= 'f')
		|| (ptr[2] >= 'A' && ptr[2] <= 'F'))) {
			ptr += 2;
		}
	}
	digits = ptr;

	limit = (uint64_t)-1;
	if (allow_sign) {
		limit >>= 1;
		if (*negative) {
			limit++;
		}
	}

	overflow = 0;
	while (*ptr != '\0') {
		if (*ptr >= '0' && *ptr <= '9') {
			digit = (unsigned int)(*ptr - '0');
		} else if (*ptr >= 'a' && *ptr <= 'z') {
			digit = (unsigned int)(*ptr - 'a') + 10U;
		} else if (*ptr >= 'A' && *ptr <= 'Z') {
			digit = (unsigned int)(*ptr - 'A') + 10U;
		} else {
			break;
		}

		if (digit >= (unsigned int)actual_base) {
			break;
		}

		if (!overflow) {
			if ((uint64_t)digit > limit
			|| *magnitude > (limit - digit) / (unsigned int)actual_base) {
				overflow = 1;
			} else {
				*magnitude = (*magnitude * (unsigned int)actual_base) + digit;
			}
		}
		ptr++;
	}

	if (ptr == digits || *ptr != '\0') {
		errno = EINVAL;
		return 0;
	}

	if (overflow) {
		errno = ERANGE;
		return 0;
	}

	return 1;
}

int	str_to_int64(const char *string, int64_t *number, const int base)
{
	char	*str;

	*number = 0;

	if (
		string == NULL ||
		*string == '\0'
	) {
		errno = EINVAL;
		return 0;
	}

	str = strdup(string);
	if (str == NULL)
		return 0;

	str_trim_space(str);

	if (!str_to_int64_strict(str, number, base)) {
		free(str);
		return 0;
	}

	free(str);
	return 1;
}

int	str_to_int64_strict(const char *string, int64_t *number, const int base)
{
	uint64_t magnitude;
	int negative;

	*number = 0;
	if (!str_parse_uint64_strict_internal(string, &magnitude, &negative, base, 1)) {
		return 0;
	}

	if (negative) {
		if (magnitude != 0) {
			/* Form the minimum value without negating it directly. */
			*number = -((int64_t)(magnitude - 1U)) - 1;
		}
	} else {
		*number = (int64_t)magnitude;
	}

	return 1;
}

int	str_to_uint64(const char *string, uint64_t *number, const int base)
{
	char	*str;

	*number = 0;

	if (
		string == NULL ||
		*string == '\0'
	) {
		errno = EINVAL;
		return 0;
	}

	str = strdup(string);
	if (str == NULL)
		return 0;

	str_trim_space(str);

	if (!str_to_uint64_strict(str, number, base)) {
		free(str);
		return 0;
	}

	free(str);
	return 1;
}

int	str_to_uint64_strict(const char *string, uint64_t *number, const int base)
{
	uint64_t magnitude;
	int negative;

	*number = 0;
	if (!str_parse_uint64_strict_internal(string, &magnitude, &negative, base, 0)) {
		return 0;
	}

	*number = magnitude;
	return 1;
}

int	str_to_double(const char *string, double *number, const int base)
{
	char	*str;

	*number = 0;

	if (
		string == NULL ||
		*string == '\0'
	) {
		errno = EINVAL;
		return 0;
	}

	str = strdup(string);
	if (str == NULL)
		return 0;

	str_trim_space(str);

	if (!str_to_double_strict(str, number, base)) {
		free(str);
		return 0;
	}

	free(str);
	return 1;
}

int	str_to_double_strict(const char *string, double *number, const int base)
{
	char	*ptr = NULL;

	*number = 0;

	if (
		string == NULL ||
		*string == '\0' ||
		isspace((size_t)*string)
	) {
		errno = EINVAL;
		return 0;
	}

	switch (base)
	{
	case  0:
		break;
	case 10:
		if (strlen(string) != strspn(string, "-+.0123456789Ee")) {
			errno = EINVAL;
			return 0;
		}
		break;
	case 16:
		if (strlen(string) != strspn(string, "-+.0123456789ABCDEFabcdefXxPp")) {
			errno = EINVAL;
			return 0;
		}
		break;
	default:
		errno = EINVAL;
		return 0;
	}

	errno = 0;
	*number = strtod(string, &ptr);

	if (
		errno == EINVAL ||
		*ptr != '\0'
	) {
		*number = 0;
		errno = EINVAL;
		return 0;
	}

	if (errno == ERANGE) {
		*number = 0;
		return 0;
	}

	return 1;
}

/* Probably derived from https://stackoverflow.com/a/68816055/4715872
 * or a similar suggestion */
int str_ends_with(const char *s, const char *suff) {
	size_t slen;
	size_t sufflen;

	if (!s) return 0;	/* null string does not end with anything */
	if (!suff) return 1;	/* null suffix tails anything */

	slen = strlen(s);
	sufflen = strlen(suff);

	return (slen >= sufflen) && (!memcmp(s + slen - sufflen, suff, sufflen));
}

/* Based on code by "mmdemirbas" posted "Jul 9 '12 at 11:41" to forum page
 * http://stackoverflow.com/questions/8465006/how-to-concatenate-2-strings-in-c
 * This concatenates the given number of strings into one freshly allocated
 * heap object; NOTE that it is up to the caller to free the object afterwards.
 */
char *	str_concat(size_t count, ...)
{
	va_list ap;
	size_t i, len, null_pos;
	char* merged = NULL;

	/* Find required length to store merged string */
	va_start(ap, count);
	len = 1; /* room for '\0' in the end */
	for(i=0 ; i<count ; i++)
		len += strlen(va_arg(ap, char*));
	va_end(ap);

	/* Allocate memory to concat strings */
	merged = (char*)calloc(len,sizeof(char));
	if (merged == NULL)
		return merged;

	/* Actually concatenate strings */
	va_start(ap, count);
	null_pos = 0;
	for(i=0 ; i<count ; i++)
	{
		/* Lengths were summed above and the buffer is zeroed, so copy
		 * just the characters; memcpy() rather than strcpy() also keeps
		 * OpenBSD ld from warning about the latter in every program */
		char *s = va_arg(ap, char*);
		size_t slen = strlen(s);
		memcpy(merged+null_pos, s, slen);
		null_pos += slen;
	}
	va_end(ap);

	return merged;
}

#ifndef HAVE_STRTOF
# include <errno.h>
# include <stdio.h>
float strtof(const char *nptr, char **endptr)
{
	double d;
	int i;

	if (!nptr || !*nptr) {
		errno = EINVAL;
		return 0;
	}

	/* FIXME: LC_NUMERIC=C for dot floats */
	i = sscanf(nptr, "%f", &d);
	if (i < 1) {
		errno = EINVAL;
		return 0;
	}

	if (endptr) {
		*endptr = (char*)nptr + i;
	}

	return (float)d;
}
#endif	/* HAVE_STRTOF */
