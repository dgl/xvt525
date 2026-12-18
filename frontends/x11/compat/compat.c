/* Public domain. */

#include <errno.h>
#include <limits.h>
#include <stdint.h>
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

#ifdef COMPAT_REALLOCARRAY
void *
compat_reallocarray(void *p, size_t n, size_t size)
{
	if (size != 0 && n > SIZE_MAX / size) {
		errno = ENOMEM;
		return NULL;
	}
	return realloc(p, n * size);
}
#endif

#ifdef COMPAT_POLL
#include <sys/select.h>
#include <sys/time.h>

#undef poll

/*
 * poll() done with select().  Only POLLIN and POLLOUT are known: a
 * descriptor that has hung up is one that can be read, and one that is
 * not open is an error.
 */
int
compat_poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
	fd_set rfds, wfds;
	struct timeval tv, *tvp = NULL;
	nfds_t i;
	int max = -1, n, ready = 0;

	FD_ZERO(&rfds);
	FD_ZERO(&wfds);
	for (i = 0; i < nfds; i++) {
		fds[i].revents = 0;
		if (fds[i].fd < 0)
			continue;
		if (fds[i].fd >= FD_SETSIZE) {
			errno = EINVAL;
			return -1;
		}
		if (fds[i].events & POLLIN)
			FD_SET(fds[i].fd, &rfds);
		if (fds[i].events & POLLOUT)
			FD_SET(fds[i].fd, &wfds);
		if (fds[i].fd > max)
			max = fds[i].fd;
	}
	if (timeout >= 0) {
		tv.tv_sec = timeout / 1000;
		tv.tv_usec = (timeout % 1000) * 1000;
		tvp = &tv;
	}
	if ((n = select(max + 1, &rfds, &wfds, NULL, tvp)) <= 0)
		return n;
	for (i = 0; i < nfds; i++) {
		if (fds[i].fd < 0)
			continue;
		if (FD_ISSET(fds[i].fd, &rfds))
			fds[i].revents |= POLLIN;
		if (FD_ISSET(fds[i].fd, &wfds))
			fds[i].revents |= POLLOUT;
		if (fds[i].revents != 0)
			ready++;
	}
	return ready;
}
#endif

#endif /* !__OpenBSD__ */
