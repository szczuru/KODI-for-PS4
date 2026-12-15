/*
 * Private 2-byte wchar_t helpers for the Orbis CPython build.
 *
 * Kodi's C++ is compiled with 4-byte wchar_t and scripts/patch-libc-wchar.sh
 * replaced the wide functions in libc.a with 4-byte versions.  CPython is
 * compiled with -fshort-wchar (2-byte wchar_t) to match the Orbis C ABI, so
 * its calls to the libc wide/string functions must not resolve to the patched
 * 4-byte versions.  build-python-ps4.sh renames those calls to the _Py_ps4_*
 * names below; they are unique and do not collide with Kodi's libc symbols.
 *
 * The first group (wcslen/wmem*) was the original getpath fix.  The second
 * group covers the locale/string conversions used while CPython builds
 * sys.path, imports encodings and executes an add-on; leaving those at 4
 * bytes overflows the 2-byte buffers and corrupts the heap (SIGSEGV inside
 * malloc, 2026-11-30).
 */
#undef wcslen
#undef wmemcpy
#undef wmemmove
#undef wmemset
#undef wmemcmp
#undef wmemchr
#undef wcscpy
#undef wcsncpy
#undef wcscmp
#undef wcsncmp
#undef wcschr
#undef wcsrchr
#undef wcstok
#undef wcstol
#undef wcscoll
#undef wcsxfrm
#undef wcsftime
#undef mbrtowc
#undef mbsrtowcs
#undef wcrtomb
#undef wcsrtombs
#undef mbstowcs
#undef wcstombs
#undef mbrlen
#undef mbsinit

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

size_t _Py_ps4_wcslen(const wchar_t *s) {
    const wchar_t *p = s;
    while (*p)
        p++;
    return (size_t)(p - s);
}

wchar_t *_Py_ps4_wmemcpy(wchar_t *dst, const wchar_t *src, size_t n) {
    wchar_t *out = dst;
    while (n--)
        *dst++ = *src++;
    return out;
}

wchar_t *_Py_ps4_wmemmove(wchar_t *dst, const wchar_t *src, size_t n) {
    if (dst < src) {
        for (size_t i = 0; i < n; i++)
            dst[i] = src[i];
    } else if (dst > src) {
        for (size_t i = n; i > 0; i--)
            dst[i - 1] = src[i - 1];
    }
    return dst;
}

wchar_t *_Py_ps4_wmemset(wchar_t *s, wchar_t c, size_t n) {
    wchar_t *out = s;
    while (n--)
        *s++ = c;
    return out;
}

int _Py_ps4_wmemcmp(const wchar_t *a, const wchar_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

wchar_t *_Py_ps4_wmemchr(const wchar_t *s, wchar_t c, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == c)
            return (wchar_t *)&s[i];
    }
    return NULL;
}

wchar_t *_Py_ps4_wcscpy(wchar_t *dst, const wchar_t *src) {
    wchar_t *out = dst;
    while ((*dst++ = *src++))
        ;
    return out;
}

wchar_t *_Py_ps4_wcsncpy(wchar_t *dst, const wchar_t *src, size_t n) {
    wchar_t *out = dst;
    while (n && *src) {
        *dst++ = *src++;
        n--;
    }
    while (n--)
        *dst++ = 0;
    return out;
}

int _Py_ps4_wcscmp(const wchar_t *a, const wchar_t *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned)*a - (int)(unsigned)*b;
}

int _Py_ps4_wcsncmp(const wchar_t *a, const wchar_t *b, size_t n) {
    while (n && *a && *a == *b) {
        a++;
        b++;
        n--;
    }
    if (n == 0)
        return 0;
    return (int)(unsigned)*a - (int)(unsigned)*b;
}

wchar_t *_Py_ps4_wcschr(const wchar_t *s, wchar_t c) {
    while (*s) {
        if (*s == c)
            return (wchar_t *)s;
        s++;
    }
    return c == 0 ? (wchar_t *)s : NULL;
}

wchar_t *_Py_ps4_wcsrchr(const wchar_t *s, wchar_t c) {
    const wchar_t *last = NULL;
    while (*s) {
        if (*s == c)
            last = s;
        s++;
    }
    if (c == 0)
        return (wchar_t *)s;
    return (wchar_t *)last;
}

static int _ps4_is_delim(wchar_t c, const wchar_t *delim) {
    while (*delim) {
        if (*delim++ == c)
            return 1;
    }
    return 0;
}

wchar_t *_Py_ps4_wcstok(wchar_t *s, const wchar_t *delim, wchar_t **save) {
    wchar_t *p = s ? s : (save ? *save : NULL);
    if (!p)
        return NULL;
    while (*p && _ps4_is_delim(*p, delim))
        p++;
    if (!*p) {
        if (save)
            *save = p;
        return NULL;
    }
    wchar_t *token = p;
    while (*p && !_ps4_is_delim(*p, delim))
        p++;
    if (*p)
        *p++ = 0;
    if (save)
        *save = p;
    return token;
}

long _Py_ps4_wcstol(const wchar_t *s, wchar_t **end, int base) {
    char buf[128];
    size_t i = 0;
    if (s) {
        while (s[i] && i + 1 < sizeof(buf)) {
            buf[i] = (char)(s[i] < 128 ? s[i] : '?');
            i++;
        }
    }
    buf[i] = 0;
    char *parse_end = NULL;
    long value = strtol(buf, &parse_end, base);
    if (end)
        *end = s ? (wchar_t *)(s + (parse_end ? (parse_end - buf) : 0)) : (wchar_t *)0;
    return value;
}

