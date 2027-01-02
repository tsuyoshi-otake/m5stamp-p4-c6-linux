/* SPDX-License-Identifier: GPL-2.0-only */
/* Test image only. The file is below a subdirectory, outside the watched
 * parent. Never use this build to measure CPU time or memory. */
static void count_wait(void)
{
	static unsigned long calls;
	char text[24];
	if (!calls && mkdir(RUN ".bootsync-probe", 0700) && errno != EEXIST) _exit(90);
	format_text(text, sizeof(text), "%lu\n", ++calls);
	if (write_text(RUN ".bootsync-probe/wakes", text)) _exit(91);
}
