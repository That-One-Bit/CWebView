/* cwv_log.h - the per-app runtime log, shared by every port.
 *
 * Each port opens the log once at boot with the directory its app lives in;
 * after that anything can append a line.  The Windows port has written
 * CWV.log next to the .exe since the beginning; this moves that behaviour into
 * the core so the other ports behave the same and so the page's own console
 * (console.error, thrown exceptions) reaches the same file instead of only a
 * screen the user has to be watching.
 *
 * Nothing here is required: a port that never calls cwv_log_open() simply has
 * no log, and every write becomes a no-op.
 */
#ifndef CWV_LOG_H
#define CWV_LOG_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Open (create/truncate) <dir>/CWV.log.  Returns 0 on success, -1 when the
 * directory is not writable.  Safe to call once per run. */
int  cwv_log_open(const char *dir);

/* Append one formatted line, with a trailing newline.  Lines are also echoed
 * to stderr so a terminal run shows them without opening the file. */
void cwv_log_write(const char *fmt, ...);

/* Append one page-console line as "console.<level>: <text>".  The engine calls
 * this for everything the page logs, so a build with no visible console still
 * has a record.  Silently ignores levels the log does not want (see the .c). */
void cwv_log_console(const char *level, const char *text);

/* The open log's path, or "" when no log is open (for status screens). */
const char *cwv_log_path(void);

#ifdef __cplusplus
}
#endif

#endif /* CWV_LOG_H */
