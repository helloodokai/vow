/* vow_win.h - Windows (MinGW-w64) made to look like the little POSIX the runtime uses.
   Each stand-in does what the runtime needs, no more. */
#ifndef VOW_WIN_H
#define VOW_WIN_H
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <direct.h>
#include <sys/stat.h>
#include <limits.h>

#define VOW_DEVNULL "NUL"
#define mkdir(p, mode) _mkdir(p)
#define lstat stat
/* _pclose and system give the program's exit code itself */
#define WIFEXITED(s) 1
#define WEXITSTATUS(s) (s)
#define WIFSIGNALED(s) 0
#define WTERMSIG(s) 0
#define _SC_NPROCESSORS_ONLN 1
static inline long sysconf(int what) { (void)what; SYSTEM_INFO si; GetSystemInfo(&si); return (long)si.dwNumberOfProcessors; }

/* the absolute path with / separators, NULL if it does not exist (Windows has no symlinks worth following here) */
static char *realpath(const char *p, char *out) {
    char full[PATH_MAX];
    if (!_fullpath(full, p, sizeof full)) return NULL;
    if (GetFileAttributesA(full) == INVALID_FILE_ATTRIBUTES) return NULL;
    for (char *q = full; *q; q++) if (*q == '\\') *q = '/';
    size_t n = strlen(full);
    while (n > 3 && full[n - 1] == '/') full[--n] = 0;      /* keep "C:/" */
    memcpy(out, full, n + 1);
    return out;
}

/* binary stdio, so output is byte for byte what the program wrote; sockets ready before main */
__attribute__((constructor)) static void vow_win_start(void) {
    _setmode(0, _O_BINARY); _setmode(1, _O_BINARY); _setmode(2, _O_BINARY);
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
}
#endif
