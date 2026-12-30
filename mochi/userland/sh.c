/*
 * Mochi: a small shell. Commands, | && || ; &, < > >> 2> 2>&1, quotes,
 * $NAME $? $$ $0-$9, * and ?, NAME=value, comments, and the built-ins below. No if, for or functions.
 */
#include "mochi.h"

#define MAXW 512
static int status, nparams;
static char **params;

struct word { char *s; bool op; };
static struct word w[MAXW];
static int nw;

static bool
match(const char *p, const char *s)
{
	for (; *p; p++, s++) {
		if (*p == 1) {                  /* an unquoted * */
			for (;; s++) {
				if (match(p + 1, s)) return true;
				if (!*s) return false;
			}
		}
		if (!*s || (*p != 2 && *p != *s)) return false;
	}
	return !*s;
}

static int by_name(const void *a, const void *b) { return strcmp(((const struct word *)a)->s, ((const struct word *)b)->s); }

/* Adds a word, replacing a pattern in its last component by what matches. */
static void
add_word(char *s)
{
	bool glob = strchr(s, 1) || strchr(s, 2);
	if (glob) {
		char *slash = strrchr(s, '/');
		const char *pat = slash ? slash + 1 : s;
		char dir[1024];
		snprintf(dir, sizeof(dir), "%.*s", slash ? (int)(slash - s + 1) : 0, s);
		int first = nw;
		DIR *d = opendir(dir[0] ? dir : ".");
		struct dirent *e;
		while (d && (e = readdir(d)) && nw < MAXW - 1) {
			if ((e->d_name[0] == '.' && pat[0] != '.') || !match(pat, e->d_name)) continue;
			char *n = malloc(strlen(dir) + strlen(e->d_name) + 1);
			w[nw++] = (struct word){ strcat(strcpy(n, dir), e->d_name), false };
		}
		if (d) closedir(d);
		if (nw > first) {
			sort(w + first, nw - first, sizeof(w[0]), by_name);
			return;
		}
		for (char *c = s; *c; c++) *c = *c == 1 ? '*' : *c == 2 ? '?' : *c;
	}
	if (nw < MAXW - 1) w[nw++] = (struct word){ strdup(s), false };
}

static const char *
expand(const char *p, char **op, char *end)
{
	char name[64], num[16];
	const char *v = NULL;
	int n = 0;
	if (*p == '?') { snprintf(num, sizeof(num), "%d", status); v = num; p++; }
	else if (*p == '$') { snprintf(num, sizeof(num), "%d", getpid()); v = num; p++; }
	else if (*p >= '0' && *p <= '9') { v = *p - '0' < nparams ? params[*p - '0'] : ""; p++; }
	else {
		bool brace = *p == '{';
		p += brace;
		while (((*p | 32) >= 'a' && (*p | 32) <= 'z') || *p == '_' || (n && *p >= '0' && *p <= '9'))
			if (n < 63) name[n++] = *p++;
			else p++;
		if (brace && *p == '}') p++;
		name[n] = 0;
		if (!n) v = "$";
		else v = getenv(name);
	}
	for (; v && *v && *op < end; v++) *(*op)++ = *v;
	return p;
}

/* Reads the words up to the end of one command list item. Expansion happens
 * here, so each item is read only once the one before it has run. */
static const char *
lex(const char *p, char *sep)
{
	static char buf[8192];
	nw = 0;
	strcpy(sep, "");
	for (;;) {
		while (*p == ' ' || *p == '\t') p++;
		if (!*p || *p == '#') return p + strlen(p);
		if (*p == ';' || *p == '&' || (*p == '|' && p[1] == '|')) {
			sep[0] = *p, sep[1] = p[1] == *p && *p != ';' ? *p : 0, sep[2] = 0;
			return p + strlen(sep);
		}
		if (*p == '|' || *p == '<' || *p == '>' || (*p == '2' && p[1] == '>')) {
			char op[5] = { *p++ };
			int n = 1;
			if (op[0] == '2') op[n++] = *p++;
			if (op[n - 1] == '>' && *p == '>') op[n++] = *p++;
			if (op[0] == '2' && n == 2 && p[0] == '&' && p[1] == '1') op[n++] = '&', p += 2;
			if (nw < MAXW - 1) w[nw++] = (struct word){ strdup(op), true };
			continue;
		}
		char *o = buf, *end = buf + sizeof(buf) - 1, q = 0;
		bool quoted = false;
		for (; *p && (q || !strchr(" \t;&|<>", *p)); ) {
			if (q ? *p == q : (*p == '\'' || *p == '"')) { q = q ? 0 : *p; quoted = true; p++; continue; }
			if (*p == '\\' && q != '\'' && p[1]) p++;
			else if (*p == '$' && q != '\'') { p = expand(p + 1, &o, end); continue; }
			else if (!q && (*p == '*' || *p == '?')) { if (o < end) *o++ = *p == '*' ? 1 : 2; p++; continue; }
			if (o < end) *o++ = *p;
			p++;
		}
		*o = 0;
		if (o != buf || quoted) add_word(buf);
	}
}

