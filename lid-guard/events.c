#include "guard.h"
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <libproc.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

// All state is confined to the main queue and its CF run loop. The daemon
// and the login relay run in separate processes, with one connection each.
static const struct sockaddr_un address = {
    .sun_family = AF_UNIX, .sun_path = ROOT "/events"
};
static int peer = -1;
static dispatch_source_t input;
static bool diagnostic;
static void finish(int status);

static dispatch_source_t source(dispatch_source_type_t type, uintptr_t id, unsigned long mask,
                                dispatch_block_t handler) {
    dispatch_source_t s = dispatch_source_create(type, id, mask, dispatch_get_main_queue());
    if (!s) finish(1);
    dispatch_source_set_event_handler(s, handler);
    return s;
}

static void cancel(dispatch_source_t *s) {
    if (!*s) return;
    dispatch_source_cancel(*s);
    dispatch_release(*s);
    *s = NULL;
}

static void after(dispatch_source_t *slot, int64_t ms, dispatch_block_t handler) {
    cancel(slot);
    *slot = source(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, ^{
        cancel(slot);
        handler();
    });
    dispatch_source_set_timer(*slot, dispatch_time(DISPATCH_TIME_NOW, ms * NSEC_PER_MSEC),
                              DISPATCH_TIME_FOREVER, 0);
    dispatch_resume(*slot);
}

static bool configure(int fd, uid_t expected) {
    uid_t uid;
    gid_t gid;
    return !getpeereid(fd, &uid, &gid) && uid == expected &&
           !fcntl(fd, F_SETFD, FD_CLOEXEC) && !fcntl(fd, F_SETFL, O_NONBLOCK);
}

static void receive_bytes(void (^handle)(char), dispatch_block_t lost) {
    int fd = peer;
    input = source(DISPATCH_SOURCE_TYPE_READ, fd, 0, ^{
        char buf[64];
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
        if (n <= 0) { lost(); return; }
        for (int i = 0; i < n && peer == fd; ++i) handle(buf[i]);
    });
    dispatch_source_set_cancel_handler(input, ^{ close(fd); });
    dispatch_resume(input);
}

// Relay. Online includes mirrored and sleeping displays. A successful empty
// list can occur with a closed lid. Never classify a truncated list as empty.
int external_display(void) {
    CGDirectDisplayID ids[64];
    uint32_t count;
    if (CGGetOnlineDisplayList(64, ids, &count) != kCGErrorSuccess || count >= 64) return -1;
    for (uint32_t i = 0; i < count; ++i)
        if (!CGDisplayIsBuiltin(ids[i])) return 1;
    return 0;
}

static bool graphics;
static dispatch_source_t settle;
static void report_display(void) {
    int external = external_display();
    if (diagnostic) { printf("external=%d\n", external); return; }
    char value = external < 0 ? '?' : '0' + external;
    if (write(peer, &value, 1) != 1) finish(1);
}

static void dirty(void) {
    if (diagnostic) report_display();
    else if (write(peer, "D", 1) != 1) finish(1);
}

static void changed(CGDirectDisplayID display, CGDisplayChangeSummaryFlags flags, void *context) {
    (void)display;
    (void)context;
    if (flags & kCGDisplayBeginConfigurationFlag) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!graphics) return;
        dirty();
        after(&settle, 500, ^{ dirty(); });
    });
}

static void displays(bool on) {
    if (on && !graphics) {
        if (CGDisplayRegisterReconfigurationCallback(changed, NULL) != kCGErrorSuccess) finish(1);
        graphics = true;
    }
    if (on) report_display();
    else if (graphics) {
        graphics = false;
        cancel(&settle);
        CGDisplayRemoveReconfigurationCallback(changed, NULL);
    }
}

// Fixed width, decimal count and latest absolute deadline. Independent
// leases overlap, so only the final expiry can require a daemon disarm.
static void publish_turns(int count, int deadline) {
    char frame[15];
    if (snprintf(frame, sizeof(frame), "L%03d%010d", count, deadline) != 14 ||
        write(peer, frame, 14) != 14) finish(1);
}

static void hint(void) {
    if (diagnostic) { puts("hook"); return; }
    if (write(peer, "H", 1) != 1) finish(1);
}

static void watch_directory(const char *path) {
    if (!diagnostic && mkdir(path, 0700) && errno != EEXIST) finish(1);
    int fd = open(path, O_EVTONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || st.st_uid != getuid() || (st.st_mode & 077)) finish(1);
    unsigned long lost = DISPATCH_VNODE_DELETE | DISPATCH_VNODE_RENAME | DISPATCH_VNODE_REVOKE;
    __block dispatch_source_t watch;
    watch = source(DISPATCH_SOURCE_TYPE_VNODE, fd, lost | DISPATCH_VNODE_WRITE, ^{
        // On replacement, disconnect and let launchd reopen and revalidate
        // both paths, including a new initial scan. Never follow a symlink.
        if (dispatch_source_get_data(watch) & lost) finish(1);
        hint();
    });
    dispatch_resume(watch);
}

