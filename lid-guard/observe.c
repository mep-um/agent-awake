#include "guard.h"
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>
#include <libproc.h>
#include <limits.h>
#include <pwd.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>

static bool identity(pid_t pid, uid_t uid, struct proc_bsdinfo *info) {
    return pid > 1 && proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, info, sizeof(*info)) == sizeof(*info)
        && info->pbi_uid == uid && info->pbi_ruid == uid;
}

// KERN_PROCARGS2 starts with argc and a padded executable name, then argv.
// Ignore all trailing environment bytes. Recheck PID identity after reading.
static bool arguments(pid_t pid, uid_t uid, bool shell, char *buf, char **args, pid_t *parent) {
    struct proc_bsdinfo before, after;
    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (!identity(pid, uid, &before) || proc_pidpath(pid, path, sizeof(path)) <= 0) return false;
    if (shell ? (strcmp(path, "/bin/sh") && strcmp(path, "/bin/bash")) :
                strcmp(path, "/usr/bin/caffeinate")) return false;
    int mib[] = {CTL_KERN, KERN_PROCARGS2, pid}, argc;
    size_t size = ARG_MAX;
    if (sysctl(mib, 3, buf, &size, NULL, 0) || size <= sizeof(argc) ||
        !identity(pid, uid, &after) || before.pbi_start_tvsec != after.pbi_start_tvsec ||
        before.pbi_start_tvusec != after.pbi_start_tvusec || before.pbi_ppid != after.pbi_ppid)
        return false;
    memcpy(&argc, buf, sizeof(argc));
    if (argc != (shell ? 7 : 10)) return false;
    char *end = buf + size, *p = memchr(buf + sizeof(argc), 0, size - sizeof(argc));
    if (!p) return false;
    while (p < end && !*p) ++p;
    for (int i = 0; i < argc; ++i) {
        args[i] = p;
        p = memchr(p, 0, end - p);
        if (!p) return false;
        ++p;
    }
    *parent = after.pbi_ppid;
    return true;
}

int watchers(uid_t uid, void (*found)(pid_t, int)) {
    struct passwd *user = getpwuid(uid);
    if (!user || !user->pw_dir || *user->pw_dir != '/') return -1;
    static pid_t pids[8192];
    static char child[ARG_MAX], shell[ARG_MAX];
    int bytes = proc_listpids(PROC_UID_ONLY, uid, pids, sizeof(pids));
    if (bytes <= 0 || bytes >= (int)sizeof(pids)) return -1;
    int count = 0;
    for (size_t i = 0; i < bytes / sizeof(pid_t); ++i) {
        char *c[10], *a[7];
        pid_t parent, ignored;
        struct proc_bsdinfo info;
        if (!identity(pids[i], uid, &info) || strcmp(info.pbi_comm, "caffeinate") ||
            !arguments(pids[i], uid, false, child, c, &parent) ||
            strcmp(c[0], "/usr/bin/caffeinate") || strcmp(c[1], "-diu") ||
            strcmp(c[2], "-t") || number(c[3], 86400) < 1 ||
            !arguments(parent, uid, true, shell, a, &ignored) ||
            !watcher(a, user->pw_dir, uid, time(NULL))) continue;
        int j = 1;
        while (j < 7 && !strcmp(a[j], c[j + 3])) ++j;
        if (j == 7 && identity(pids[i], uid, &info) && info.pbi_ppid == (uint32_t)parent) {
            ++count;
            if (found) found(pids[i], number(a[6], INT_MAX));
        }
    }
    return count;
}

static int lid(void) {
    io_registry_entry_t root = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPMrootDomain"));
    if (!root) return -1;
    CFTypeRef value = IORegistryEntryCreateCFProperty(root, CFSTR("AppleClamshellState"), NULL, 0);
    IOObjectRelease(root);
    int result = value == kCFBooleanTrue ? 1 : value == kCFBooleanFalse ? 0 : -1;
    if (value) CFRelease(value);
    return result;
}

static int capacity(CFDictionaryRef d, CFStringRef key) {
    CFNumberRef v = CFDictionaryGetValue(d, key);
    int n;
    return v && CFGetTypeID(v) == CFNumberGetTypeID() &&
           CFNumberGetValue(v, kCFNumberIntType, &n) ? n : -1;
}

struct sample observe(int count, int external) {
    struct sample s = { count, lid(), -1, -1, 0, external };
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    CFArrayRef list = info ? IOPSCopyPowerSourcesList(info) : NULL;
    for (CFIndex i = 0; list && i < CFArrayGetCount(list); ++i) {
        CFDictionaryRef d = IOPSGetPowerSourceDescription(info, CFArrayGetValueAtIndex(list, i));
        CFTypeRef type = d ? CFDictionaryGetValue(d, CFSTR(kIOPSTypeKey)) : NULL;
        if (!type || !CFEqual(type, CFSTR(kIOPSInternalBatteryType))) continue;
        CFTypeRef state = CFDictionaryGetValue(d, CFSTR(kIOPSPowerSourceStateKey));
        if (state && CFEqual(state, CFSTR(kIOPSACPowerValue))) s.ac = 1;
        if (state && CFEqual(state, CFSTR(kIOPSBatteryPowerValue))) s.ac = 0;
        int current = capacity(d, CFSTR(kIOPSCurrentCapacityKey));
        int max = capacity(d, CFSTR(kIOPSMaxCapacityKey));
        if (current >= 0 && current <= max && max > 0) s.percent = 100LL * current / max;
        break;
    }
    if (list) CFRelease(list);
    if (info) CFRelease(info);
    s.now = clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000000000ULL;
    return s;
}
