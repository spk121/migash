
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <errno.h>
#include <locale.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#ifdef MIGA_POSIX_API
#include <unistd.h>
#endif
#ifdef MIGA_UCRT_API
#include <direct.h> /* _getcwd */
#endif

#include <fcntl.h>
#include <stdio.h>
#include "lib.h"

#include "miga/string_t.h"
#include "logging.h"

static inline uint8_t ascii_tolower(uint8_t c)
{
    return (c >= 'A' && c <= 'Z') ? (c + 32) : c;
}

/* ASCII-only case-insensitive string comparison (full strings) */
int ascii_strcasecmp(const char *s1, const char *s2)
{
    if (s1 == s2)
        return 0;

    while (*s1 && *s2)
    {
        uint8_t c1 = ascii_tolower((uint8_t)*s1++);
        uint8_t c2 = ascii_tolower((uint8_t)*s2++);

        if (c1 != c2)
        {
            return (int)c1 - (int)c2;
        }
    }

    /* One string ended; check the other */
    uint8_t c1 = ascii_tolower((uint8_t)*s1);
    uint8_t c2 = ascii_tolower((uint8_t)*s2);

    return (int)c1 - (int)c2;
}

/* ASCII-only case-insensitive string comparison (up to n bytes) */
int ascii_strncasecmp(const char *s1, const char *s2, int n)
{
    if (n == 0 || s1 == s2)
        return 0;

    while (n-- > 0 && *s1 && *s2)
    {
        uint8_t c1 = ascii_tolower((uint8_t)*s1++);
        uint8_t c2 = ascii_tolower((uint8_t)*s2++);
        if (c1 != c2)
        {
            return (int)c1 - (int)c2;
        }
    }

    if (n <= 0)
        return 0; // n exhausted without mismatch

    /* If n still > 0, compare next chars (or '\0' if end reached) */
    uint8_t c1 = ascii_tolower((uint8_t)*s1);
    uint8_t c2 = ascii_tolower((uint8_t)*s2);

    return (int)c1 - (int)c2;
}

#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L || defined(_MSC_VER)
/* Securely zero out memory to prevent compiler optimization */
void memset_explicit(void *dest, int ch, size_t count)
{
    if (count == 0) {
        return;
    }
    volatile unsigned char *p = (volatile unsigned char *)dest;
    unsigned char val = (unsigned char)ch;  /* Truncate to byte as per memset behavior */
    for (size_t i = 0; i < count; ++i) {
        p[i] = val;
    }
}
#endif

/* ============================================================================
 * Locale support
 * ============================================================================
 */

/**
 * Initialize locale for the shell
 *
 * Sets locale from environment. This respects LC_ALL, LC_COLLATE, LANG, etc.
 * according to standard locale precedence rules.
 *
 * On all platforms (POSIX, UCRT, ISO C), setlocale(LC_ALL, "") reads locale
 * settings from the environment.
 */
void lib_setlocale(void)
{
    /* Set locale from environment variables (LC_ALL, LC_COLLATE, LANG, etc.) */
    setlocale(LC_ALL, "");
}

/**
 * Locale-aware string comparison using LC_COLLATE
 *
 * Uses strcoll() which is available on all three APIs (POSIX, UCRT, ISO C).
 * The comparison respects the current LC_COLLATE locale setting.
 *
 * Note: On Windows (UCRT), strcoll() may not handle multibyte UTF-8 characters
 * properly. This is a known limitation of the Windows C runtime. For proper
 * UTF-8 support on Windows, one would need to convert to wide characters and
 * use wcscoll(), but that adds significant complexity.
 */
int lib_strcoll(const char *s1, const char *s2)
{
    /* strcoll() is available on all three APIs: POSIX, UCRT, and ISO C */
    return strcoll(s1, s2);
}

/* ============================================================================
 * Quoting support for POSIX shell 'set' builtin
 * ============================================================================
 */

/**
 * Check if a character needs to be backslash-escaped
 */
static bool needs_backslash_escape(char c)
{
    switch (c) {
        case '|': case '&': case ';': case '<': case '>': case '(':
        case ')': case '$': case '`': case '\\': case '"': case '\'':
        case ' ': case '\t': case '\n': case '*': case '?': case '[':
        case ']': case '#': case '~': case '{': case '}':
            return true;
        default:
            return false;
    }
}

/**
 * Quote using backslash escaping
 * Returns a new string_t with the quoted value
 */
static string_t *quote_backslash(const string_t *value)
{
    string_t *quoted = string_create();

    const char *data = string_cstr(value);
    int len = string_length(value);

    for (int i = 0; i < len; i++) {
        char c = data[i];
        if (needs_backslash_escape(c)) {
            string_append_char(quoted, '\\');
        }
        string_append_char(quoted, c);
    }

    return quoted;
}