static void noop(void *context) { (void)context; }
static int run_loop(int seconds) {
    // Keep the run loop serviceable for dispatch even with no power sources.
    CFRunLoopSourceContext context = {.perform = noop};
    CFRunLoopSourceRef idle = CFRunLoopSourceCreate(NULL, 0, &context);
    if (!idle) return 1;
    CFRunLoopAddSource(CFRunLoopGetMain(), idle, kCFRunLoopDefaultMode);
    if (seconds) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
        return 0;
    }
    CFRunLoopRun();
    return 1;
}

int relay(uid_t uid) {
    if (!uid || uid != getuid() || uid != geteuid()) return 77;
    if (!access(ROOT "/drain", F_OK)) return 0;
    signal(SIGPIPE, SIG_IGN);
    char path[PATH_MAX];
    size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, path, sizeof(path));
    if (n < 2 || n > sizeof(path) ||
        strlcat(path, path[n-2] == '/' ? "md-review-turn-awake" : "/md-review-turn-awake",
                sizeof(path)) >= sizeof(path)) return 1;
    watch_directory(path);
    snprintf(path, sizeof(path), "/private/tmp/md-review-turn-awake-%u", uid);
    watch_directory(path);
    peer = socket(AF_UNIX, SOCK_STREAM, 0);
    if (peer < 0 || connect(peer, (const struct sockaddr *)&address, sizeof(address)) ||
        !configure(peer, 0)) return 1;
    receive_bytes(^(char command) {
        if (command == 'S') { refresh_turns(); return; }
        if (command != '+' && command != '-') finish(1);
        displays(command == '+');
    }, ^{ finish(access(ROOT "/drain", F_OK) ? 1 : 0); });
    hint();
    listen_turns(publish_turns);
    return run_loop(0);
}

// Power notifications are active only while a validated watcher exists.
static IONotificationPortRef port;
static io_object_t interest;
static CFRunLoopSourceRef power;
static void reconcile(bool refresh);
static void power_changed(void *context) {
    (void)context;
    if (diagnostic) puts("power");
    else dispatch_async(dispatch_get_main_queue(), ^{ if (port) reconcile(false); });
}

static void lid_changed(void *context, io_service_t service, natural_t message, void *arg) {
    (void)context;
    (void)service;
    (void)arg;
    if (message != kIOPMMessageClamshellStateChange) return;
    if (diagnostic) puts("lid");
    else dispatch_async(dispatch_get_main_queue(), ^{ if (port) reconcile(true); });
}

static void monitor(bool on) {
    if (on == !!port) return;
    CFRunLoopRef loop = CFRunLoopGetMain();
    if (!on) {
        CFRunLoopRemoveSource(loop, power, kCFRunLoopDefaultMode);
        CFRelease(power);
        IOObjectRelease(interest);
        IONotificationPortDestroy(port);
        port = NULL;
        return;
    }
    port = IONotificationPortCreate(kIOMainPortDefault);
    io_service_t root = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPMrootDomain"));
    power = IOPSNotificationCreateRunLoopSource(power_changed, NULL);
    if (!port || !root || !power ||
        IOServiceAddInterestNotification(port, root, kIOGeneralInterest, lid_changed, NULL, &interest))
        finish(1);
    IOObjectRelease(root);
    CFRunLoopAddSource(loop, IONotificationPortGetRunLoopSource(port), kCFRunLoopDefaultMode);
    CFRunLoopAddSource(loop, power, kCFRunLoopDefaultMode);
}

// Explicit, bounded, unprivileged observation. No daemon socket or pmset.
int probe(const char *path) {
    if (!getuid() || getuid() != geteuid()) return 77;
    diagnostic = true;
    setlinebuf(stdout);
    watch_directory(path);
    monitor(true);
    displays(true);
    puts("ready");
    return run_loop(5);
}

// Daemon. Only the legacy protocol needs the process-table scan. The login
// listener owns new turn state. Root accepts only a bounded aggregate.
static uid_t user;
static struct limits limits;
static struct guard state;
static const struct operations *actions;
static bool (*draining)(void);
static bool (*disarm)(const struct operations *);
static dispatch_source_t quick, delayed, safety, expiry, reply, refresh_display;
static int external = -1;
static bool drained, connected, obsolete;
static void (*subscriptions)(bool) = monitor;
static int rootfd;
static dispatch_source_t exits[128];
static size_t nexits;
static int earliest, legacy, active, until;
static char frame[14];
static size_t received;
static dispatch_source_t partial;