static bool
has_other_chars(const char *s, const char *e)
{
	for (; s < e; s++)
		if (!(((*s | 32) >= 'a' && (*s | 32) <= 'z') || *s == '_' || (*s >= '0' && *s <= '9'))) return true;
	return false;
}
static bool
is_assignment(const char *s)
{
	const char *e = strchr(s, '=');
	return e && e != s && !(*s >= '0' && *s <= '9') && !has_other_chars(s, e);
}

/* Runs a built-in and returns true, or returns false. */
static bool
builtin(char **a)
{
	char b[1024];
	if (!strcmp(a[0], "cd")) {
		const char *d = a[1] ? a[1] : getenv("HOME");
		status = chdir(d ? d : "/") < 0 ? fail("cd", d) : 0;
	} else if (!strcmp(a[0], "exit")) {
		exit(a[1] ? atoi(a[1]) : status);
	} else if (!strcmp(a[0], "export")) {
		status = 0;
		for (int i = 1; a[i]; i++) {
			char *e = strchr(a[i], '=');
			if (e) *e = 0, setenv(a[i], e + 1);
		}
	} else if (!strcmp(a[0], "pwd")) {
		status = getcwd(b, sizeof(b)) ? printf("%s\n", b), 0 : fail("pwd", ".");
		flush();
	} else if (!strcmp(a[0], "wait")) {
		while (wait4(-1, NULL, 0, 0) > 0) {}
		status = 0;
	} else if (!strcmp(a[0], "help")) {
		printf("built in: cd exit export pwd wait help; programs: ");
		flush();
		char *ls[] = { "ls", "/bin", "/sbin", "/usr/bin", "/usr/sbin", NULL };
		pid_t p = fork();
		if (p == 0) execvp("ls", ls), _exit(127);
		wait4(p, &status, 0, 0);
	} else {
		return false;
	}
	return true;
}

static void
run(int from, int to, int in, int out, bool forked)
{
	char *argv[MAXW];
	int n = 0, saved[3] = { -1, -1, -1 };
	for (int i = 0; !forked && i < 3; i++) saved[i] = dup(i);
	if (in >= 0) dup2(in, 0);
	if (out >= 0) dup2(out, 1);
	for (int i = from; i < to; i++) {
		if (!w[i].op) { argv[n++] = w[i].s; continue; }
		const char *op = w[i].s;
		if (!strcmp(op, "2>&")) { dup2(1, 2); continue; }
		int t = *op == '2' ? 2 : *op == '<' ? 0 : 1;
		if (++i >= to || w[i].op) { eprintf("sh: syntax error\n"); status = 2; goto done; }
		int fd = open(w[i].s, t == 0 ? O_RDONLY : O_WRONLY | O_CREAT |
		    (strstr(op, ">>") ? O_APPEND : O_TRUNC), 0644);
		if (fd < 0) { status = fail("sh", w[i].s); goto done; }
		dup2(fd, t);
		close(fd);
	}
	argv[n] = NULL;
	char **a = argv;
	for (; *a && is_assignment(*a); a++) {  /* all variables are exported */
		char *e = strchr(*a, '=');
		*e = 0, setenv(*a, e + 1);
	}
	if (!*a) { status = 0; goto done; }
	if (builtin(a)) goto done;
	if (forked) {
		execvp(a[0], a);
		int e = errno;
		if (e == ENOENT) eprintf("sh: %s: command not found\n", a[0]);
		else fail("sh", a[0]);
		_exit(e == ENOENT ? 127 : 126);
	}
done:
	if (forked) exit(status);
	for (int i = 0; i < 3; i++) dup2(saved[i], i), close(saved[i]);
}