/**
 * Check if value can be safely single-quoted
 * (must not contain single quotes)
 */
static bool can_single_quote(const string_t *value)
{
    return string_find_cstr(value, "'") == -1;
}

/**
 * Quote using single quotes (no escaping needed inside)
 * Returns a new string_t with the quoted value: 'value'
 */
static string_t *quote_single(const string_t *value)
{
    string_t *quoted = string_create();
    string_append_char(quoted, '\'');
    string_append(quoted, value);
    string_append_char(quoted, '\'');
    return quoted;
}

/**
 * Check if value can be safely double-quoted
 * (must not contain unescaped double quotes)
 */
static bool can_double_quote(const string_t *value)
{
    return string_find_cstr(value, "\"") == -1;
}

/**
 * Quote using double quotes
 * Backslash-escape $, `, and \ within double quotes
 * Returns a new string_t with the quoted value: "value"
 */
static string_t *quote_double(const string_t *value)
{
    string_t *quoted = string_create();
    string_append_char(quoted, '"');

    const char *data = string_cstr(value);
    int len = string_length(value);

    for (int i = 0; i < len; i++) {
        char c = data[i];
        if (c == '$' || c == '`' || c == '\\') {
            string_append_char(quoted, '\\');
        }
        string_append_char(quoted, c);
    }

    string_append_char(quoted, '"');
    return quoted;
}

/**
 * Quote a shell variable for the 'set' builtin
 *
 * Creates a string representation suitable for the POSIX shell 'set' builtin.
 * Tries three different quoting strategies and returns the shortest result.
 */
string_t *lib_quote(const string_t *key, const string_t *value)
{
    string_t *result = string_create();

    // Start with key=
    string_append(result, key);
    string_append_char(result, '=');

    // Generate the three quoting methods
    string_t *repr1 = quote_backslash(value);  // Backslash quoting
    string_t *repr2 = NULL;                     // Double quoting (if possible)
    string_t *repr3 = NULL;                     // Single quoting (if possible)

    if (can_double_quote(value)) {
        repr2 = quote_double(value);
    }

    if (can_single_quote(value)) {
        repr3 = quote_single(value);
    }

    // Find the shortest representation
    string_t *shortest = repr1;
    int shortest_len = string_length(repr1);

    if (repr2 != NULL) {
        int len2 = string_length(repr2);
        if (len2 < shortest_len) {
            shortest = repr2;
            shortest_len = len2;
        }
    }

    if (repr3 != NULL) {
        int len3 = string_length(repr3);
        if (len3 < shortest_len) {
            shortest = repr3;
            shortest_len = len3;
        }
    }

    // Append the shortest representation to result
    string_append(result, shortest);

    // Clean up temporary strings
    string_destroy(&repr1);
    if (repr2 != NULL) {
        string_destroy(&repr2);
    }
    if (repr3 != NULL) {
        string_destroy(&repr3);
    }

    return result;
}

string_t *lib_getcwd(void)
{
    const int TOO_BIG_BUFFER_SIZE = 1024 * 1024; // 1 MiB sanity limit to prevent infinite loop

    string_t *cwd = string_create();
    char *result = NULL;
    while (true)
    {
#ifdef MIGA_POSIX_API
        result = getcwd(string_data(cwd), string_capacity(cwd));
#elifdef MIGA_UCRT_API
        result = _getcwd(string_data(cwd), string_capacity(cwd));
#else /* ISO C fallback */
        string_set_cstr(cwd, ".");
        result = string_data(cwd);
#endif
        if (!result && errno == ERANGE && string_capacity(cwd) < TOO_BIG_BUFFER_SIZE)
        {
            string_reserve(cwd, string_capacity(cwd) * 2);
            continue;
        }
        break;
    }
    if (!result)
    {
        log_error("Failed to get current working directory: %s", strerror(errno));
        // Just in case we got here from some sort of huge error, also shrink the capacity.
        string_set_cstr(cwd, ".");
        string_shrink_to_fit(cwd);
    }
    else
    {
        cwd->length = (int)strlen(result);
    }
    return cwd;
}

FILE *lib_fopen_script(const char *path)
{
    if (!path)
        return NULL;
#ifdef MIGA_POSIX_API
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return NULL;
    int hi = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    if (hi >= 0)
    {
        close(fd);
        fd = hi;
    }
    FILE *fp = fdopen(fd, "r");
    if (!fp)
    {
        int saved = errno;
        close(fd);
        errno = saved;
    }
    return fp;
#else
    return fopen(path, "r");
#endif
}

