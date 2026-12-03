/*
 * Private 2-byte wchar_t helpers for the Orbis CPython build.
 *
 * Kodi's C++ is compiled with 4-byte wchar_t and scripts/patch-libc-wchar.sh
 * replaced the wide functions in libc.a with 4-byte versions.  CPython is
 * compiled with -fshort-wchar (2-byte wchar_t) to match the Orbis C ABI, so
 * its calls to wcslen/wmem* must not resolve to the patched 4-byte libc
 * versions.  build-python-ps4.sh renames those calls to the _Py_ps4_* names
 * below; they are unique and do not collide with Kodi's libc symbols.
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

#include <stddef.h>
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

