// Minimal freestanding libc + ESP8266 heap/os_* shims for Wi-Fi/PHY static archives
// Allows linking Espressif ESP8266_RTOS_SDK v3.4 Call0 libraries under -nostdlib.

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

extern void    *wifi_heap_malloc(size_t size);
extern void    *wifi_heap_calloc(size_t nmemb, size_t size);
extern void    *wifi_heap_realloc(void *ptr, size_t size);
extern void     wifi_heap_free(void *ptr);
extern uint32_t wifi_heap_free_bytes(void);
extern void     bsp_uart_puts(const char *s);

void *malloc(size_t size)                 { return wifi_heap_malloc(size); }
void *calloc(size_t n, size_t s)          { return wifi_heap_calloc(n, s); }
void *realloc(void *p, size_t s)          { return wifi_heap_realloc(p, s); }
void  free(void *p)                       { wifi_heap_free(p); }
void *os_malloc(size_t size)              { return wifi_heap_malloc(size); }
void *os_zalloc(size_t size)              { return wifi_heap_calloc(1, size); }
void *os_calloc(size_t n, size_t s)       { return wifi_heap_calloc(n, s); }
void *os_realloc(void *p, size_t s)       { return wifi_heap_realloc(p, s); }
void  os_free(void *p)                    { wifi_heap_free(p); }
void *heap_caps_malloc(size_t s, uint32_t c)            { (void)c; return wifi_heap_malloc(s); }
void *heap_caps_calloc(size_t n, size_t s, uint32_t c)  { (void)c; return wifi_heap_calloc(n, s); }
void *heap_caps_zalloc(size_t s, uint32_t c)            { (void)c; return wifi_heap_calloc(1, s); }
void *heap_caps_realloc(void *p, size_t s, uint32_t c)  { (void)c; return wifi_heap_realloc(p, s); }
void  heap_caps_free(void *p)                           { wifi_heap_free(p); }
void *_heap_caps_malloc(size_t s, uint32_t c, const char *f, size_t l) { (void)c; (void)f; (void)l; return wifi_heap_malloc(s); }
void *_heap_caps_zalloc(size_t s, uint32_t c, const char *f, size_t l) { (void)c; (void)f; (void)l; return wifi_heap_calloc(1, s); }
void  _heap_caps_free(void *p, const char *f, size_t l)                { (void)f; (void)l; wifi_heap_free(p); }
size_t heap_caps_get_free_size(uint32_t c)              { (void)c; return (size_t)wifi_heap_free_bytes(); }
__attribute__((section(".iram0.text")))
size_t heap_caps_get_dram_free_size(void)               { return (size_t)wifi_heap_free_bytes(); }
uint32_t esp_get_free_heap_size(void)                   { return wifi_heap_free_bytes(); }
uint32_t esp_get_minimum_free_heap_size(void)           { return wifi_heap_free_bytes(); }

__attribute__((section(".iram0.text"), always_inline))
static inline void write_byte_safe(uint8_t *d, uint8_t v) {
    uintptr_t addr = (uintptr_t)d;
    if (addr < 0x3FFE8000U || addr >= 0x40000000U) {
        volatile uint32_t *w = (volatile uint32_t *)(addr & ~(uintptr_t)3U);
        uint32_t sh = (uint32_t)(addr & 3U) * 8U;
        *w = (*w & ~(0xFFU << sh)) | ((uint32_t)v << sh);
    } else {
        *d = v;
    }
}

__attribute__((section(".iram0.text"), always_inline))
static inline uint8_t read_byte_safe(const uint8_t *s) {
    uintptr_t addr = (uintptr_t)s;
    if (addr < 0x3FFE8000U || addr >= 0x40000000U) {
        const volatile uint32_t *w = (const volatile uint32_t *)(addr & ~(uintptr_t)3U);
        uint32_t sh = (uint32_t)(addr & 3U) * 8U;
        return (uint8_t)((*w >> sh) & 0xFFU);
    }
    return *s;
}

__attribute__((section(".iram0.text")))
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n > 0U && (((uintptr_t)d & 3U) != 0U)) {
        write_byte_safe(d++, read_byte_safe(s++));
        n--;
    }
    if (n >= 4U) {
        volatile uint32_t *dw = (volatile uint32_t *)d;
        if (((uintptr_t)s & 3U) == 0U) {
            const uint32_t *sw = (const uint32_t *)s;
            while (n >= 4U) {
                *dw++ = *sw++;
                n -= 4U;
            }
            s = (const uint8_t *)sw;
        } else if ((uintptr_t)s >= 0x40000000U || (uintptr_t)s < 0x3FFE8000U) {
            while (n >= 4U) {
                uint32_t w = (uint32_t)read_byte_safe(s) |
                             ((uint32_t)read_byte_safe(s + 1) << 8) |
                             ((uint32_t)read_byte_safe(s + 2) << 16) |
                             ((uint32_t)read_byte_safe(s + 3) << 24);
                *dw++ = w;
                s += 4;
                n -= 4U;
            }
        } else {
            while (n >= 4U) {
                uint32_t w = (uint32_t)s[0] | ((uint32_t)s[1] << 8) |
                             ((uint32_t)s[2] << 16) | ((uint32_t)s[3] << 24);
                *dw++ = w;
                s += 4;
                n -= 4U;
            }
        }
        d = (uint8_t *)dw;
    }
    while (n--) {
        write_byte_safe(d++, read_byte_safe(s++));
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

__attribute__((section(".iram0.text")))
void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint8_t b = (uint8_t)c;
    if (((uintptr_t)d & 3U) == 0U && n >= 4U) {
        uint32_t w = (uint32_t)b | ((uint32_t)b << 8) | ((uint32_t)b << 16) | ((uint32_t)b << 24);
        volatile uint32_t *dw = (volatile uint32_t *)d;
        while (n >= 4U) {
            *dw++ = w;
            n -= 4U;
        }
        d = (uint8_t *)dw;
    }
    while (n--) *d++ = b;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *p = (const uint8_t *)a;
    const uint8_t *q = (const uint8_t *)b;
    while (n--) {
        if (*p != *q) return (int)*p - (int)*q;
        p++;
        q++;
    }
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

size_t strnlen(const char *s, size_t maxlen) {
    size_t n = 0;
    while (s && n < maxlen && s[n]) n++;
    return n;
}

char *strcpy(char *dst, const char *src) {
    char *r = dst;
    while ((*dst++ = *src++) != '\0') {}
    return r;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

int strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n--) {
        if (*a != *b) return (int)(unsigned char)*a - (int)(unsigned char)*b;
        if (*a == '\0') return 0;
        a++; b++;
    }
    return 0;
}

