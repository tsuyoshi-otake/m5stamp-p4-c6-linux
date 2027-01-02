// SPDX-License-Identifier: GPL-2.0-only
/* Disposable P4 guest. Never inspect program arguments or password bytes. */
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <time.h>
#include <poll.h>
#include <errno.h>
#include <signal.h>
static unsigned now(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts)) exit(1);
	return ts.tv_sec*1000000u+ts.tv_nsec/1000;
}
static unsigned us(struct timeval t) {return t.tv_sec*1000000u+t.tv_usec;}
static unsigned base, peak, largest=~0u, fails, initial;
static void pool(int start)
{
	int fd=open("/sys/kernel/board/nommu_pool", O_RDONLY);
	char b[768];
	int n=read(fd,b,sizeof(b)-1);
	close(fd);
	if (n<=0) exit(2);
	b[n]=0;
	unsigned u=strtoul(strstr(b,"\nused ")+6,NULL,10);
	unsigned l=strtoul(strstr(b,"\nlargest_free ")+14,NULL,10);
	fails=strtoul(strstr(b,"\nalloc_fail ")+12,NULL,10);
	if (start) {base=u; initial=fails;}
	if (u>peak) peak=u;
	if (l<largest) largest=l;
}
static int trace(int req,int pid,unsigned arg)
{
	return syscall(SYS_ptrace,req,pid,0,arg);
}
static pid_t launch(int *fds,int profile)
{
	pid_t p=vfork();
	if (!p) {
		close(fds[0]);
		if (dup2(fds[1],8)!=8) _exit(120);
		if (profile && trace(PTRACE_TRACEME,0,0)<0) _exit(121);
		execl("/etc/init.d/S05tmpfs","/etc/init.d/S05tmpfs","start",(char *)NULL);
		_exit(122);
	}
	return p;
}
static int measure(int profile)
{
	int fds[2];
	if (pipe2(fds,O_CLOEXEC)) return 2;
	pool(1);
	unsigned begin=now(),phase[6]={0};
	const char *labels="fraspu";
	int status=0,execs=0,seen=0;
	pid_t p=launch(fds,profile);
	if (p<0) return 3;
	close(fds[1]);
	struct rusage ru={0};
	for (;;) {
		if (profile) pool(0);
		int st;
		struct rusage cur;
		int id=wait4(profile?-1:p,&st,profile?(WNOHANG|0x40000000):seen==6?0:WNOHANG,&cur);
		if (id<0) {if (errno==EINTR) continue;return 4;}
		if (id && WIFSTOPPED(st)) {
			int sig=WSTOPSIG(st);
			if (!execs) {
				if (trace(PTRACE_SETOPTIONS,id,PTRACE_O_TRACEEXEC|PTRACE_O_TRACEFORK|
					  PTRACE_O_TRACEVFORK|PTRACE_O_TRACECLONE)) return 5;
				++execs;
			} else if ((st>>16)==PTRACE_EVENT_EXEC) ++execs;
			if (trace(PTRACE_CONT,id,sig==SIGTRAP||sig==SIGSTOP?0:sig)) return 6;
		} else if (id==p) {
			status=st; ru=cur; break;
		}
		if (seen!=6) {
			struct pollfd fd={fds[0],POLLIN,0};
			if (poll(&fd,1,profile?0:25)>0) {
				char c;
				if (read(fds[0],&c,1)==1 && c==labels[seen])
					phase[seen++]=now()-begin;
			}
		}
	}
	unsigned elapsed=now()-begin;
	close(fds[0]);
	int fd=open("/dev/ttyS0",O_WRONLY);
	if (fd<0) return 7;
	dup2(fd,1); close(fd);
	printf("\nS5 run status=%d profile=%d wall=%u cpu=%u exec=%d base=%u peak=%u largest=%u fail=%u phases=%d",
	       status,profile,elapsed,us(ru.ru_utime)+us(ru.ru_stime),execs,base,peak-base,
	       largest,fails-initial,seen);
	for(int i=0;i<6;i++) printf(" %u",phase[i]);
	puts("");
	fflush(stdout);
	return status || seen!=6;
}
static int private_file(const char *path)
{
	struct stat s;
	return !stat(path,&s) && S_ISREG(s.st_mode) && (s.st_mode&0777)==0600 && s.st_size>0;
}
int main(int argc,char **argv)
{
	if (argc<2) return 1;
	if (!strcmp(argv[1],"done")) {
		unsigned finish=now();
		int fd=open("/dev/ttyS0",O_WRONLY);
		if (fd<0) return 2;
		dup2(fd,1);
		printf("\nS5 end total=%u private=%d mounted=%d md5=%d nosave=%d pending=%d\n",
			finish,private_file("/tmp/credentials.txt") && private_file("/tmp/wpa_supplicant.conf")
			&& private_file("/tmp/config.txt"),!access("/boot/config.txt",F_OK),
			!access("/run/.boot-flash-md5",F_OK),!access("/run/.boot-nosave",F_OK),
			!access("/run/.boot-staged",F_OK));
		puts("S5_DONE");
		return 0;
	}
	int result=measure(!strcmp(argv[1],"profile"));
	if (result) {
		int fd=open("/dev/ttyS0",O_WRONLY);
		if (fd>=0) {dup2(fd,1);printf("\nS5 error=%d errno=%d\n",result,errno);}
	}
	return result;
}