int _Py_ps4_wcscoll(const wchar_t *a, const wchar_t *b) {
    return _Py_ps4_wcscmp(a, b);
}

size_t _Py_ps4_wcsxfrm(wchar_t *dst, const wchar_t *src, size_t n) {
    size_t len = _Py_ps4_wcslen(src);
    if (dst && n) {
        size_t copy = len < n - 1 ? len : n - 1;
        for (size_t i = 0; i < copy; i++)
            dst[i] = src[i];
        dst[copy] = 0;
    }
    return len;
}

/* Decode one UTF-8 sequence into the 2-byte wchar_t.  The PS4 locale is
 * UTF-8 in practice; non-BMP code points are replaced by U+FFFD because a
 * single 2-byte wchar_t cannot represent a surrogate pair. */
size_t _Py_ps4_mbrtowc(wchar_t *pwc, const char *s, size_t n, mbstate_t *ps) {
    (void)ps;
    if (!s)
        return 0;
    if (n == 0)
        return (size_t)-2;
    const unsigned char c = (unsigned char)s[0];
    if (c == 0) {
        if (pwc)
            *pwc = 0;
        return 0;
    }
    uint32_t cp;
    size_t len;
    if (c < 0x80) {
        cp = c;
        len = 1;
    } else if ((c & 0xE0) == 0xC0) {
        cp = c & 0x1F;
        len = 2;
    } else if ((c & 0xF0) == 0xE0) {
        cp = c & 0x0F;
        len = 3;
    } else if ((c & 0xF8) == 0xF0) {
        cp = c & 0x07;
        len = 4;
    } else {
        return (size_t)-1;
    }
    if (n < len)
        return (size_t)-2;
    for (size_t i = 1; i < len; i++) {
        if ((s[i] & 0xC0) != 0x80)
            return (size_t)-1;
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    if (pwc)
        *pwc = (wchar_t)(cp > 0xFFFF ? 0xFFFD : cp);
    return len;
}

size_t _Py_ps4_wcrtomb(char *s, wchar_t wc, mbstate_t *ps) {
    (void)ps;
    const uint32_t cp = (uint16_t)wc;
    if (!s)
        return 1;
    if (cp < 0x80) {
        s[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        s[0] = (char)(0xC0 | (cp >> 6));
        s[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    s[0] = (char)(0xE0 | (cp >> 12));
    s[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    s[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

size_t _Py_ps4_mbrlen(const char *s, size_t n, mbstate_t *ps) {
    return _Py_ps4_mbrtowc(NULL, s, n, ps);
}

int _Py_ps4_mbsinit(const mbstate_t *ps) {
    (void)ps;
    return 1;
}

size_t _Py_ps4_mbsrtowcs(wchar_t *dst, const char **src, size_t len,
                         mbstate_t *ps) {
    if (!src || !*src)
        return 0;
    const char *s = *src;
    size_t count = 0;
    while (*s) {
        wchar_t wc = 0;
        const size_t r = _Py_ps4_mbrtowc(&wc, s, 4, ps);
        if (r == (size_t)-1 || r == (size_t)-2) {
            *src = s;
            return (size_t)-1;
        }
        if (r == 0)
            break;
        if (dst) {
            if (count >= len)
                break;
            dst[count] = wc;
        }
        count++;
        s += r;
    }
    if (dst && count < len)
        dst[count] = 0;
    *src = s;
    return count;
}

size_t _Py_ps4_wcsrtombs(char *dst, const wchar_t **src, size_t len,
                         mbstate_t *ps) {
    if (!src || !*src)
        return 0;
    const wchar_t *s = *src;
    size_t count = 0;
    while (*s) {
        char buf[4];
        const size_t r = _Py_ps4_wcrtomb(buf, *s, ps);
        if (r == (size_t)-1) {
            *src = s;
            return (size_t)-1;
        }
        if (dst) {
            if (count + r > len)
                break;
            memcpy(dst + count, buf, r);
        }
        count += r;
        s++;
    }
    if (dst && count < len)
        dst[count] = 0;
    *src = s;
    return count;
}

size_t _Py_ps4_mbstowcs(wchar_t *dst, const char *src, size_t n) {
    if (!src)
        return 0;
    mbstate_t state;
    memset(&state, 0, sizeof(state));
    const char *s = src;
    return _Py_ps4_mbsrtowcs(dst, &s, n, &state);
}

size_t _Py_ps4_wcstombs(char *dst, const wchar_t *src, size_t n) {
    if (!src)
        return 0;
    mbstate_t state;
    memset(&state, 0, sizeof(state));
    const wchar_t *s = src;
    return _Py_ps4_wcsrtombs(dst, &s, n, &state);
}

size_t _Py_ps4_wcsftime(wchar_t *dst, size_t max, const wchar_t *format,
                        const struct tm *tm) {
    if (!dst || !format || !tm || max == 0)
        return 0;

    char fmt[1024];
    size_t n = 0;
    for (size_t i = 0; format[i] && n + 4 < sizeof(fmt); i++) {
        uint32_t cp = (uint16_t)format[i];
        if (cp < 0x80) {
            fmt[n++] = (char)cp;
        } else if (cp < 0x800) {
            fmt[n++] = (char)(0xC0 | (cp >> 6));
            fmt[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            fmt[n++] = (char)(0xE0 | (cp >> 12));
            fmt[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            fmt[n++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    fmt[n] = 0;

    char out[2048];
    const size_t written = strftime(out, sizeof(out), fmt, tm);
    if (written == 0)
        return 0;

    const size_t wide = _Py_ps4_mbstowcs(dst, out, max - 1);
    if (wide == (size_t)-1)
        return 0;
    dst[wide] = 0;
    return wide;
}
