/*
 * What the program uses of OpenBSD that other systems may lack.  Public
 * domain.
 */

#ifndef COMPAT_H
#define COMPAT_H

#ifndef __OpenBSD__

#include <stdlib.h>

#ifndef __dead
#define __dead	__attribute__((__noreturn__))
#endif

#define pledge(promises, execpromises)	0

long long	 compat_strtonum(const char *, long long, long long,
		    const char **);
#define strtonum	compat_strtonum

#ifndef __GLIBC__
#define getprogname()	"vt525"
#else
extern char	*program_invocation_short_name;
#define getprogname()	program_invocation_short_name
#endif

/* Stop at the first argument that is not an option, as BSD getopt does. */
#include <unistd.h>
#define getopt(argc, argv, opts)	getopt(argc, argv, "+" opts)

#endif /* !__OpenBSD__ */

#endif /* COMPAT_H */
