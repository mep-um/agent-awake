#include "guard.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// No shell, inherited environment, user path or configurable command. Only a
// child we spawned and have not yet reaped may be terminated on timeout.
static int pmset(char *const args[], char *output, size_t capacity) {
    int fd[2];
    if (pipe(fd)) return -1;
    posix_spawn_file_actions_t actions;
    char *env[] = { "PATH=/usr/bin:/bin", "LC_ALL=C", NULL };
    pid_t pid;
    bool init = posix_spawn_file_actions_init(&actions) == 0;
    bool started = init && fcntl(fd[0], F_SETFL, O_NONBLOCK) == 0 &&
        !posix_spawn_file_actions_addclose(&actions, fd[0]) &&
        !posix_spawn_file_actions_adddup2(&actions, fd[1], STDOUT_FILENO) &&
        !posix_spawn_file_actions_addclose(&actions, fd[1]) &&
        !posix_spawn(&pid, "/usr/bin/pmset", &actions, NULL, args, env);
    if (init) posix_spawn_file_actions_destroy(&actions);
    close(fd[1]);
    if (!started) { close(fd[0]); return -1; }
    uint64_t limit = clock_gettime_nsec_np(CLOCK_MONOTONIC) + 3000000000ULL;
    int status, result = -1;
    size_t used = 0;
    for (;;) {
        ssize_t n = read(fd[0], output + used, capacity - used - 1);
        if (n > 0) used += n;
        if (n == 0) {
            pid_t done = waitpid(pid, &status, WNOHANG);
            if (done == pid) {
                output[used] = 0;
                if (used < capacity - 1 && WIFEXITED(status) && !WEXITSTATUS(status)) result = 0;
                break;
            }
            if (done < 0 && errno != EINTR) break;
        }
        if (clock_gettime_nsec_np(CLOCK_MONOTONIC) >= limit) {
            kill(pid, SIGKILL);
            while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
            break;
        }
        usleep(20000);
    }
    close(fd[0]);
    return result;
}

static int read_setting(void) {
    char *args[] = { "pmset", "-g", NULL }, output[16384];
    return pmset(args, output, sizeof(output)) ? -1 : parse_setting(output);
}

static bool write_setting(bool disabled) {
    char *args[] = { "pmset", "disablesleep", disabled ? "1" : "0", NULL }, output[4096];
    return !pmset(args, output, sizeof(output));
}

static int read_modes(int required) {
    char *args[] = { "pmset", "-g", "custom", NULL }, output[16384];
    return pmset(args, output, sizeof(output)) ? -1 : parse_modes(output, required);
}

static bool write_mode(enum preference profile, bool on) {
    char *args[] = { "pmset", profile == BATTERY ? "-b" : "-c", "lowpowermode",
                     on ? "1" : "0", NULL }, output[4096];
    return !pmset(args, output, sizeof(output));
}

static int directory;
static const char *const journals[] = { [SLEEP] = "owned", [BATTERY] = "battery-owned", [AC] = "ac-owned" };

