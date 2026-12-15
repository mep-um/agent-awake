// The hook writer and the login listener run only as the login user. No paths,
// process arguments or identifiers from this directory cross the daemon socket.
#include "guard.h"
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dirent.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/proc.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

static int private_dir(int parent, const char *name, bool create) {
    if (create && mkdirat(parent, name, 0700) && errno != EEXIST) return -1;
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (fd >= 0 && !fstat(fd, &st) && st.st_uid == getuid() && !(st.st_mode & 077)) return fd;
    if (fd >= 0) close(fd);
    return -1;
}

static int temporary(void) {
#ifdef TURN_FIXTURE
    return private_dir(AT_FDCWD, TURN_FIXTURE, false);
#else
    char path[PATH_MAX];
    size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, path, sizeof(path));
    if (n < 2 || n > sizeof(path)) return -1;
    if (path[n-2] == '/') path[n-2] = 0;
    return private_dir(AT_FDCWD, path, false);
#endif
}

static bool process(pid_t pid, struct proc_bsdinfo *p) {
    return pid > 1 && proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, p, sizeof(*p)) == sizeof(*p)
        && p->pbi_uid == getuid() && p->pbi_ruid == getuid() && p->pbi_status != SZOMB;
}

struct identity { int pid, sec, usec; };
static struct identity owner(const char *harness) {
    struct proc_bsdinfo p;
    pid_t pid = getppid();
    for (int i = 0; i < 10 && process(pid, &p); i++, pid = p.pbi_ppid) {
        char path[PROC_PIDPATHINFO_MAXSIZE];
        if (proc_pidpath(pid, path, sizeof(path)) <= 0) continue;
#ifdef TURN_FIXTURE
        if (strncmp(path, TURN_FIXTURE "/", sizeof(TURN_FIXTURE))) continue;
#endif
        const char *base = strrchr(path, '/');
        if (base && !strcmp(base + 1, harness))
            return (struct identity){pid, (int)p.pbi_start_tvsec, (int)p.pbi_start_tvusec};
    }
    return (struct identity){0};
}

static bool alive(struct identity id) {
    struct proc_bsdinfo p;
    if (!id.pid) return !id.sec && !id.usec;
    return process(id.pid, &p) && p.pbi_start_tvsec == (uint64_t)id.sec &&
           p.pbi_start_tvusec == (uint64_t)id.usec;
}

static bool digest(const char *s) {
    return s && strlen(s) == 64 && strspn(s, "0123456789abcdef") == 64;
}

static bool regular(int dir, const char *name, struct stat *st) {
    return !fstatat(dir, name, st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st->st_mode) &&
        st->st_uid == getuid() && st->st_nlink == 1 && !(st->st_mode & 077) && !st->st_size;
}

// All fields are in the filename, so O_EXCL publishes an entire immutable
// record at once. A delayed exit can only unlink its own random generation.
struct record { struct identity owner; int deadline; bool claude; };
static bool parse(const char *name, struct record *r) {
    char copy[NAME_MAX+1], *p = copy;
    if (strlcpy(copy, name, sizeof(copy)) >= sizeof(copy)) return false;
    char *h = strsep(&p, "-"), *session = strsep(&p, "-"), *scope = strsep(&p, "-");
    r->claude = !strcmp(h, "claude");
    if ((!r->claude && strcmp(h, "codex")) || !digest(session) || !scope ||
        (strcmp(scope, "main") && strcmp(scope, "child")) || !digest(strsep(&p, "-"))) return false;
    int *fields[] = {&r->owner.pid, &r->owner.sec, &r->owner.usec, &r->deadline};
    for (size_t i = 0; i < 4; ++i)
        if (!p || (*fields[i] = number(strsep(&p, "-"), INT_MAX)) < 0) return false;
    return p && strspn(p, "0123456789abcdef") == 16 && !strcmp(p + 16, ".active");
}

static bool valid(int dir, const char *name, struct record r) {
    struct stat st;
    time_t now = time(NULL);
    return regular(dir, name, &st) && r.deadline > now && r.deadline - now <= 86400 &&
           r.deadline - st.st_birthtimespec.tv_sec <= 86400 && alive(r.owner);
}

