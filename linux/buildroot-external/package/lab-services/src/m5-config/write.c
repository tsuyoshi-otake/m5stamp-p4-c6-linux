// SPDX-License-Identifier: GPL-2.0-only
/* One transaction per process. Interoperate with boot-edit and bootsyncd via
 * boot-lock.sh's owner token, generation, wanted hash and acknowledgement. */
#include "write.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

volatile sig_atomic_t cancelled;
static const char *run, *image, *udc;
static char work[CFG_PATH], mnt[CFG_PATH], token[40];
static int reserved, locked, made_dir, have_work, mounted;
static unsigned long next;
static char wanted[33], previous_apply[32];

static void interrupt(int sig)
{
	(void)sig;
	cancelled = 1;
}

static int fail(const char *s)
{
	fprintf(stderr, "m5-config: %s\n", s);
	return 1;
}

static int unavailable(int status, const char *reason)
{
	if (status == 126 || status == 127 || status == 139)
		return fail("busy (low memory); nothing was changed");
	return fail(reason);
}

/* The directory is validated at startup. All relative names are constants. */
static const char *marker(const char *name)
{
	static char path[CFG_PATH];
	if (cfg_path(path,run,name)) return "";
	return path;
}

static int exists(const char *name)
{
	return !access(marker(name),F_OK);
}

static int put_line(const char *path, const char *line, int flags)
{
	int fd = open(path,O_WRONLY|O_NOFOLLOW|flags,0644);
	if (fd < 0) return -1;
	char buf[128];
	int n = snprintf(buf,sizeof(buf),"%s\n",line);
	int err = n < 1 || n >= (int)sizeof(buf) || write(fd,buf,n) != n;
	if (!close(fd) && !err) return 0;
	if (flags & O_EXCL) unlink(path);
	return -1;
}

/* A truncation during publication must not look like a valid generation. */
static int read_line(const char *path, char *dst, size_t size, int require_nl)
{
	int fd = open(path, O_RDONLY|O_NONBLOCK|O_NOFOLLOW);
	if (fd < 0) return -1;
	ssize_t n = read(fd,dst,size-1);
	close(fd);
	if (n < 0 || memchr(dst,0,n)) { errno = EINVAL; return -1; }
	char *nl = memchr(dst,'\n',n);
	if (nl) *nl = 0;
	else if (require_nl || n == (ssize_t)(size-1)) { errno = EINVAL; return -1; }
	else dst[n] = 0;
	return 0;
}

static int is_record(const char *path, const char *want)
{
	char line[128];
	return !read_line(path,line,sizeof(line),1) && same(line,want);
}

static int decimal(const char *str)
{
	return *str && !str[strspn(str,"0123456789")];
}

static int seconds(const char *key, const char *fallback)
{
	const char *s = cfg_env(key,fallback);
	return decimal(s) && strlen(s) <= 5 ? atoi(s) : atoi(fallback);
}

static void pause_ms(int ms)
{
	struct timespec left = {ms/1000,(ms%1000)*1000000L};
	while (!cancelled && nanosleep(&left,&left) && errno == EINTR) {}
}

/* Only the private image and BLE bond file are copied, never the live FAT.
 * An existing /tmp path (even a symlink) must always stop the operation. */
