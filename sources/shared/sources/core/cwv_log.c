/* cwv_log.c - see the header. */
#include "cwv_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "cwv_platform.h"

static char g_log_path[1024];
static int g_log_open;

int cwv_log_open(const char *dir) {
    if (!dir || !*dir) return -1;
    snprintf(g_log_path, sizeof(g_log_path), "%s/CWV.log", dir);
    /* cwv_file_write_all with an empty body creates/truncates the file, which
     * is also the cheapest way to find out whether the directory is writable. */
    if (cwv_file_write_all(g_log_path, "", 0) != 0) {
        g_log_path[0] = '\0';
        g_log_open = 0;
        return -1;
    }
    g_log_open = 1;
    return 0;
}

const char *cwv_log_path(void) {
    return g_log_open ? g_log_path : "";
}

void cwv_log_write(const char *fmt, ...) {
    char line[768];
    va_list ap;
    int len;

    if (!fmt) return;
    va_start(ap, fmt);
    len = vsnprintf(line, sizeof(line) - 2, fmt, ap);
    va_end(ap);
    if (len < 0) return;
    if (len > (int)sizeof(line) - 3) len = (int)sizeof(line) - 3;
    line[len++] = '\n';
    line[len] = '\0';

    if (g_log_open) (void)cwv_file_append(g_log_path, line, (size_t)len);
    /* Echo to the terminal: on desktop that is where a developer looks first,
     * and on console builds stderr goes to the emulator's log. */
    fputs(line, stderr);
}

void cwv_log_console(const char *level, const char *text) {
    if (!level || !text) return;
    /* Hints and plain logs are the page's business; errors and warnings are
     * what a bug report needs, and keeping the log short keeps it readable. */
    if (strcmp(level, "error") != 0 && strcmp(level, "warn") != 0) return;
    cwv_log_write("console.%s: %s", level, text);
}