static void create(int dir, const char *name) {
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0 || close(fd)) exit(1);
}

static void remove_name(int dir, const char *name) {
    if (!unlinkat(dir, name, 0) || errno == ENOENT) return;
    // An unexpected directory is never a lease. Do not recurse or let it
    // force a permanent crash loop during the startup scan.
    struct stat st;
    if (!fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) && S_ISDIR(st.st_mode)) return;
    exit(1);
}

static DIR *entries(int dir) {
    int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *d = fd < 0 ? NULL : fdopendir(fd);
    if (!d) exit(1);
    return d;
}

static struct dirent *next(DIR *d) {
    errno = 0;
    struct dirent *e = readdir(d);
    if (!e && errno) exit(1);
    return e;
}

static bool begins(const char *s, const char *prefix) {
    return !strncmp(s, prefix, strlen(prefix));
}

// A client may reload plugins between Start and Stop. Only unlink matching
// old regular markers in private, non-symlink directories.
static bool legacy_turn(int parent, const char *root, const char *session, const char *scope,
                        bool end, const char *completed) {
    int legacy = private_dir(parent, root, false);
    if (legacy < 0) return false;
    int dir = private_dir(legacy, session, false);
    close(legacy);
    if (dir < 0) return false;
    if (completed) {
        struct stat st;
        bool done = regular(dir, completed, &st);
        close(dir);
        return done;
    }
    DIR *d = entries(dir);
    for (struct dirent *e; (e = next(d)); ) {
        const char *s = e->d_name;
        struct stat st;
        size_t n = strlen(s);
        if (n > 7 && !strcmp(s+n-7, ".active") && (end || begins(s, scope) || begins(s, "turn-")) &&
            !fstatat(dir, s, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode) && st.st_uid == getuid())
            unlinkat(dir, s, 0);
    }
    closedir(d);
    close(dir);
    return false;
}