int write_copy(const char *src, const char *dest)
{
	int in = open(src,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
	if (in < 0) return -1;
	struct stat st;
	if (fstat(in,&st) || !S_ISREG(st.st_mode)) { close(in); return -1; }
	int out = open(dest,O_WRONLY|O_CREAT|O_NOFOLLOW|(dest == work ? O_EXCL : O_TRUNC),0600);
	if (out < 0) { close(in); return -1; }
	if (dest == work) have_work = 1;
	char buf[4096];
	ssize_t n = -1;
	while (!cancelled && (n=read(in,buf,sizeof(buf))) > 0) {
		ssize_t done = 0;
		while (done < n) {
			ssize_t count = write(out,buf+done,n-done);
			if (count <= 0) goto done;
			done += count;
		}
	}
done:;
	int bad = n || cancelled || fsync(out);
	if (close(in) || bad) bad = 1;
	if (close(out)) bad = 1;
	return bad ? -1 : 0;
}

/* Only mount/umount and the protocol's existing checksum applet run as
 * children. Resolve the executable before vfork and never invoke a shell. */
static int resolve(char *dst, const char *name)
{
	const char *p = cfg_env("PATH","/bin:/sbin:/usr/bin:/usr/sbin");
	for (;;) {
		size_t n = strcspn(p,":");
		if (n && n + strlen(name) + 2 <= CFG_PATH) {
			memcpy(dst,p,n);
			dst[n] = '/';
			strcpy(dst+n+1,name);
			if (!access(dst,X_OK)) return 0;
		}
		if (!p[n]) return -1;
		p += n+1;
	}
}

static pid_t spawn(const char *program, char *const args[], int output, int nullfd)
{
	pid_t pid = vfork();
	if (!pid) {
		if (dup2(nullfd,0) < 0 || dup2(output,1) < 0 || dup2(nullfd,2) < 0) _exit(126);
		execv(program,args);
		_exit(126);
	}
	return pid;
}

static int command(char *const args[], char *hash)
{
	char file[CFG_PATH];
	int fds[2];
	if (resolve(file,args[0])) return 127;
	int nullfd = open("/dev/null",O_RDWR|O_CLOEXEC);
	if (nullfd < 0) return 126;
	if (hash && pipe2(fds,O_CLOEXEC)) { close(nullfd); return 126; }
	pid_t pid = spawn(file,args,hash ? fds[1] : nullfd,nullfd);
	close(nullfd);
	int bad = 0;
	if (hash) {
		close(fds[1]);
		size_t used = 0;
		for (;;) {
			char buf[256];
			ssize_t n = read(fds[0],buf,sizeof(buf));
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) { bad = n < 0; break; }
			size_t take = (size_t)n < 32-used ? (size_t)n : 32-used;
			memcpy(hash+used,buf,take);
			used += take;
		}
		close(fds[0]);
		hash[used] = 0;
		bad |= used != 32 || strspn(hash,"0123456789abcdef") != 32;
	}
	if (pid < 0) return 126;
	int status;
	while (waitpid(pid,&status,0) < 0)
		if (errno != EINTR) return 126;
	if (!WIFEXITED(status)) return 128+WTERMSIG(status);
	return WEXITSTATUS(status) ? WEXITSTATUS(status) : bad;
}

static int checksum(const char *path, char *hash)
{
	return command((char *[]){"md5sum",(char *)path,NULL},hash);
}

/* Detect USB ownership conservatively. No controller means no exported
 * medium. A present controller with missing or unreadable state is busy. */
static int one_child(const char *dir, const char *prefix, char *name)
{
	DIR *d = opendir(dir);
	if (!d) return errno == ENOENT ? 0 : -1;
	int found = 0;
	struct dirent *e;
	errno = 0;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' || strncmp(e->d_name,prefix,strlen(prefix))) continue;
		if (found || cfg_path(name,dir,e->d_name)) { found = -1; break; }
		found = 1;
		errno = 0;
	}
	if (errno) found = -1;
	closedir(d);
	return found;
}

static int lun(char *file, char *state)
{
	char a[CFG_PATH], b[CFG_PATH];
	int n = one_child(udc,"",a);
	if (n <= 0) return n;
	if (cfg_path(state,a,"state") || cfg_path(b,a,"device/udc") ||
	    one_child(b,"",a) != 1 || cfg_path(b,a,"gadget") ||
	    one_child(b,"lun",a) != 1 || cfg_path(file,a,"file")) return -1;
	return 1;
}

static int available(void)
{
	char file[CFG_PATH], state[CFG_PATH], backing[CFG_PATH];
	int n = lun(file,state);
	return !n || (n == 1 && !read_line(file,backing,sizeof(backing),0) && !*backing);
}

