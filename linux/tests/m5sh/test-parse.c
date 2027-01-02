// SPDX-License-Identifier: GPL-2.0-only
/* Parser only: no commands, redirects or fallback shells are launched. */
#include "shell.h"
#include <assert.h>
#include <limits.h>
#include <string.h>

static struct pipeline p;
static char big[ARENA_SIZE + 1];

const char *sh_getenv(const char *name)
{
	if (!strcmp(name, "EMPTY")) return "";
	if (!strcmp(name, "MSG")) return "one two";
	if (!strcmp(name, "SPLIT")) return "  foo\tbar \n";
	if (!strcmp(name, "_X1")) return "OK";
	if (!strcmp(name, "INERT")) return "|cat >x; $MSG";
	if (!strcmp(name, "BIG")) return big;
	return NULL;
}

static void check(const char *line, int expected)
{
	memset(&p, 0xa5, sizeof(p));
	int rc = parse(line, &p, 17, 234);
	assert(rc == (expected < 0 ? expected : 0));
	assert(p.n == (expected < 0 ? 0 : expected));
	for (int i = 0; i < p.n; ++i) {
		struct command *c = p.cmd + i;
		assert(c->argc >= 1 && c->argc <= MAX_ARGS);
		assert(!c->argv[c->argc]);
		for (int j = 0; j < c->argc; ++j) {
			const char *s = c->argv[j];
			assert(s >= p.arena && s < p.arena + ARENA_SIZE);
			assert(memchr(s, 0, p.arena + ARENA_SIZE - s));
		}
	}
}

static void argument(int i, const char *value)
{
	assert(p.cmd[0].argc > i);
	assert(!strcmp(p.cmd[0].argv[i], value));
}

static void words(void)
{
	check("", 0);
	check("   \t # nothing '", 0);
	check("echo '' \"\" hello\\ world '日本 語' ab\"cd\"e '#' # foo", 1);
	assert(p.cmd[0].argc == 7);
	argument(1, "");
	argument(2, "");
	argument(3, "hello world");
	argument(4, "日本 語");
	argument(5, "abcde");
	argument(6, "#");

	check("echo 'a|b' \"a\\\"b\\zc\" \\$MSG '$MSG' \"$\" a\\>b hash#tag", 1);
	argument(1, "a|b");
	argument(2, "a\"b\\zc");
	argument(3, "$MSG");
	argument(4, "$MSG");
	argument(5, "$");
	argument(6, "a>b");
	argument(7, "hash#tag");

	check("echo $? $$ ${?} ${$} ${_X1}x \"$MSG\" \"$ABSENT\" $ABSENT $EMPTY end", 1);
	assert(p.cmd[0].argc == 9);
	argument(1, "17");
	argument(2, "234");
	argument(3, "17");
	argument(4, "234");
	argument(5, "OKx");
	argument(6, "one two");
	argument(7, "");
	argument(8, "end");

	check("echo a${MSG}b A${SPLIT}B $INERT", 1);
	assert(p.cmd[0].argc == 10);
	argument(1, "aone");
	argument(2, "twob");
	argument(3, "A");
	argument(4, "foo");
	argument(5, "bar");
	argument(6, "B");
	argument(7, "|cat");
	argument(8, ">x;");
	argument(9, "$MSG");
	assert(!p.cmd[0].out);

	check("export PATH2=$MSG _X1=3", 1);
	assert(p.cmd[0].argc == 3);
	argument(1, "PATH2=one two");
	check("echo 2 > file", 1);
	argument(1, "2");
	assert(!p.cmd[0].append && !strcmp(p.cmd[0].out, "file"));
	check("<'in file' cat|grep \"$MSG\"|cat>>out\\ file", 3);
	assert(!strcmp(p.cmd[0].in, "in file") && !p.cmd[0].out);
	assert(!strcmp(p.cmd[1].argv[1], "one two"));
	assert(!p.cmd[1].in && !p.cmd[1].out);
	assert(p.cmd[2].append && !strcmp(p.cmd[2].out, "out file"));
}

static void errors(void)
{
	static const char *const bad[] = {
		"echo 'unclosed", "echo \"unclosed", "echo foo\\", "cat >",
		"cat > #comment", "cat >>>file", "cat <a <b", "cat >a >>b",
		"cat >$ABSENT", "cat >$MSG", "cat < | cat", "echo|", "|echo",
		"echo| # empty", "echo | | cat", "echo\nnext", ">out", NULL
	};
	static const char *const delegate[] = {
		"echo a && echo b", "cat 2>err", "cmd 1>&2", "cat 2>>err",
		"cmd || echo fail", "echo $(pwd)", "echo `pwd`", "echo ${VAR:-x}",
		"while read a; do echo \"$a\"; done <in", "cmd | while read v",
		"cat <<EOF", "echo a; echo b", "a=b cmd", "ls *.c", "echo ~",
		"cat &", "if true", NULL
	};
	for (int i = 0; bad[i]; ++i) check(bad[i], -1);
	for (int i = 0; delegate[i]; ++i) check(delegate[i], -2);
}

static void bounds(void)
{
	char s[LINE_MAX_SH + 2] = "x";
	for (int i = 1; i < MAX_ARGS; ++i) strcat(s, " x");
	check(s, 1);
	assert(p.cmd[0].argc == MAX_ARGS);
	strcat(s, " x");
	check(s, -1);
	strcpy(s, "x");
	for (int i = 1; i < MAX_CMDS; ++i) strcat(s, "|x");
	check(s, MAX_CMDS);
	strcat(s, "|x");
	check(s, -1);
	memset(s, 'a', LINE_MAX_SH + 1);
	s[LINE_MAX_SH + 1] = 0;
	check(s, -1);
	s[LINE_MAX_SH] = 0;
	check(s, 1);
	memset(big, 'a', ARENA_SIZE);
	check("echo $BIG", -1);
	big[ARENA_SIZE - 6] = 0;
	check("echo $BIG", 1);
	assert(strlen(p.cmd[0].argv[1]) == ARENA_SIZE - 6);
	check("echo $BIG!", -1);
	check("echo $BIG ''", -1);
	assert(!parse("echo $? $$", &p, INT_MIN, INT_MAX));
	argument(1, "-2147483648");
	argument(2, "2147483647");
}

int main(void)
{
	words();
	errors();
	bounds();
	return 0;
}
