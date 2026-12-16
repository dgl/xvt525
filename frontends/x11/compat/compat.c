/* Public domain. */

#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#include "compat.h"

#ifndef __OpenBSD__
long long
compat_strtonum(const char *s, long long min, long long max, const char **err)
{
	long long v;
	char *end;

	errno = 0;
	v = strtoll(s, &end, 10);
	*err = NULL;
	if (end == s || *end != '\0')
		*err = "invalid";
	else if ((v == LLONG_MIN && errno == ERANGE) || v < min)
		*err = "too small";
	else if ((v == LLONG_MAX && errno == ERANGE) || v > max)
		*err = "too large";
	return *err != NULL ? 0 : v;
}
#endif