static int reserve(void)
{
	char file[CFG_PATH], state[CFG_PATH], backing[CFG_PATH];
	if (lun(file,state) != 1 || !exists(".bootsync-ready")) return available();
	if (mkdir(marker(".boot-reserve"),0700)) return 0;
	reserved = 1;
	char pid[24];
	snprintf(pid,sizeof(pid),"%ld",(long)getpid());
	if (put_line(marker(".boot-reserve/pid"),pid,O_CREAT|O_EXCL)) return 0;
	if (is_record(state,"not attached") && !read_line(file,backing,sizeof(backing),0) &&
	    same(backing,image)) {
		/* Normal unload only while detached. No forced eject. */
		if (!is_record(state,"not attached") || put_line(file,"",O_TRUNC)) return 0;
	} else fputs("m5-config: safely eject the drive on the PC to continue\n",stderr);
	for (int i=0; i<150 && !cancelled; ++i) {
		if (exists(".boot-reserve/error")) return 0;
		if (exists(".boot-reserve/ready") && available()) return 1;
		pause_ms(200);
	}
	return 0;
}

static int take_drive(void)
{
	if (mkdir(marker(".boot-edit.lock.guard"),0700)) return 0;
	if (exists(".boot-edit.lock")) {
		char owner[64];
		if (read_line(marker(".boot-edit.lock/pid"),owner,sizeof(owner),1)) goto done;
		owner[strcspn(owner," \t")] = 0;
		if (!decimal(owner)) goto done;
		errno = 0;
		long pid = strtol(owner,NULL,10);
		if (errno || pid <= 0 || pid > INT_MAX || !kill(pid,0) || errno != ESRCH) goto done;
		if (unlink(marker(".boot-edit.lock/pid")) || rmdir(marker(".boot-edit.lock"))) goto done;
	}
	if (mkdir(marker(".boot-edit.lock"),0700)) goto done;
	snprintf(token,sizeof(token),"%ld 1",(long)getpid());
	if (put_line(marker(".boot-edit.lock/pid"),token,O_CREAT|O_EXCL)) {
		unlink(marker(".boot-edit.lock/pid"));
		rmdir(marker(".boot-edit.lock"));
	} else locked = 1;
done:
	rmdir(marker(".boot-edit.lock.guard"));
	return locked;
}

static int unmount_copy(void)
{
	int rc = command((char *[]){"umount",mnt,NULL},NULL);
	if (!rc) mounted = 0;
	return rc;
}

static void cleanup(void)
{
	if (mounted) unmount_copy();
	/* Never recursively remove a directory that might still be mounted. */
	if (made_dir && rmdir(mnt) && errno == EBUSY && !mounted && !unmount_copy())
		rmdir(mnt);
	if (have_work) unlink(work);
	if (locked && is_record(marker(".boot-edit.lock/pid"),token)) {
		unlink(marker(".boot-edit.lock/pid"));
		rmdir(marker(".boot-edit.lock"));
	}
	if (reserved) {
		unlink(marker(".boot-reserve/ready"));
		unlink(marker(".boot-reserve/error"));
		unlink(marker(".boot-reserve/pid"));
		rmdir(marker(".boot-reserve"));
	}
}

static int generation(unsigned long *value)
{
	char line[32];
	*value = 0;
	if (read_line(marker(".boot-generation"),line,sizeof(line),1)) return errno == ENOENT;
	if (!decimal(line)) return 0;
	errno = 0;
	*value = strtoul(line,NULL,10);
	return !errno && *value < ULONG_MAX;
}

static int counter(char *buf)
{
	return !read_line(marker(".netapply.done"),buf,32,1) && decimal(buf);
}

static int unchanged(unsigned long start, const char *original)
{
	unsigned long current;
	char actual[33];
	return !cancelled && !checksum(image,actual) && same(actual,original) &&
	       generation(&current) && current == start && available() &&
	       is_record(marker(".boot-edit.lock/pid"),token) && !exists(".boot-nosave");
}

/* Stage the complete request and pin the previous records in /run (tmpfs).
 * Keep boot-edit's publication order. A failed image rename restores the
 * previous request under the same lock. After a power loss or SIGKILL the
 * daemon still compares actual bytes and generation before acknowledging. */
