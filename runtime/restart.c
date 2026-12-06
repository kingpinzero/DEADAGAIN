/* restart.c - F1 > System > Restart: start a new copy of the program, then
 * quit this one. Apart from the rest because of <windows.h>. */
#include <SDL.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

extern int rt_argc; extern char **rt_argv;
void plat_quit(void);

void plat_restart(void)
{
    plat_quit();
#ifdef _WIN32
    char exe[MAX_PATH];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi;
    if (CreateProcessA(exe, GetCommandLineA(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    ExitProcess(0);
#else
    execv("/proc/self/exe", rt_argv);
    execvp(rt_argv[0], rt_argv);       /* not Linux: by name */
    exit(0);
#endif
}