static bool marker(const char *name, bool exclusive) {
    int fd = openat(directory, name, O_WRONLY | O_CREAT | (exclusive ? O_EXCL : 0) | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = fsync(directory) == 0 && fcntl(fd, F_FULLFSYNC) == 0;
    close(fd);
    return ok;
}

static bool draining(void) {
    struct stat st;
    return !fstatat(directory, "drain", &st, AT_SYMLINK_NOFOLLOW) || errno != ENOENT;
}

static bool claim(enum preference pref) {
    return !draining() && marker(journals[pref], true);
}

static bool forget(enum preference pref) {
    return unlinkat(directory, journals[pref], 0) == 0 && fsync(directory) == 0;
}

static int ownership(enum preference pref) {
    struct stat st;
    if (fstatat(directory, journals[pref], &st, AT_SYMLINK_NOFOLLOW)) return errno == ENOENT ? 0 : -1;
    return S_ISREG(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 077) ? 1 : -1;
}

static const struct operations ops = {
    read_setting, write_setting, read_modes, write_mode, ownership, claim, forget
};

// The drain request survives a crash, interrupted uninstall, or reboot. Only
// acknowledge after recovery. Keep the request in place until after bootout.
static bool disarm(const struct operations *actions) {
    return recover(actions) && marker("drained", false);
}

static int plist(int fd, uid_t uid, struct limits l) {
    return dprintf(fd,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<plist version=\"1.0\"><dict>\n"
        "<key>Label</key><string>" LABEL "</string>\n"
        "<key>ProgramArguments</key><array><string>" PROGRAM "</string>"
        "<string>run</string><string>%u</string><string>%d</string>"
        "<string>%d</string><string>%d</string></array>\n"
        "<key>KeepAlive</key><true/>\n"
        "<key>ExitTimeOut</key><integer>30</integer>\n"
        "</dict></plist>\n", uid, l.ac, l.battery, l.minimum);
}

static int agent_plist(int fd, uid_t uid) {
    return dprintf(fd,
        "<plist version=\"1.0\"><dict>\n"
        "<key>Label</key><string>" LABEL ".relay</string>\n"
        "<key>ProgramArguments</key><array><string>" PROGRAM "</string>"
        "<string>relay</string><string>%u</string></array>\n"
        "<key>RunAtLoad</key><true/>\n"
        "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>\n"
        "<key>LimitLoadToSessionType</key><string>Aqua</string>\n"
        "</dict></plist>\n", uid);
}

static int publish(uid_t uid, struct limits l) {
    int agent = open(ROOT "/relay.plist", O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0644);
    if (agent < 0 || fchmod(agent, 0644) || agent_plist(agent, uid) <= 0 || fsync(agent) || close(agent)) return 1;
    int fd = open(ROOT "/daemon.plist", O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0644);
    if (fd < 0) return 1;
    bool ok = plist(fd, uid, l) > 0 && !fsync(fd);
    if (close(fd) || !ok || link(ROOT "/daemon.plist", PLIST)) return 1;
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 9 && !strcmp(argv[1], "turn")) return turn(argv + 2);
    if (argc == 3 && !strcmp(argv[1], "relay")) return relay(number(argv[2], INT_MAX));
    if (argc == 3 && !strcmp(argv[1], "probe")) return probe(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "status")) {
        int legacy = watchers(getuid(), NULL), leases = 0, deadline;
        FILE *connected = fopen(ROOT "/connected", "r");
        if (connected) {
            if (fscanf(connected, "%d %d", &leases, &deadline) != 2 || leases < 0 || leases > MAX_LEASES)
                leases = -1;
            else if (deadline <= time(NULL)) leases = 0;
            fclose(connected);
        } else if (errno != ENOENT) leases = -1;
        printf("leases=%d legacy=%d\n", leases, legacy);
        struct sample s = observe(legacy < 0 || leases < 0 ? -1 : legacy + leases, external_display());
        printf("external=%d\n", s.external);
        int value = read_setting();
        printf("watchers=%d lid=%s power=%s battery=%d SleepDisabled=%d\n", s.watchers,
            s.closed < 0 ? "unknown" : s.closed ? "closed" : "open",
            s.ac < 0 ? "unknown" : s.ac ? "ac" : "battery", s.percent, value);
        int modes = read_modes(BATTERY | AC);
        printf("lowPowerBattery=%d lowPowerAC=%d\n", modes < 0 ? -1 : !!(modes & BATTERY),
               modes < 0 ? -1 : !!(modes & AC));
        return s.external < 0 || modes < 0 || s.watchers < 0 || s.closed < 0 || s.ac < 0 || s.percent < 0 || value < 0;
    }
    if (geteuid() || strcmp(argv[0], PROGRAM)) return 77;
    struct stat st;
    directory = open(ROOT, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory < 0 || fstat(directory, &st) || st.st_uid || (st.st_mode & 022)) return 1;
    if (argc == 2 && !strcmp(argv[1], "drain")) return marker("drain", false) ? 0 : 1;
    if (flock(directory, LOCK_EX | LOCK_NB)) return 1;
    if (argc == 2 && !strcmp(argv[1], "recover")) return recover(&ops) ? 0 : 1;
    if (argc != 6) return 64;
    int uid = number(argv[2], INT_MAX);
    struct limits l = {number(argv[3], 86400), number(argv[4], 86400), number(argv[5], 100)};
    if (uid < 1 || l.ac < 1 || l.battery < 1 || l.minimum < 1) return 64;
    if (!strcmp(argv[1], "publish")) return publish(uid, l);
    if (!strcmp(argv[1], "run")) return supervise(uid, directory, l, &ops, draining, disarm);
    return 64;
}