/* Can the command in w[] run in the shell itself: assignments, or a built-in after any? */
static bool
is_builtin(void)
{
	static const char *const names[] = { "cd", "exit", "export", "pwd", "wait", "help" };
	int n = 0;
	while (n < nw && !w[n].op && is_assignment(w[n].s)) n++;
	if (n > 0 && (n == nw || w[n].op)) return true;
	if (n == nw || w[n].op) return false;
	const char *s = w[n].s;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (!strcmp(s, names[i])) return true;
	return false;
}

static void
pipeline(bool background)
{
	int in = -1, start = 0, npipes = 0;
	pid_t last = 0;
	if (nw == 0) return;
	for (int i = 0; i < nw; i++) npipes += w[i].op && !strcmp(w[i].s, "|");
	if (!npipes && !background && is_builtin()) { run(0, nw, -1, -1, false); return; }
	for (int i = 0; i <= nw; i++) {
		if (i < nw && !(w[i].op && !strcmp(w[i].s, "|"))) continue;
		int fd[2] = { -1, -1 };
		if (i < nw && pipe(fd) < 0) { status = fail("sh", "pipe"); return; }
		last = fork();
		if (last == 0) {
			signal(SIGINT, background ? SIG_IGN : SIG_DFL);
			signal(SIGQUIT, background ? SIG_IGN : SIG_DFL);
			if (fd[0] >= 0) close(fd[0]);
			run(start, i, in, fd[1], true);
		}
		if (in >= 0) close(in);
		if (fd[1] >= 0) close(fd[1]);
		in = fd[0];
		start = i + 1;
		if (last < 0) { status = fail("sh", "fork"); return; }
	}
	if (background) { printf("[%d]\n", last); flush(); status = 0; return; }
	int st = 0;
	for (int left = npipes + 1; left > 0; ) {
		int s;
		pid_t p = wait4(-1, &s, 0, 0);
		if (p < 0 && errno != EINTR) break;
		if (p < 0) continue;
		left--;
		if (p == last) st = s;
	}
	status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
	if (!WIFEXITED(st) && WTERMSIG(st) != SIGINT) eprintf("sh: killed by signal %d\n", WTERMSIG(st));
}

static void
run_line(const char *p)
{
	char sep[3], prev[3] = "";
	while (*p) {
		p = lex(p, sep);
		bool skip = (!strcmp(prev, "&&") && status) || (!strcmp(prev, "||") && !status);
		if (!skip) pipeline(!strcmp(sep, "&"));
		for (int i = 0; i < nw; i++) free(w[i].s);
		strcpy(prev, sep);
	}
}

static void on_int(int s) { (void)s; }

int
main(int argc, char **argv)
{
	char line[4096], cwd[1024];
	int fd = 0;
	params = argv, nparams = argc;
	if (argc > 2 && !strcmp(argv[1], "-c")) {
		params = argv + 2, nparams = argc - 2;
		run_line(argv[2]);
		return status;
	}
	if (argc > 1) {
		if ((fd = open(argv[1], O_RDONLY, 0)) < 0) return fail("sh", argv[1]) + 126;
		int hi = 10 + fd;
		dup2(fd, hi), close(fd), fd = hi;
		params = argv + 1, nparams = argc - 1;
	}
	struct stat st;
	bool tty = fd == 0 && fstat(0, &st) == 0 && S_ISCHR(st.st_mode);
	if (tty) signal(SIGINT, on_int), signal(SIGQUIT, SIG_IGN);
	for (;;) {
		while (wait4(-1, NULL, WNOHANG, 0) > 0) {}
		if (tty) printf("mochi:%s# ", getcwd(cwd, sizeof(cwd)) ? cwd : "?"), flush();
		if (getline(fd, line, sizeof(line)) < 0) break;
		run_line(line);
	}
	return status;
}