static bool system_argument_is_plain(const char *w, bool for_cmd_exe)
{
    if (*w == '\0')
        return false;
    for (const char *p = w; *p; p++)
    {
        bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                     (*p >= '0' && *p <= '9') || *p == '/' || *p == '.' || *p == '_' ||
                     *p == '-' || *p == '+' || *p == ':' || *p == '=' || *p == ',' || *p == '@';
        /* cmd.exe expands %name% even outside quotes */
        if (!for_cmd_exe && *p == '%')
            plain = true;
        if (!plain)
            return false;
    }
    return true;
}

/* The form the Microsoft C runtime's argv parser turns back into the word:
 * "..." with n backslashes before a quote written as 2n+1 backslashes, and
 * n backslashes at the end as 2n. */
static void append_crt_quoted(string_t *out, const char *w)
{
    string_append_char(out, '"');
    for (const char *p = w; *p;)
    {
        size_t backslashes = 0;
        while (*p == '\\')
        {
            backslashes++;
            p++;
        }
        if (*p == '\0')
        {
            for (size_t k = 0; k < backslashes * 2; k++)
                string_append_char(out, '\\');
            break;
        }
        if (*p == '"')
        {
            for (size_t k = 0; k < backslashes * 2 + 1; k++)
                string_append_char(out, '\\');
            string_append_char(out, '"');
        }
        else
        {
            for (size_t k = 0; k < backslashes; k++)
                string_append_char(out, '\\');
            string_append_char(out, *p);
        }
        p++;
    }
    string_append_char(out, '"');
}

void lib_append_crt_argument(string_t *cmdline, const string_t *word)
{
    const char *w = string_cstr(word);
    if (system_argument_is_plain(w, true))
    {
        string_append(cmdline, word);
        return;
    }
    append_crt_quoted(cmdline, w);
}

bool lib_has_cmd_exe_metachar(const string_t *word)
{
    return strpbrk(string_cstr(word), "()%!^\"<>&|") != NULL;
}

bool lib_is_batch_file(const char *path)
{
    if (!path)
        return false;
    const char *dot = strrchr(path, '.');
    if (!dot)
        return false;
    for (const char *p = dot + 1; *p; p++)
        if (*p == '/' || *p == '\\')
            return false; /* the dot belongs to a directory name */
    const char *ext = dot + 1;
    return ((ext[0] == 'b' || ext[0] == 'B') && (ext[1] == 'a' || ext[1] == 'A') &&
            (ext[2] == 't' || ext[2] == 'T') && ext[3] == '\0') ||
           ((ext[0] == 'c' || ext[0] == 'C') && (ext[1] == 'm' || ext[1] == 'M') &&
            (ext[2] == 'd' || ext[2] == 'D') && ext[3] == '\0');
}

void lib_append_system_argument(string_t *cmdline, const string_t *word, bool for_cmd_exe)
{
    const char *w = string_cstr(word);
    if (system_argument_is_plain(w, for_cmd_exe))
    {
        string_append(cmdline, word);
        return;
    }

    if (!for_cmd_exe)
    {
        string_append_char(cmdline, '\'');
        for (const char *p = w; *p; p++)
        {
            if (*p == '\'')
                string_append_cstr(cmdline, "'\\''");
            else
                string_append_char(cmdline, *p);
        }
        string_append_char(cmdline, '\'');
        return;
    }

    /* Step 1: the runtime's form. Step 2: cmd.exe reads the line before the
     * program does and knows nothing of backslashes: it toggles quoting at
     * every ", expands %name% and runs what follows & | < > ( ). A caret
     * before each of those (and before the quotes, so that cmd.exe never
     * enters its own quoted mode) makes it pass the character through. */
    string_t *crt = string_create();
    append_crt_quoted(crt, w);
    for (int i = 0; i < string_length(crt); i++)
    {
        char c = string_at(crt, i);
        if (strchr("()%!^\"<>&|", c) != NULL)
            string_append_char(cmdline, '^');
        string_append_char(cmdline, c);
    }
    string_destroy(&crt);
}

const char *lib_default_ps1(void)
{
#ifdef MIGA_POSIX_API
    if (geteuid() == 0)
        return "# ";
#endif
    return "$ ";
}

const char *lib_default_path(char *buf, size_t size)
{
#ifdef MIGA_POSIX_API
    size_t n = confstr(_CS_PATH, buf, size);
    if (n > 0 && n <= size)
        return buf;
#endif
    snprintf(buf, size, "%s", "/bin:/usr/bin");
    return buf;
}