static void snapshot(void) {
    if (!connected) return;
    int fd = openat(rootfd, "connected", O_WRONLY | O_NOFOLLOW | O_TRUNC);
    if (fd < 0 || dprintf(fd, "%d %d\n", active, until) < 0 || close(fd)) finish(1);
}

static void finish(int status) {
    if (actions && !recover(actions)) status = 1;
    exit(status);
}

static void clear_exits(void) {
    while (nexits) cancel(&exits[--nexits]);
    earliest = INT_MAX;
}

static void found(pid_t pid, int deadline) {
    if (deadline < earliest) earliest = deadline;
    // Above this bound the active safety check still covers all processes.
    if (nexits == sizeof(exits) / sizeof(*exits)) return;
    dispatch_source_t s = source(DISPATCH_SOURCE_TYPE_PROC, pid, DISPATCH_PROC_EXIT, ^{
        reconcile(false);
    });
    exits[nexits++] = s;
    dispatch_resume(s);
}

static void disconnect(void) {
    if (connected && unlinkat(rootfd, "connected", 0) && errno != ENOENT) finish(1);
    connected = false;
    received = active = until = legacy = 0;
    cancel(&partial);
    cancel(&input);
    peer = -1;
    cancel(&quick);
    cancel(&delayed);
    cancel(&refresh_display);
    cancel(&reply);
    obsolete = false;
    cancel(&expiry);
    cancel(&safety);
    clear_exits();
    subscriptions(false);
    external = -1;
    // Relay loss says nothing about whether a turn ended. Observe a manual
    // SleepDisabled reset before recovery can discard its ownership record.
    if (state.armed && !step(&state, limits, (struct sample){.watchers = -1}, actions)) finish(1);
    if (!recover(actions)) finish(1);
    state = (struct guard){.overridden = state.overridden};
}

static void check_drain(void) {
    if (drained || !draining()) return;
    drained = true;
    disconnect();
    if (!disarm(actions)) finish(1);
}

static void safety_check(void) {
    // Independent of display request coalescing. Even with a snapshot already
    // pending, verify the unprivileged leases on this same active-only tick.
    if (active && write(peer, "S", 1) != 1) { disconnect(); return; }
    reconcile(true);
}

static void reconcile(bool refresh) {
    check_drain();
    if (drained || peer < 0) return;
    clear_exits();
    if (legacy) legacy = watchers(user, found);
    if (active && time(NULL) >= until) {
        active = until = 0;
        snapshot();
    }
    if (active && until < earliest) earliest = until;
    int count = legacy < 0 ? -1 : legacy + active;
    if (count <= 0) {
        cancel(&expiry);
        if (port && write(peer, "-", 1) != 1) { disconnect(); return; }
        subscriptions(false);
        cancel(&refresh_display);
        // Keep the original timeout. The byte stream has no request IDs, so
        // drain this reply before permitting a new turn to request another.
        if (reply) obsolete = true;
        cancel(&safety);
        external = -1;
        if (!step(&state, limits, (struct sample){.watchers = count}, actions)) finish(1);
        if (count < 0) disconnect(); // Relaunch and rescan after telemetry failure.
        return;
    }
    if (!port) {
        subscriptions(true);
        refresh = true;
    }
    if (!safety) after(&safety, 30000, ^{ safety_check(); });
    if (refresh && reply) obsolete = true;
    if (refresh && !reply) {
        if (write(peer, "+", 1) != 1) { disconnect(); return; }
        after(&reply, 2000, ^{ disconnect(); });
    }
    if (reply && !state.armed) {
        if (active) after(&expiry, (until - time(NULL)) * 1000, ^{ reconcile(false); });
        return;
    }
    struct sample sample = observe(count, external);
    if (reply) {
        // A pending display response cannot postpone safety releases.
        if (!state.closed && sample.closed == 1) {
            state.closed = true;
            state.since = sample.now;
        }
        bool expired = state.closed && sample.closed == 1 &&
            sample.now - state.since >= (uint64_t)(sample.ac ? limits.ac : limits.battery);
        if (expired || sample.closed < 0 || sample.ac < 0 ||
            sample.percent < limits.minimum || sample.percent > 100) {
            sample.external = -1;
            if (!step(&state, limits, sample, actions)) finish(1);
        }
    } else if (!step(&state, limits, sample, actions)) finish(1);
    // The cap and lease must not slide with changes of monitor or AC state.
    int64_t seconds = earliest - time(NULL);
    if (state.armed && state.closed) {
        int64_t cap = state.since + (sample.ac ? limits.ac : limits.battery) -
                      clock_gettime_nsec_np(CLOCK_MONOTONIC) / NSEC_PER_SEC;
        if (cap < seconds) seconds = cap;
    }
    after(&expiry, seconds > 0 ? seconds * 1000 : 1, ^{ reconcile(false); });
}

