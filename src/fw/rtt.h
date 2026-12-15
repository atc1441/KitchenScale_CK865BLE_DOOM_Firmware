/* SEGGER RTT: a console over SWD, so the firmware can be driven and observed
 * without touching the device. */
#ifndef RTT_H
#define RTT_H
#include <stdint.h>

void rtt_init(void);
void rtt_putc(char c);
void rtt_write(const void *data, uint32_t len);
void rtt_puts(const char *s);
void rtt_printf(const char *fmt, ...);
int  rtt_getc(void);              /* -1 when nothing is waiting */
/* Raw binary channel 1: used to ship framebuffers back to the host. */
void rtt_bin(const void *data, uint32_t len);

#endif