int turn(char **a) {
    if (!getuid() || geteuid() != getuid()) return 77;
    const char *action = a[0], *h = a[1], *scope = a[3];
    bool model = !strcmp(action, "model"), start = model || !strcmp(action, "start");
    bool done = !strcmp(action, "done"), end = !strcmp(action, "end");
    int seconds = number(a[5], 86400);
    if ((!start && !end && !done && strcmp(action, "stop")) || seconds < 0 ||
        (strcmp(h, "codex") && strcmp(h, "claude")) || !digest(a[2]) || !digest(a[4]) ||
        !digest(a[6]) || (strcmp(scope, "main") && strcmp(scope, "child"))) return 64;
    char session[72], key[72], prefix[148], completed[148];
    snprintf(session, sizeof(session), "%s-%s", h, a[2]);
    snprintf(key, sizeof(key), "%s-%s-", scope, a[4]);
    snprintf(prefix, sizeof(prefix), "%s-%s", session, key);
    snprintf(completed, sizeof(completed), "%s-done-%s", session, a[6]);
    int temp = temporary();
    if (temp < 0) return 1;
    int dir = private_dir(temp, "agent-awake-turns", true);
    if (dir < 0 || flock(dir, LOCK_EX)) return 1;
    struct stat st;
    if (model && regular(dir, completed, &st)) return 0;
    if (!start || model) {
        const char *old_done = model ? completed + strlen(session) + 1 : NULL;
        if (legacy_turn(temp, "md-review-turn-awake", session, key, end, old_done)) return 0;
        char fallback[80];
        snprintf(fallback, sizeof(fallback), "md-review-turn-awake-%u", getuid());
#ifdef TURN_FIXTURE
        int parent = temp;
#else
        int parent = open("/private/tmp", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
#endif
        if (parent >= 0 && legacy_turn(parent, fallback, session, key, end, old_done)) return 0;
    }
    if (done) {
        remove_name(dir, completed);
        create(dir, completed);
    }
    DIR *d = entries(dir);
    size_t n = strlen(session);
    int recent = 0;
    char oldest[NAME_MAX+1] = "";
    struct timespec birth = {0};
    for (struct dirent *e; (e = next(d)); ) {
        const char *s = e->d_name;
        if (!begins(s, session)) continue;
        if (begins(s+n, "-done-") && digest(s+n+6)) {
            if (end) remove_name(dir, s);
            else if (done && regular(dir, s, &st)) {
                if (!recent++ || st.st_birthtimespec.tv_sec < birth.tv_sec ||
                    (st.st_birthtimespec.tv_sec == birth.tv_sec && st.st_birthtimespec.tv_nsec < birth.tv_nsec)) {
                    birth = st.st_birthtimespec;
                    strlcpy(oldest, s, sizeof(oldest));
                }
            }
            continue;
        }
        struct record r;
        if (!parse(s, &r)) continue;
        bool matching = begins(s, prefix);
        if (matching && start && valid(dir, s, r)) return 0;
        if (matching || end || (start && !strcmp(scope, "main") && begins(s+n, "-main-")))
            remove_name(dir, s);
    }
    closedir(d);
    if (recent > 16) remove_name(dir, oldest);
    if (start && seconds) {
        struct identity id = owner(h);
        char name[NAME_MAX+1];
        snprintf(name, sizeof(name), "%s%d-%d-%d-%lld-%08x%08x.active", prefix,
                 id.pid, id.sec, id.usec, (long long)time(NULL) + seconds, arc4random(), arc4random());
        create(dir, name);
    }
    return 0;
}

// The relay confines callbacks and lifetime changes to the main queue.
static int turns;
static void (*report)(int, int);

static dispatch_source_t timer, retry;
static int conflicts;
static int asserted, published = -1;
static IOPMAssertionID assertions[3];

static void hold_until(int deadline) {
    if (deadline == asserted) return;
    IOPMAssertionID next_ids[3] = {0};
    if (deadline) {
        CFTimeInterval timeout = deadline - time(NULL);
        if (timeout <= 0) return;
#ifndef MOCK_ASSERTIONS
        CFStringRef types[] = {kIOPMAssertPreventUserIdleSystemSleep,
                              kIOPMAssertPreventUserIdleDisplaySleep, CFSTR("UserIsActive")};
        for (int i = 0; i < 3; ++i)
            if (IOPMAssertionCreateWithDescription(types[i], CFSTR("Agent Awake"), NULL, NULL,
                    NULL, timeout, kIOPMAssertionTimeoutActionRelease, &next_ids[i]) != kIOReturnSuccess)
                exit(1);
#endif
    }
#ifndef MOCK_ASSERTIONS
    for (int i = 0; i < 3; ++i)
        if (assertions[i]) IOPMAssertionRelease(assertions[i]);
#endif
    memcpy(assertions, next_ids, sizeof(assertions));
    asserted = deadline;
}

static dispatch_source_t subscribe(dispatch_source_type_t type, uintptr_t id, unsigned long mask,
                                   dispatch_block_t handler) {
    dispatch_source_t s = dispatch_source_create(type, id, mask, dispatch_get_main_queue());
    if (!s) exit(1);
    dispatch_source_set_event_handler(s, handler);
    return s;
}

static void drop(dispatch_source_t *s) {
    if (!*s) return;
    dispatch_source_cancel(*s);
    dispatch_release(*s);
    *s = NULL;
}

static void once(dispatch_source_t *slot, dispatch_time_t when, dispatch_block_t handler) {
    drop(slot);
    *slot = subscribe(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, ^{
        drop(slot);
        handler();
    });
    dispatch_source_set_timer(*slot, when, DISPATCH_TIME_FOREVER, 0);
    dispatch_resume(*slot);
}

struct child {
    pid_t pid;
    dispatch_source_t events;
    struct child *next;
};
struct lease {
    char name[NAME_MAX+1];
    struct record record;
    bool present, seen;
    uint64_t missing_until;
    dispatch_source_t events, grace;
    struct child *children;
    struct lease *next;
};
static struct lease *leases;

static void clear_children(struct lease *l) {
    while (l->children) {
        struct child *c = l->children;
        l->children = c->next;
        drop(&c->events);
        free(c);
    }
}

static void retire(struct lease *l) {
    remove_name(turns, l->name);
    refresh_turns();
}

#ifdef MOCK_ASSERTIONS
#define INHIBITOR TURN_FIXTURE "/inhibitor"
#else
#define INHIBITOR "/usr/bin/caffeinate"
#endif
static bool inhibitor(pid_t pid, pid_t owner_pid) {
    struct proc_bsdinfo p;
    char path[PROC_PIDPATHINFO_MAXSIZE];
    return process(pid, &p) && p.pbi_ppid == (uint32_t)owner_pid &&
        proc_pidpath(pid, path, sizeof(path)) > 0 && !strcmp(path, INHIBITOR);
}

// Keep interruption evidence on the exact marker inode. Unlinking a turn
// also removes its state. Absent means headless, zero means seen, and a
// positive timestamp is the original replacement deadline in wall-clock ns.
#define INHIBITOR_STATE LABEL ".inhibitor"
#define GRACE_NS (5ULL * NSEC_PER_SEC)
static bool interruption_state(struct lease *l, bool save) {
    int fd = openat(turns, l->name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() &&
              st.st_nlink == 1 && !(st.st_mode & 077) && !st.st_size;
    if (ok && save) {
        ok = !fsetxattr(fd, INHIBITOR_STATE, &l->missing_until, sizeof(l->missing_until), 0, 0);
    } else if (ok) {
        ssize_t n = fgetxattr(fd, INHIBITOR_STATE, &l->missing_until, sizeof(l->missing_until), 0, 0);
        bool absent = n < 0 && errno == ENOATTR;
        l->seen = n == sizeof(l->missing_until);
        uint64_t now = clock_gettime_nsec_np(CLOCK_REALTIME);
        ok = absent || (l->seen && (!l->missing_until ||
              (l->missing_until > now && l->missing_until <= now + GRACE_NS)));
    }
    close(fd);
    return ok;
}

// A fork can precede exec. Subscribe to direct children before checking their
// executable again. A headless owner never starts the missing-inhibitor clock.
static void children(struct lease *l, bool expired) {
    pid_t pid = l->record.owner.pid;
    if (!alive(l->record.owner)) { retire(l); return; }
    pid_t ids[512];
    int n = proc_listchildpids(pid, ids, sizeof(ids));
    if (n < 0 || n >= (int)(sizeof(ids) / sizeof(*ids))) return; // Inconclusive.
    bool found = false;
    struct child **link = &l->children;
    while (*link) {
        struct child *c = *link;
        int i = 0;
        while (i < n && ids[i] != c->pid) ++i;
        if (i == n) {
            *link = c->next;
            drop(&c->events);
            free(c);
        } else {
            found |= inhibitor(c->pid, pid);
            ids[i] = 0;
            link = &c->next;
        }
    }
    for (int i = 0; i < n; ++i) {
        pid_t child = ids[i];
        if (child <= 1) continue;
        struct child *c = calloc(1, sizeof(*c));
        if (!c) exit(1);
        c->pid = child;
        c->next = l->children;
        l->children = c;
        c->events = subscribe(DISPATCH_SOURCE_TYPE_PROC, child, DISPATCH_PROC_EXIT | DISPATCH_PROC_EXEC,
                              ^{ children(l, false); });
        dispatch_source_set_registration_handler(c->events, ^{ children(l, false); });
        dispatch_resume(c->events);
        found |= inhibitor(child, pid);
    }
    if (found) {
        if (l->seen && !l->missing_until) return;
        l->seen = true;
        l->missing_until = 0;
        drop(&l->grace);
        if (!interruption_state(l, true)) retire(l);
    } else if (l->seen && expired) retire(l);
    else if (l->seen && !l->grace) {
        if (!l->missing_until) {
            l->missing_until = clock_gettime_nsec_np(CLOCK_REALTIME) + GRACE_NS;
            if (!interruption_state(l, true)) { retire(l); return; }
        }
        struct timespec when = {l->missing_until / NSEC_PER_SEC, l->missing_until % NSEC_PER_SEC};
        once(&l->grace, dispatch_walltime(&when, 0), ^{ children(l, true); });
    }
}

static void attach_owner(struct lease *l) {
    if (!l->record.owner.pid) return;
    dispatch_block_t check = ^{
        if (!alive(l->record.owner)) retire(l);
        else if (l->record.claude) children(l, false);
    };
    l->events = subscribe(DISPATCH_SOURCE_TYPE_PROC, l->record.owner.pid,
                          DISPATCH_PROC_EXIT | (l->record.claude ? DISPATCH_PROC_FORK : 0), check);
    dispatch_source_set_registration_handler(l->events, check);
    dispatch_resume(l->events);
}

// Scan on startup, mutation, expiry or the daemon’s active safety check.
// A hook holds the directory lock across supersession, so the guard never
// sees a transient empty set between two generations of the same session.
void refresh_turns(void) {
    if (flock(turns, LOCK_SH | LOCK_NB)) {
        if (errno != EWOULDBLOCK) exit(1);
        if (retry) return;
        if (++conflicts > 100) exit(1);
        once(&retry, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_MSEC), ^{ refresh_turns(); });
        return;
    }
    drop(&retry);
    conflicts = 0;
    for (struct lease *l = leases; l; l = l->next) l->present = false;
    int count = 0, first = INT_MAX, last = 0;
    DIR *d = entries(turns);
    for (struct dirent *e; (e = next(d)); ) {
        const char *name = e->d_name;
        struct record r;
        if (!parse(name, &r)) continue;
        if (!valid(turns, name, r)) { remove_name(turns, name); continue; }
        if (count >= MAX_LEASES) continue;
        struct lease *l = leases;
        while (l && strcmp(name, l->name)) l = l->next;
        if (!l) {
            l = calloc(1, sizeof(*l));
            if (!l) exit(1);
            strlcpy(l->name, name, sizeof(l->name));
            l->record = r;
            if (r.claude && r.owner.pid && !interruption_state(l, false)) {
                remove_name(turns, name);
                free(l);
                continue;
            }
            l->next = leases;
            leases = l;
            attach_owner(l);
        }
        l->present = true;
        ++count;
        if (r.deadline < first) first = r.deadline;
        if (r.deadline > last) last = r.deadline;
    }
    closedir(d);
    if (flock(turns, LOCK_UN)) exit(1);
    struct lease **link = &leases;
    while (*link) {
        struct lease *l = *link;
        if (l->present) { link = &l->next; continue; }
        *link = l->next;
        drop(&l->events);
        drop(&l->grace);
        clear_children(l);
        free(l);
    }
    drop(&timer);
    if (count) {
        struct timespec when = {.tv_sec = first};
        once(&timer, dispatch_walltime(&when, 0), ^{ refresh_turns(); });
    }
    if (last != asserted || count != published) {
        hold_until(last);
        report(count, last);
        published = count;
    }
}

void listen_turns(void (*publish)(int, int)) {
    int temp = temporary();
    if (temp < 0 || !getuid() || geteuid() != getuid()) exit(1);
    turns = private_dir(temp, "agent-awake-turns", true);
    close(temp);
    if (turns < 0) exit(1);
    report = publish;
    unsigned long lost = DISPATCH_VNODE_DELETE | DISPATCH_VNODE_RENAME |
                         DISPATCH_VNODE_REVOKE | DISPATCH_VNODE_ATTRIB;
    __block dispatch_source_t watch;
    watch = subscribe(DISPATCH_SOURCE_TYPE_VNODE, turns, lost | DISPATCH_VNODE_WRITE, ^{
        if (dispatch_source_get_data(watch) & lost) exit(1);
        refresh_turns();
    });
    dispatch_source_set_registration_handler(watch, ^{ refresh_turns(); });
    dispatch_resume(watch);
}
