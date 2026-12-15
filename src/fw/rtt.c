/* SEGGER RTT, minimal implementation.
 *
 * J-Link finds the control block by scanning RAM for its ID string, so the ID
 * is assembled at run time -- a literal would also match inside the firmware
 * image itself.
 *
 * Channel 0: text, both directions (host -> firmware carries test commands).
 * Channel 1: binary up, used to send framebuffers to the host for checking.
 */
#include <stdarg.h>
#include "rtt.h"

#define UP0   2048
#define UP1   4096
#define DOWN0 64

struct rtt_buf_up {
    const char *name;
    char *buf;
    unsigned size;
    volatile unsigned wr;   /* written by target */
    volatile unsigned rd;   /* written by host   */
    unsigned flags;
};

struct rtt_buf_down {
    const char *name;
    char *buf;
    unsigned size;
    volatile unsigned wr;   /* written by host   */
    volatile unsigned rd;   /* written by target */
    unsigned flags;
};

struct rtt_cb {
    char id[16];
    int max_up;
    int max_down;
    struct rtt_buf_up up[2];
    struct rtt_buf_down down[1];
};

static char up0[UP0], up1[UP1], down0[DOWN0];
/* not static: handy to resolve by symbol from the host */
struct rtt_cb _SEGGER_RTT __attribute__((aligned(4)));

void rtt_init(void)
{
    static const char tail[] = "ER RTT";
    unsigned i;

    _SEGGER_RTT.max_up = 2;
    _SEGGER_RTT.max_down = 1;
    _SEGGER_RTT.up[0].name = "Terminal";
    _SEGGER_RTT.up[0].buf = up0;
    _SEGGER_RTT.up[0].size = UP0;
    _SEGGER_RTT.up[0].wr = _SEGGER_RTT.up[0].rd = 0;
    _SEGGER_RTT.up[0].flags = 0;            /* skip when full */
    _SEGGER_RTT.up[1].name = "Frame";
    _SEGGER_RTT.up[1].buf = up1;
    _SEGGER_RTT.up[1].size = UP1;
    _SEGGER_RTT.up[1].wr = _SEGGER_RTT.up[1].rd = 0;
    _SEGGER_RTT.up[1].flags = 2;            /* block until the host drains */
    _SEGGER_RTT.down[0].name = "Terminal";
    _SEGGER_RTT.down[0].buf = down0;
    _SEGGER_RTT.down[0].size = DOWN0;
    _SEGGER_RTT.down[0].wr = _SEGGER_RTT.down[0].rd = 0;
    _SEGGER_RTT.down[0].flags = 0;

    /* write the ID last, and in pieces, so the block only becomes findable
     * once it is fully set up */
    for (i = 0; i < sizeof(_SEGGER_RTT.id); i++) {
        _SEGGER_RTT.id[i] = 0;
    }
    for (i = 0; i < 6; i++) {
        _SEGGER_RTT.id[4 + i] = tail[i];
    }
    _SEGGER_RTT.id[3] = 'G';
    _SEGGER_RTT.id[2] = 'G';
    _SEGGER_RTT.id[1] = 'E';
    _SEGGER_RTT.id[0] = 'S';
}

static void put_ch(int ch, const void *data, unsigned len, int block)
{
    struct rtt_buf_up *b = &_SEGGER_RTT.up[ch];
    const char *p = (const char *)data;

    while (len) {
        unsigned wr = b->wr;
        unsigned rd = b->rd;
        unsigned free = (rd > wr) ? (rd - wr - 1) : (b->size - wr + rd - 1);
        unsigned n;
        if (!free) {
            if (!block) {
                return;
            }
            continue;                      /* wait for the host */
        }
        n = b->size - wr;                  /* room to the end of the buffer */
        if (n > free) {
            n = free;
        }
        if (n > len) {
            n = len;
        }
        for (unsigned i = 0; i < n; i++) {
            b->buf[wr + i] = p[i];
        }
        wr += n;
        b->wr = (wr == b->size) ? 0 : wr;
        p += n;
        len -= n;
    }
}

void rtt_write(const void *data, uint32_t len) { put_ch(0, data, len, 0); }
void rtt_bin(const void *data, uint32_t len)   { put_ch(1, data, len, 1); }
void rtt_putc(char c)                          { put_ch(0, &c, 1, 0); }

void rtt_puts(const char *s)
{
    const char *e = s;
    while (*e) {
        e++;
    }
    put_ch(0, s, (unsigned)(e - s), 0);
}

int rtt_getc(void)
{
    struct rtt_buf_down *b = &_SEGGER_RTT.down[0];
    unsigned rd = b->rd;
    int c;
    if (rd == b->wr) {
        return -1;
    }
    c = (unsigned char)b->buf[rd++];
    b->rd = (rd == b->size) ? 0 : rd;
    return c;
}

/* %s %c %d %u %x, optional zero padding and width -- enough for logs */
static void emit_u(unsigned v, unsigned base, int width, char pad)
{
    char tmp[12];
    int n = 0;
    if (!v) {
        tmp[n++] = '0';
    }
    while (v) {
        unsigned d = v % base;
        tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= base;
    }
    while (n < width) {
        rtt_putc(pad);
        width--;
    }
    while (n--) {
        rtt_putc(tmp[n]);
    }
}

void rtt_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    while (*fmt) {
        char c = *fmt++;
        int width = 0;
        char pad = ' ';
        if (c != '%') {
            rtt_putc(c);
            continue;
        }
        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt++ - '0');
        }
        switch (*fmt++) {
        case 'd': {
            int v = va_arg(ap, int);
            if (v < 0) {
                rtt_putc('-');
                v = -v;
            }
            emit_u((unsigned)v, 10, width, pad);
            break;
        }
        case 'u': emit_u(va_arg(ap, unsigned), 10, width, pad); break;
        case 'x': emit_u(va_arg(ap, unsigned), 16, width, pad); break;
        case 'c': rtt_putc((char)va_arg(ap, int)); break;
        case 's': rtt_puts(va_arg(ap, const char *)); break;
        case '%': rtt_putc('%'); break;
        default: break;
        }
    }
    va_end(ap);
}
