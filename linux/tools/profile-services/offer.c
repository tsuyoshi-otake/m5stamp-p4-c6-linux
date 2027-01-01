// SPDX-License-Identifier: GPL-2.0-only
/* Test-only DHCP counterpart on a disposable guest's loopback device.
 * Only accept requests from the local loopback packet socket. No LAN. */
#if !defined(DHCP_GUEST_TEST) || !defined(__riscv) || __riscv_xlen != 32
#error Test image only
#endif
#include <arpa/inet.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>

static int type(const unsigned char *pkt,int n)
{
 for (int i=240;i<n;) {
  unsigned k=pkt[i++];
  if (!k) continue;
  if (k==255 || i>=n) break;
  int len=pkt[i++];
  if (i+len>n) return 0;
  if (k==53 && len==1) return pkt[i];
  i+=len;
 }
 return 0;
}
int main(void)
{
 if (access("/sys/kernel/board/nommu_pool",F_OK)) return 1;
 int udp=socket(AF_INET,SOCK_DGRAM,0);
 struct ifreq req={.ifr_name="lo"};
 int yes=1;
 if (udp<0 || ioctl(udp,SIOCGIFFLAGS,&req) || !(req.ifr_flags&IFF_LOOPBACK) ||
    ioctl(udp,SIOCGIFINDEX,&req) || setsockopt(udp,SOL_SOCKET,SO_BINDTODEVICE,"lo",3))
   return 2;
 struct sockaddr_in adr={.sin_family=AF_INET,.sin_port=htons(67),.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
 if (bind(udp,(void*)&adr,sizeof(adr))) return 3;
 setsockopt(udp,SOL_SOCKET,SO_NO_CHECK,&yes,sizeof(yes));
 adr.sin_port=htons(68);
 int raw=socket(AF_PACKET,SOCK_DGRAM,htons(0x800));
 struct sockaddr_ll sa={.sll_family=AF_PACKET,.sll_ifindex=req.ifr_ifindex,.sll_protocol=htons(0x800)};
 if (raw<0 || bind(raw,(void*)&sa,sizeof(sa))) return 4;
 int ready=open("/run/offer-ready",O_CREAT|O_WRONLY,0600);
 if (ready<0) return 5;
 close(ready);
 alarm(55);
 for (;;) {
  unsigned char buf[1400];
  int n=recv(raw,buf,sizeof(buf),0);
  if (n<0) return 6;
  if (n<269 || buf[0]!=0x45 || buf[9]!=17 || buf[20] || buf[21]!=68 || buf[22] || buf[23]!=67) continue;
  const unsigned char *q=buf+28;
  if (q[0]!=1 || memcmp(q+236,"\x63\x82\x53\x63",4)) continue;
  int t=type(q,n-28);
  printf("DPEER recv=%d\n",t); fflush(stdout);
  if (t!=1 && t!=3) continue;
  unsigned char out[300]={0};
  memcpy(out,q,12);
  out[0]=2;
  memcpy(out+16,"\177\0\0\2\177\0\0\1",8);
  memcpy(out+28,q+28,16);
  static const unsigned char options[]={99,130,83,99,53,1,2,54,4,127,0,0,1,
    51,4,0,0,14,16,1,4,255,255,255,0,3,4,127,0,0,1,6,4,127,0,0,1,15,3,'l','a','b',255};
  memcpy(out+236,options,sizeof(options));
  if (t==3)out[242]=5;
  if (sendto(udp,out,sizeof(out),0,(void*)&adr,sizeof(adr))!=sizeof(out)) return 7;
 }
}
