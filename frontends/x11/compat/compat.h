/*
 * What the program uses of OpenBSD that other systems may lack.  Public
 * domain.
 */

#ifndef COMPAT_H
#define COMPAT_H

#ifndef __OpenBSD__

#include <stdlib.h>
#include <unistd.h>

/*
 * macOS: <sys/cdefs.h> defines __dead as nothing, poll() does not do
 * devices, which is what a pseudo-terminal and /dev/tty are, and there is
 * no reallocarray().
 */
#ifdef __APPLE__
#undef __dead
#define COMPAT_POLL
#define COMPAT_REALLOCARRAY
#endif

#ifndef __dead
#define __dead	__attribute__((__noreturn__))
#endif

#define pledge(promises, execpromises)	0

long long	 compat_strtonum(const char *, long long, long long,
		    const char **);
#define strtonum	compat_strtonum

#ifdef COMPAT_REALLOCARRAY
void		*compat_reallocarray(void *, size_t, size_t);
#define reallocarray	compat_reallocarray
#endif

#ifdef COMPAT_POLL
#include <poll.h>
int		 compat_poll(struct pollfd *, nfds_t, int);
#define poll		compat_poll
#endif

#if defined(__GLIBC__)
extern char	*program_invocation_short_name;
#define getprogname()	program_invocation_short_name
/* Stop at the first argument that is not an option, as BSD getopt does. */
#define getopt(argc, argv, opts)	getopt(argc, argv, "+" opts)
#elif !defined(__APPLE__)
#define getprogname()	"vt525"
#endif

#endif /* !__OpenBSD__ */

#endif /* COMPAT_H */