static int publish(unsigned long start)
{
	const char *names[] = {".boot-generation",".boot-wanted",".boot-request"};
	char temp[CFG_PATH], backup[CFG_PATH], id[32];
	const char *values[] = {id,wanted,id};
	int saved[3] = {0}, count = 0, installed = 0, rc = -1;
	next = start + 1;
	snprintf(id,sizeof(id),"%lu",next);
	for (int i=0; i<3; ++i) {
		const char *path = marker(names[i]);
		snprintf(temp,sizeof(temp),"%s/%s.%ld",run,names[i],(long)getpid());
		snprintf(backup,sizeof(backup),"%s/%s.old.%ld",run,names[i],(long)getpid());
		if (put_line(temp,values[i],O_CREAT|O_EXCL)) goto out;
		++count;
		if (!link(path,backup)) saved[i] = 1;
		else if (errno != ENOENT) goto out;
	}
	if (!counter(previous_apply)) previous_apply[0] = 0;
	for (; installed<3; ++installed) {
		const char *name = names[installed];
		snprintf(temp,sizeof(temp),"%s/%s.%ld",run,name,(long)getpid());
		if (cancelled || rename(temp,marker(name))) goto out;
	}
	if (cancelled || rename(work,image)) goto out;
	have_work = 0;
	rc = 0;
out:
	while (count) {
		int i = --count;
		const char *path = marker(names[i]);
		snprintf(temp,sizeof(temp),"%s/%s.%ld",run,names[i],(long)getpid());
		snprintf(backup,sizeof(backup),"%s/%s.old.%ld",run,names[i],(long)getpid());
		if (i >= installed) unlink(temp);
		if (rc && i < installed) {
			if (saved[i] ? rename(backup,path) : unlink(path))
				fail("could not restore boot metadata");
		} else if (saved[i]) unlink(backup);
	}
	return rc;
}

static int edit(const struct change *c, int *published)
{
	char origin[33];
	unsigned long start;
	if (!reserve() || !take_drive() || !available() || !generation(&start) ||
	    cancelled || checksum(image,origin))
		return fail("drive busy; safely eject the USB drive first");
	if (mkdir(mnt,0700)) return fail("cannot create mount point");
	made_dir = 1;
	if (write_copy(image,work)) {
		fprintf(stderr,"m5-config: no room in %s for a working copy\n",cfg_env("M5CFG_TMP","/tmp"));
		return 1;
	}
	int rc = command((char *[]){"mount","-t","vfat","-o","loop,rw,noatime,umask=0077",
				    work,mnt,NULL},NULL);
	if (rc) return unavailable(rc,"the boot image is not a mountable FAT volume");
	mounted = 1;
	int change = cancelled ? -1 : write_edit(c,mnt);
	rc = unmount_copy();
	if (rc) return unavailable(rc,"could not unmount the working copy; nothing was changed");
	if (change < 0 || cancelled) return fail("the change failed; the drive is as it was");
	if (change && (rc = checksum(work,wanted))) return unavailable(rc,"cannot verify working copy");
	if (!unchanged(start,origin)) return fail("drive changed or unavailable; edit again");
	if (!change || same(wanted,origin)) {
		puts("m5-config: no change");
		return 0;
	}
	if (publish(start)) return fail("drive changed or unavailable; edit again");
	*published = 1;
	return 0;
}

static void country_result(const char *expected)
{
	const char *prefix = "country saved; live application result is awaiting confirmation";
	FILE *f = fopen(marker(".netapply.country"),"r");
	if (f) {
		char gen[32]="", state[32]="", requested[32]="", applied[32]="", line[128];
		while (fgets(line,sizeof(line),f)) {
			char *nl = strchr(line,'\n');
			if (!nl) break;
			*nl = 0;
			char *v = strchr(line,'=');
			if (!v) continue;
			*v++ = 0;
			if (strlen(v) >= sizeof(gen)) continue;
			if (same(line,"generation") && !*gen) strcpy(gen,v);
			if (same(line,"state") && !*state) strcpy(state,v);
			if (same(line,"requested") && !*requested) strcpy(requested,v);
			if (same(line,"applied") && !*applied) strcpy(applied,v);
		}
		fclose(f);
		if (same(gen,expected) && *requested && *applied) {
			const char *result =
				same(state,"applied") ? "country applied" :
				same(state,"restart-required") ? "country saved; reboot required to confirm" :
				same(state,"failed") ? "country saved; live application failed" : NULL;
			if (result) {
				fprintf(stderr, "m5-config: %s: requested %s, driver reports %s\n",
					result,requested,applied);
				return;
			}
		}
	}
	fprintf(stderr,"m5-config: %s\n",prefix);
}