static void message(char value) {
    if (received) {
        if (value < '0' || value > '9') { disconnect(); return; }
        frame[received++] = value;
        if (received < sizeof(frame)) return;
        cancel(&partial);
        received = 0;
        char digits[11] = {0};
        memcpy(digits, frame + 1, 3);
        int n = number(digits, MAX_LEASES);
        memcpy(digits, frame + 4, 10);
        int deadline = number(digits, INT_MAX);
        time_t now = time(NULL);
        if (n < 0 || deadline < 0 || (!n && deadline) ||
            (n && (!deadline || deadline - now > 86400))) { disconnect(); return; }
        active = deadline > now ? n : 0;
        until = active ? deadline : 0;
        // An initial empty aggregate does not establish that legacy work
        // ended. Verify it before clearing a manual override on reconnect.
        if (!active && state.overridden && quick) legacy = 1;
        snapshot();
        reconcile(false);
    } else if (value == 'L' && connected) {
        received = 1;
        after(&partial, 2000, ^{ disconnect(); });
    } else if (value == 'H') {
        if (!connected) {
            int fd = openat(rootfd, "connected", O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0600);
            if (fd < 0 || fchmod(fd, 0644) || close(fd)) finish(1);
            connected = true;
            snapshot();
        }
        // Hook lock creation can precede fork. The wait helper can outlive
        // lock removal by one second. Rescan once after the burst settles.
        if (!quick) after(&quick, 100, ^{ legacy = 1; reconcile(false); });
        after(&delayed, 1600, ^{ legacy = 1; reconcile(false); });
    } else if (value == 'D') {
        if (reply) obsolete = true;
        else if (port && !refresh_display) after(&refresh_display, 50, ^{ reconcile(true); });
    } else if (value == '0' || value == '1' || value == '?') {
        if (!reply) return; // Only a solicited snapshot can change policy.
        cancel(&reply);
        if (obsolete) {
            obsolete = false;
            if (port) reconcile(true);
            return;
        }
        external = value == '?' ? -1 : value - '0';
        reconcile(false);
    } else disconnect();
}

static void accept_client(int server) {
    int fd = accept(server, NULL, NULL);
    if (fd < 0) return;
    pid_t pid;
    socklen_t size = sizeof(pid);
    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (drained || peer >= 0 || !configure(fd, user) ||
        getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &size) || size != sizeof(pid) ||
        proc_pidpath(pid, path, sizeof(path)) <= 0 || strcmp(path, PROGRAM)) {
        close(fd);
        return;
    }
    peer = fd;
    receive_bytes(^(char value) { message(value); }, ^{ disconnect(); });
}


int supervise(uid_t uid, int directory, struct limits l, const struct operations *ops,
              bool (*pending)(void), bool (*ack)(const struct operations *)) {
    user = uid;
    limits = l;
    actions = ops;
    draining = pending;
    disarm = ack;
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    signal(SIGINT, SIG_IGN);
    dispatch_resume(source(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, ^{ finish(0); }));
    dispatch_resume(source(DISPATCH_SOURCE_TYPE_SIGNAL, SIGINT, 0, ^{ finish(0); }));
    if (!recover(actions)) return 1;
    rootfd = directory;
    if (unlinkat(rootfd, "connected", 0) && errno != ENOENT) return 1;
    dispatch_resume(source(DISPATCH_SOURCE_TYPE_VNODE, directory, DISPATCH_VNODE_WRITE, ^{ check_drain(); }));
    check_drain();
    if (!drained) {
        int server = socket(AF_UNIX, SOCK_STREAM, 0);
        if (server < 0 || fcntl(server, F_SETFD, FD_CLOEXEC) || fcntl(server, F_SETFL, O_NONBLOCK) ||
            (unlink(address.sun_path) && errno != ENOENT)) return 1;
        umask(077);
        if (bind(server, (const struct sockaddr *)&address, sizeof(address)) ||
            chmod(address.sun_path, 0600) || chown(address.sun_path, user, -1) || listen(server, 4))
            return 1;
        dispatch_resume(source(DISPATCH_SOURCE_TYPE_READ, server, 0, ^{ accept_client(server); }));
    }
    finish(run_loop(0));
    return 1;
}
