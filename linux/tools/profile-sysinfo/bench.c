// SPDX-License-Identifier: GPL-2.0-only
/* For an isolated test image only. No argv or diagnostic text is collected. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *tools[]={"/previous","/usr/sbin/sysinfo","/zbb"};
static int sink;

static unsigned now(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC,&ts)) exit(2);
	return ts.tv_sec*1000000u + ts.tv_nsec/1000;
}

static unsigned us(struct timeval t) { return t.tv_sec*1000000u+t.tv_usec; }

static unsigned pool(unsigned *fails)
{
	char b[1024];
	int fd=open("/sys/kernel/board/nommu_pool",O_RDONLY|O_CLOEXEC);
	int n=read(fd,b,sizeof(b)-1);
	if (fd<0 || close(fd) || n<=0) exit(3);
	b[n]=0;
	char *p=strstr(b,"\nused "),*f=strstr(b,"\nalloc_fail ");
	if (!p || !f) exit(4);
	*fails=strtoul(f+12,NULL,10);
	return strtoul(p+6,NULL,10);
}

static int count_fds(void)
{
	DIR *d=opendir("/proc/self/fd");
	if (!d) exit(5);
	struct dirent *e;
	int n=0;
	while ((e=readdir(d))) if (e->d_name[0]!='.') n++;
	closedir(d);
	return n;
}

static long trace(int req,int pid,unsigned arg)
{
	return syscall(SYS_ptrace,req,pid,0,arg);
}

static int launch(const char *path,int watch)
{
	pid_t pid=vfork();
	if (!pid) {
		if (dup2(sink,1)<0 || dup2(sink,2)<0) _exit(120);
		if (watch && trace(PTRACE_TRACEME,0,0)<0) _exit(121);
		execl(path,path,(char *)NULL);
		_exit(122);
	}
	if (pid<0) exit(6);
	return pid;
}

/* Count successful exec events for this one child tree in a separate pass. */
static unsigned execs(const char *path)
{
	int pid=launch(path,1),n=0;
	for (;;) {
		int st;
		pid_t id=waitpid(-1,&st,0x40000000);
		if (id<0 && errno==EINTR) continue;
		if (id<0) exit(7);
		if (WIFSTOPPED(st)) {
			int sig=WSTOPSIG(st);
			if (!n) {
				if (trace(PTRACE_SETOPTIONS,id,PTRACE_O_TRACEEXEC|PTRACE_O_TRACEFORK|
				          PTRACE_O_TRACEVFORK|PTRACE_O_TRACECLONE)) exit(8);
				n++;
			} else if ((st>>16)==PTRACE_EVENT_EXEC) n++;
			if (trace(PTRACE_CONT,id,sig==SIGTRAP||sig==SIGSTOP?0:sig)) exit(9);
		} else if (id==pid) {
			if (st || !n) exit(10);
			return n;
		}
	}
}

static unsigned run(const char *path,unsigned *peak)
{
	int st,p=launch(path,0);
	struct rusage ru;
	for (;;) {
		if (peak) {
			unsigned f,u=pool(&f);
			if (u>*peak) *peak=u;
		}
		int id=wait4(p,&st,peak?WNOHANG:0,&ru);
		if (!id || (id<0 && errno==EINTR)) continue;
		if (id!=p || st) exit(11);
		return us(ru.ru_utime)+us(ru.ru_stime);
	}
}

static int measure(unsigned k)
{
	const char *path=tools[k];
	run(path,NULL);
	int fd0=count_fds();
	unsigned f0,f1,base=pool(&f0),peak=base;
	for (unsigned i=0;i<3;i++) {
		unsigned cpu=0,begin=now();
		for (int j=0;j<10;j++) cpu+=run(path,NULL);
		unsigned dt=now()-begin;
		printf("SI time %u %u %u %u\n",k,i,dt,cpu);
	}
	for (unsigned i=0;i<10;i++) run(path,&peak);
	unsigned count=execs(path);
	unsigned end=pool(&f1);
	int fd=count_fds()-fd0;
	int reaped=waitpid(-1,NULL,WNOHANG)==-1 && errno==ECHILD;
	printf("SI pool %u %u %u %u %d %u %d %d\n",k,base,peak-base,count,
	       (int)(end-base),f1-f0,fd,reaped);
	fflush(stdout);
	return !reaped || f1!=f0 || fd || base!=end || peak<=base ||
		(k && (count!=1 || peak-base>65536));
}

int main(int argc,char **argv)
{
	if (argc==3 && !strcmp(argv[1],"user") && argv[2][0]>='0' && argv[2][0]<='2') {
		if (setgroups(0,NULL) || setgid(1000) || setuid(1000) || getuid()!=1000) return 20;
		const char *cmd=tools[argv[2][0]-'0'];
		execl(cmd,cmd,(char *)NULL);
		return 21;
	}
	if (argc!=1 || !access("/run/.bootsync-ready",F_OK)) return 22;
	/* Initialize stdio and the directory walker before the first baseline. */
	setbuf(stdout,NULL);
	(void)count_fds();
	sink=open("/dev/null",O_WRONLY|O_CLOEXEC);
	if (sink<0) return 23;
	int status=0;
	for (unsigned i=0;i<3;i++) status|=measure(i);
	close(sink);
	return status;
}
