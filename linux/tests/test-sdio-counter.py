#!/usr/bin/env python3
"""Compile the actual SDIO helpers and exercise producer wrap and frame bounds."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "experiments"


def helper(name, signature):
    lines = (root / name).read_text().splitlines()
    start = next(i for i, s in enumerate(lines) if s[1:].startswith(signature))
    end = next(i for i in range(start, len(lines)) if lines[i] in ("+}", " }"))
    return "\n".join(s[1:] for s in lines[start:end+1] if s[0] in "+ ")


src = """
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
typedef uint32_t u32;
typedef uint8_t u8;
struct esp_sdio_context { u32 rx_byte_count; };
struct esp_payload_header { uint16_t len,offset; u8 pad[8]; };
#define ESP_SLAVE_LEN_MASK 0xfffff
#define ESP_SDIO_RX_AGGR_SIZE 16384
#define ESP_RX_BUFFER_SIZE 2048
#define ESP_OFFSET_VALID(x) ((x)==12)
#define le16_to_cpu(x) (x)
#define ALIGN(n,a) (((n)+(a)-1)&~((a)-1))
#define ESP_SLAVE_PACKET_LEN_REG 0
static u32 values[3], reads, rx_rereads, rx_deferrals;
static int esp_read_counter(struct esp_sdio_context *ctx, int reg, u32 *v, int lock)
{
    assert(reads < 3);
    *v = values[reads++];
    return lock ? -EIO : 0;
}
"""
src += helper("0055-rxguard.patch", "static int esp_get_len_from_slave")
src += "\n" + helper("0056-rxpair.patch", "static bool esp_pair_ok")
src += """
int main(void)
{
    u32 d[] = {32,38,62,142,256,512,1540,16384}, len, bad=0;
    struct esp_sdio_context ctx = {0};
    for (unsigned i=0;i<8;i++)
        for (unsigned bits=8;bits<=16;bits+=8)
            for (u32 p=0;p<=ESP_SLAVE_LEN_MASK;p++) {
                const u32 mask = (1u<<bits)-1, q=(p+d[i])&ESP_SLAVE_LEN_MASK;
                values[0]=(p&mask)|(q&~mask);
                bad+=values[0]!=p && values[0]!=q;
                values[1]=values[2]=q;
                ctx.rx_byte_count=p;
                reads=0;
                assert(!esp_get_len_from_slave(&ctx,&len,0));
                assert(len==0 || len==d[i]);
                assert(ctx.rx_byte_count==p);
            }
    assert(bad==2474336);
    ctx.rx_byte_count=0;
    values[0]=256; values[1]=500; values[2]=1024; reads=0;
    assert(esp_get_len_from_slave(&ctx,&len,0)==-EAGAIN && len==0);
    reads=0;
    assert(esp_get_len_from_slave(&ctx,&len,1)==-EIO && !len);
    for (int n=1;n<=20000;n+=19999) {
        reads=0;
        values[0]=values[1]=values[2]=n;
        assert(esp_get_len_from_slave(&ctx,&len,0)==-EAGAIN && !len);
    }
    struct esp_payload_header frames[4]={0};
    frames[2].len=10; frames[2].offset=12;
    u8 *p=(u8 *)frames;
    assert(esp_pair_ok(p,48,24,24));
    assert(!esp_pair_ok(p,45,24,24));
    assert(!esp_pair_ok(p,25,24,24));
    assert(!esp_pair_ok(p,60,24,24));
    frames[2].offset=0;
    assert(!esp_pair_ok(p,48,24,24));
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "counter"
    subprocess.run(["cc", "-O2", "-x", "c", "-", "-o", exe], input=src, text=True, check=True)
    subprocess.run([exe], check=True)
