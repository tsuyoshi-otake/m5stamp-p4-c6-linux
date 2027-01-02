// SPDX-License-Identifier: GPL-2.0-only
/* Disposable NOMMU guest only. No live boot drive, services or credentials. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static unsigned now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(4);
	return t.tv_sec*1000000u + t.tv_nsec/1000u;
}

static unsigned pool(void)
{
	char block[1024];
	int fd = open("/sys/kernel/board/nommu_pool", O_RDONLY);
	int n = read(fd, block, sizeof(block)-1);
	close(fd);
	if (n < 1) exit(5);
	block[n] = 0;
	const char *at = strstr(block, "\nused ");
	if (!at) exit(5);
	return strtoul(at+6, NULL, 10);
}

static void copy_template(void)
{
	char block[4096];
	int in = open("/etc/board/boot-template.img", O_RDONLY);
	int out = open("/tmp/boot.img", O_WRONLY|O_TRUNC|O_CREAT, 0600);
	int n;
	if (in < 0 || out < 0) exit(6);
	while ((n = read(in,block,sizeof(block))) > 0)
		if (write(out,block,n) != n) exit(6);
	if (n || close(in) || close(out)) exit(6);
}

static int nullfd, menu;
static pid_t start(char *const *args, int input)
{
	pid_t p = vfork();
	if (!p) {
		if (dup2(input,0) < 0 || dup2(nullfd,1) < 0 || dup2(nullfd,2) < 0) _exit(126);
		execv(args[0],args);
		_exit(127);
	}
	return p;
}

static unsigned micros(struct timeval t) { return 1000000u*t.tv_sec+t.tv_usec; }

#define N 20
static void measure(const char *fixture, int which, unsigned task, char *const *args)
{
	static const char *const names[] = {"one","seven","list","menu","write"};
	unsigned base = pool(), peak = base, elapsed[N], cpu[N];
	for (int i = -1; i < N+4; ++i) {
		if (task == 4) copy_template();
		int input = task == 3 ? menu : nullfd;
		if (task == 3 && lseek(menu,0,SEEK_SET) < 0) exit(7);
		int status = 0, result;
		struct rusage usage = {0};
		unsigned begin = now();
		pid_t child = start(args,input);
		if (child < 0) exit(8);
		do {
			if (i >= N) {
				unsigned used = pool();
				if (used > peak) peak = used;
			}
			result = wait4(child,&status,i >= N ? WNOHANG : 0,&usage);
		} while (!result);
		unsigned dt = now()-begin;
		if (result != child || !WIFEXITED(status) || WEXITSTATUS(status) != (task == 4 ? 3 : 0)) {
			printf("MB_FAIL %s %d %s round=%d status=%d\n",fixture,which,names[task],i,status);
			exit(9);
		}
		if (i >= 0 && i < N) {
			elapsed[i] = dt;
			cpu[i] = micros(usage.ru_utime)+micros(usage.ru_stime);
		}
	}
	printf("MB %s %d %s pool=%u end=%d wall=",fixture,which,names[task],peak-base,(int)(pool()-base));
	for (unsigned i=0; i<N; i++) printf("%s%u", i?",":"", elapsed[i]);
	printf(" cpu=");
	for (unsigned i=0; i<N; i++) printf("%s%u", i?",":"", cpu[i]);
	puts("");
	fflush(stdout);
}

int main(int argc, char **argv)
{
	if (argc != 2 || !getenv("M5CFG_SAVE_WAIT") || strcmp(getenv("M5CFG_SAVE_WAIT"),"0") ||
	    !access("/run/.bootsync-ready",F_OK) || access("/tmp/isolated-test",F_OK) == -1) return 2;
	nullfd = open("/dev/null", O_RDWR | O_CLOEXEC);
	menu = open("/tmp/keys", O_RDONLY | O_CLOEXEC);
	if (nullfd < 0 || menu < 0) return 3;
	char *programs[] = {"/previous","/usr/bin/m5-config","/zbs"};
	for (int i=0; i<3; ++i) {
		char *cmd = programs[i];
		measure(argv[1],i,0,(char *[]){cmd,"get","hostname",NULL});
		measure(argv[1],i,1,(char *[]){cmd,"get","hostname","channel","wifi_mode",
			"wifi_ssid","wifi_psk","password","wifi_ap_prefix",NULL});
		measure(argv[1],i,2,(char *[]){cmd,"list",NULL});
		if (i == 2) continue;
		measure(argv[1],i,3,(char *[]){cmd,"menu",NULL});
		if (!strcmp(argv[1],"factory"))
			measure(argv[1],i,4,(char *[]){cmd,"set","hostname","test-board",NULL});
	}
	return 0;
}