/* bootsyncd schedules live application. No direct network restart here. */
static void wait_apply(const struct change *c)
{
	int limit = seconds("M5CFG_APPLY_WAIT","10");
	int country = same(c->key,"country");
	if (c->menu || !limit) {
		if (country) fputs("m5-config: country saved; awaiting driver confirmation\n",stderr);
		return;
	}
	for (int i=0; i<limit*5 && !cancelled; ++i) {
		char current[32];
		if (counter(current) && !same(previous_apply,current)) {
			pause_ms(200);
			if (country) country_result(current);
			return;
		}
		pause_ms(200);
	}
	if (!cancelled) fail(country ? "country saved; live application result is awaiting confirmation" :
			     "saved; the change is still being applied");
}

static int confirm(const struct change *c)
{
	int limit = seconds("M5CFG_SAVE_WAIT","15");
	char ack[96];
	snprintf(ack,sizeof(ack),"%lu %s",next,wanted);
	if (c->touch) { fputs("saving ...\r",stdout); fflush(stdout); }
	for (int i=0; i<limit*5 && !cancelled; ++i) {
		pause_ms(200);
		if (exists(".boot-staged")) {
			char staged[128];
			if (!read_line(marker(".boot-staged"),staged,sizeof(staged),1)) {
				char *hash = strchr(staged,' ');
				if (hash && hash != staged && strncmp(staged,"unknown ",8) && same(hash+1,wanted)) {
					fail("waiting for software reboot; power loss discards this change");
					return 3;
				}
			}
		} else if (exists(".bootsync-ready") ? is_record(marker(".boot-ack"),ack) :
		           is_record(marker(".boot-flash-md5"),wanted)) {
			puts("m5-config: saved to flash");
			fflush(stdout);
			wait_apply(c);
			return 0;
		}
	}
	if (!cancelled) fprintf(stderr,"m5-config: not confirmed after %d s; read the [bootsync] lines on the console\n",limit);
	return 3;
}

static int transaction(const struct change *c)
{
	run = cfg_env("M5CFG_RUN_DIR","/run");
	image = cfg_env("M5CFG_BOOT_IMG","/tmp/boot.img");
	udc = cfg_env("RUN_SYSTEM_CLASS_UDC_ROOT","/sys/class/udc");
	const char *pub = cfg_env("M5CFG_TMP","/tmp");
	if (strlen(run) + 64 >= CFG_PATH || strlen(pub) + 64 >= CFG_PATH ||
	    strlen(image) >= CFG_PATH) return fail("path too long");
	if (exists(".boot-nosave")) {
		char msg[256];
		if (read_line(marker(".boot-nosave"),msg,sizeof(msg),0) || !*msg)
			strcpy(msg,"kernel could not read the boot image");
		fprintf(stderr,"m5-config: not saved: %s\n",msg);
		return 2;
	}
	if (getuid() && !cfg_env("M5CFG_ASSUME_ROOT",NULL))
		return fail("only root can change the boot drive");
	struct stat st;
	if (lstat(image,&st) || !S_ISREG(st.st_mode)) {
		fprintf(stderr,"m5-config: %s is missing\n",image);
		return 1;
	}
	snprintf(mnt,sizeof(mnt),"%s/.m5cfg-mnt.%ld",run,(long)getpid());
	snprintf(work,sizeof(work),"%s/.m5cfg-img.%ld",pub,(long)getpid());
	int published = 0;
	int rc = edit(c,&published);
	cleanup();
	return published && !cancelled ? confirm(c) : rc;
}

int main(int argc, char **argv)
{
	struct sigaction sa = {.sa_handler=interrupt};
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGINT,&sa,NULL) || sigaction(SIGTERM,&sa,NULL) ||
	    sigaction(SIGHUP,&sa,NULL)) return 1;
	struct change change;
	int rc = write_check(&change,argc,argv);
	if (!rc && !cancelled) rc = transaction(&change);
	return cancelled ? 130 : rc;
}
