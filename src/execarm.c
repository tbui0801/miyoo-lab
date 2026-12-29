/* execarm.so: preloaded into the container's own programs (/etc/ld.so.preload). Starting a 32-bit ARM program starts it in
 * qemu, so a port's launch.sh runs as it is, without a change to the computer's kernel settings (binfmt). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;
static int is_arm(const char *path)
{
    unsigned char h[20];
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    const ssize_t n = read(fd, h, sizeof(h));
    close(fd);
    return n == (ssize_t)sizeof(h) && memcmp(h, "\177ELF", 4) == 0 && h[4] == 1 && h[18] == 40 && h[19] == 0;
}
int execve(const char *path, char *const argv[], char *const envp[])
{
    static int (*real)(const char *, char *const[], char *const[]);
    if (!real) real = dlsym(RTLD_NEXT, "execve");
    if (!is_arm(path)) return real(path, argv, envp);
    if (access(path, X_OK) != 0) return -1; /* errno: EACCES, as on the device */
    int n = 0;
    while (argv[n]) n++;
    char **a = calloc((size_t)n + 10, sizeof(*a));
    if (!a) return -1;
    int i = 0;
    a[i++] = "qemu-arm"; a[i++] = "-cpu"; a[i++] = "cortex-a7"; a[i++] = "-L"; a[i++] = "/sysroot";
    for (int j = 0; envp && envp[j]; j++)
        if (strncmp(envp[j], "LAB_COUNT=", 10) == 0) { a[i++] = "-plugin"; a[i++] = envp[j][10] == '2' ? "/opt/lab/count.so,speed=on" : "/opt/lab/count.so"; break; }
    a[i++] = (char *)path;
    for (int j = 1; j < n; j++) a[i++] = argv[j];
    return real("/usr/bin/qemu-arm", a, envp);
}
int execv(const char *path, char *const argv[]) { return execve(path, argv, environ); }
int execvpe(const char *file, char *const argv[], char *const envp[])
{
    if (strchr(file, '/')) return execve(file, argv, envp);
    char all[4096], full[PATH_MAX], *save = NULL;
    const char *p = getenv("PATH");
    snprintf(all, sizeof(all), "%s", p ? p : "/usr/bin:/bin");
    errno = ENOENT;
    for (char *d = strtok_r(all, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        snprintf(full, sizeof(full), "%s/%s", d, file);
        if (access(full, X_OK) == 0) return execve(full, argv, envp);
    }
    return -1;
}
int execvp(const char *file, char *const argv[]) { return execvpe(file, argv, environ); }