char *strchr(const char *s, int c) {
    while (*s) {
        if (*s == (char)c) return (char *)s;
        s++;
    }
    return (c == '\0') ? (char *)s : NULL;
}

char *strstr(const char *hay, const char *needle) {
    if (!*needle) return (char *)hay;
    size_t nlen = strlen(needle);
    while (*hay) {
        if (strncmp(hay, needle, nlen) == 0) return (char *)hay;
        hay++;
    }
    return NULL;
}

void bzero(void *s, size_t n) { memset(s, 0, n); }
int bcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

static void fmt_putc(char *buf, size_t cap, size_t *pos, char c) {
    if (buf && cap > 0 && *pos + 1 < cap) buf[*pos] = c;
    (*pos)++;
}

static void fmt_uint(char *buf, size_t cap, size_t *pos, uint32_t v, int base, int upper, int width, char pad) {
    char tmp[16];
    int n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < 15) {
            tmp[n++] = digits[v % (uint32_t)base];
            v /= (uint32_t)base;
        }
    }
    while (n < width) { fmt_putc(buf, cap, pos, pad); width--; }
    while (n > 0) fmt_putc(buf, cap, pos, tmp[--n]);
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    size_t pos = 0;
    while (fmt && *fmt) {
        if (*fmt != '%') { fmt_putc(buf, cap, &pos, *fmt++); continue; }
        fmt++;
        char pad = ' ';
        int width = 0;
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt++ - '0'); }
        while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h') fmt++;
        switch (*fmt) {
        case 'd': case 'i': {
            int32_t v = va_arg(ap, int32_t);
            if (v < 0) { fmt_putc(buf, cap, &pos, '-'); fmt_uint(buf, cap, &pos, (uint32_t)(-v), 10, 0, width > 0 ? width - 1 : 0, pad); }
            else fmt_uint(buf, cap, &pos, (uint32_t)v, 10, 0, width, pad);
            break;
        }
        case 'u': fmt_uint(buf, cap, &pos, va_arg(ap, uint32_t), 10, 0, width, pad); break;
        case 'x': fmt_uint(buf, cap, &pos, va_arg(ap, uint32_t), 16, 0, width, pad); break;
        case 'X': fmt_uint(buf, cap, &pos, va_arg(ap, uint32_t), 16, 1, width, pad); break;
        case 'p': fmt_putc(buf, cap, &pos, '0'); fmt_putc(buf, cap, &pos, 'x'); fmt_uint(buf, cap, &pos, (uint32_t)(uintptr_t)va_arg(ap, void *), 16, 0, 8, '0'); break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            while (*s) fmt_putc(buf, cap, &pos, *s++);
            break;
        }
        case 'c': fmt_putc(buf, cap, &pos, (char)va_arg(ap, int)); break;
        case '%': fmt_putc(buf, cap, &pos, '%'); break;
        default: break;
        }
        if (*fmt) fmt++;
    }
    if (buf && cap > 0) buf[pos < cap ? pos : cap - 1] = '\0';
    return (int)pos;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, 256, fmt, ap);
    va_end(ap);
    return r;
}

extern void bsp_uart_puts(const char *s);

int ets_printf(const char *fmt, ...) {
    if (!fmt) return 0;
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    bsp_uart_puts(buf);
    return r;
}
int printf(const char *fmt, ...) {
    if (!fmt) return 0;
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    bsp_uart_puts(buf);
    return r;
}
int puts(const char *s)              { bsp_uart_puts(s); bsp_uart_puts("\n"); return 0; }
int putchar(int c)                   { char s[2] = { (char)c, '\0' }; bsp_uart_puts(s); return c; }
void abort(void)                     { bsp_uart_puts("[ESP8266] abort()!\n"); while (1) { __asm__ volatile ("waiti 0"); } }
void __assert_func(const char *f, int l, const char *fn, const char *e) {
    (void)f; (void)l; (void)fn; (void)e;
    bsp_uart_puts("[ESP8266] assert failed!\n");
    abort();
}
