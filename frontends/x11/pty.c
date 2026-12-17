/*
 * Copyright (c) 2026 David Leadbeater
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/types.h>
#include <sys/ioctl.h>

#include <err.h>
#include <fcntl.h>
#include <paths.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <util.h>

#include "extern.h"

/*
 * Start a command, or the user's shell, on a new pseudo-terminal.  The
 * terminal's side of it comes back in *master, set not to block.  in and
 * out are the speeds the terminal sends and receives at.
 */
pid_t
pty_spawn(int *master, char **argv, const char *term, int session, int in,
    int out)
{
	char number[2];
	struct winsize ws;
	struct passwd *pw;
	const char *shell, *name;
	pid_t pid;
	int flags;

	memset(&ws, 0, sizeof(ws));
	ws.ws_row = 24;
	ws.ws_col = 80;
	ws.ws_xpixel = 80 * 10;		/* see pty_size() */
	ws.ws_ypixel = 24 * 16;

	switch (pid = forkpty(master, NULL, NULL, &ws)) {
	case -1:
		err(1, "forkpty");
	case 0:
		pty_speed(STDIN_FILENO, in, out);
		if (setenv("TERM", term, 1) == -1)
			err(1, "setenv");
		/* which of the terminal's sessions it is on */
		number[0] = '0' + session;
		number[1] = '\0';
		if (setenv("VT525_SESSION", number, 1) == -1)
			err(1, "setenv");
		unsetenv("COLUMNS");
		unsetenv("LINES");
		unsetenv("TERMCAP");
		unsetenv("WINDOWID");
		if (argv != NULL && argv[0] != NULL) {
			execvp(argv[0], argv);
			err(1, "%s", argv[0]);
		}
		shell = getenv("SHELL");
		if (shell == NULL || *shell == '\0') {
			pw = getpwuid(getuid());
			if (pw != NULL && pw->pw_shell != NULL &&
			    *pw->pw_shell != '\0')
				shell = pw->pw_shell;
			else
				shell = _PATH_BSHELL;
		}
		if ((name = strrchr(shell, '/')) != NULL)
			name++;
		else
			name = shell;
		execl(shell, name, (char *)NULL);
		err(1, "%s", shell);
	}

	if ((flags = fcntl(*master, F_GETFL)) == -1 ||
	    fcntl(*master, F_SETFL, flags | O_NONBLOCK) == -1)
		err(1, "fcntl");
	return pid;
}

/*
 * Tell a pseudo-terminal the speeds the terminal sends and receives at.
 * Nothing goes at those speeds, but programs ask, to work out how long
 * the terminal needs for what they send it.
 */
void
pty_speed(int master, int in, int out)
{
	static const struct {
		int	rate;
		speed_t	speed;
	} speeds[] = {
		{ 300, B300 }, { 600, B600 }, { 1200, B1200 },
		{ 2400, B2400 }, { 4800, B4800 }, { 9600, B9600 },
		{ 19200, B19200 }, { 38400, B38400 }, { 57600, B57600 },
		{ 76800, B57600 }, { 115200, B115200 }
	};
	struct termios t;
	size_t i;

	if (tcgetattr(master, &t) == -1)
		return;
	for (i = 0; i < sizeof(speeds) / sizeof(speeds[0]); i++) {
		if (speeds[i].rate == in)
			cfsetispeed(&t, speeds[i].speed);
		if (speeds[i].rate == out)
			cfsetospeed(&t, speeds[i].speed);
	}
	(void)tcsetattr(master, TCSANOW, &t);
}

/*
 * Tell a pseudo-terminal the size of the terminal's page, and of a
 * character in the terminal's own pixels.  The program on it is sent
 * SIGWINCH if that is not the size it had.  With no size in pixels some
 * programs ask the terminal for one as xterm would be asked (tmux, with
 * CSI 14 t), which a VT525 takes as setting 24 lines to a page.
 */
void
pty_size(int master, int rows, int columns, int width, int height)
{
	struct winsize ws;

	memset(&ws, 0, sizeof(ws));
	ws.ws_row = rows;
	ws.ws_col = columns;
	ws.ws_xpixel = columns * width;
	ws.ws_ypixel = rows * height;
	(void)ioctl(master, TIOCSWINSZ, &ws);
}
