// Exercise the real dispatch timers and daemon protocol with local sockets,
// injected process and hardware observations, and in-memory power settings.
#include "../lid-guard/events.c"
#include <assert.h>

static int scans, count, lid, setting, modes, claims[3], starts, stops;
static bool drain, acknowledged;
static int wire[2];

int watchers(uid_t uid, void (*callback)(pid_t, int)) {
    (void)callback;
    assert(uid == getuid());
    ++scans;
    earliest = (int)time(NULL) + 120;
    return count;
}
struct sample observe(int n, int display) {
    assert(n > 0);
    return (struct sample){ n, lid, 1, 90, clock_gettime_nsec_np(CLOCK_MONOTONIC) / NSEC_PER_SEC, display };
}
static void listen_fake(bool on) {
    if (on) {
        assert(!port);
        ++starts;
        port = (IONotificationPortRef)&starts;
    } else if (port) {
        ++stops;
        port = NULL;
    }
}
static int read_sleep(void) { return setting; }
static bool write_sleep(bool v) { setting = v; return true; }
static int read_modes(int mask) { return modes & mask; }
static bool write_mode(enum preference p, bool v) { modes = v ? modes | p : modes & ~p; return true; }
static int owned(enum preference p) { return claims[p]; }
static bool claim(enum preference p) { assert(!claims[p]); claims[p] = 1; return true; }
static bool forget(enum preference p) { assert(claims[p]); claims[p] = 0; return true; }
static const struct operations fake = {read_sleep, write_sleep, read_modes, write_mode, owned, claim, forget};
static bool pending(void) { return drain; }
static bool ack(const struct operations *ops) {
    assert(!setting && !modes && ops == &fake);
    return acknowledged = true;
}
static void attach(void) {
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, wire));
    peer = wire[0];
    assert(!fcntl(wire[1], F_SETFL, O_NONBLOCK));
    receive_bytes(^(char value) { message(value); }, ^{ disconnect(); });
    message('H');
}
static void aggregate(int n, int deadline) {
    char buf[15];
    assert(snprintf(buf, sizeof(buf), "L%03d%010d", n, deadline) == 14);
    for (int i = 0; i < 14; ++i) message(buf[i]);
}
static void expect_command(char want) {
    char got;
    assert(read(wire[1], &got, 1) == 1 && got == want);
}
static void wait_ms(int ms) {
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, ms / 1000., false);
}
static void idle(void) {
    assert(!obsolete && !port && !quick && !delayed && !safety && !expiry && !reply && !refresh_display && !nexits);
    assert(!setting && !modes && !claims[0] && !claims[1] && !claims[2]);
}

int main(int argc, char **argv) {
    assert(argc == 2 && getuid());
    rootfd = open(argv[1], O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    assert(rootfd >= 0);
    user = getuid();
    actions = &fake;
    subscriptions = listen_fake;
    limits = (struct limits){2, 2, 20};
    draining = pending;
    disarm = ack;
    CFRunLoopSourceContext context = {.perform = noop};
    CFRunLoopSourceRef idle_source = CFRunLoopSourceCreate(NULL, 0, &context);
    CFRunLoopAddSource(CFRunLoopGetMain(), idle_source, kCFRunLoopDefaultMode);

    attach();
    cancel(&quick);
    cancel(&delayed);
    int deadline = (int)time(NULL) + 1;
    aggregate(2, deadline);
    expect_command('+');
    message('0');
    assert(active == 2 && setting && port && safety && expiry && !scans);
    aggregate(1, deadline);
    assert(active == 1 && setting && !scans);
    wait_ms(1200);
    expect_command('-');
    assert(!active && !until && !scans);
    idle();
    aggregate(1, (int)time(NULL) + 30);
    expect_command('+');
    message('1');
    assert(setting);
    safety_check();
    expect_command('S');
    expect_command('+');
    message('1');
    assert(setting && !scans);
    aggregate(0, 0);
    expect_command('-');
    idle();
    aggregate(MAX_LEASES + 1, (int)time(NULL) + 60);
    assert(!connected);
    close(wire[1]);
    attach();
    aggregate(1, (int)time(NULL) + 90000);
    assert(!connected);
    close(wire[1]);
    attach();
    message('L');
    message('x');
    assert(!connected);
    close(wire[1]);
    attach();
    aggregate(1, (int)time(NULL) + 120);
    expect_command('+');
    message('0');
    assert(setting);
    close(wire[1]);
    wait_ms(100);
    assert(!connected && !active);
    idle();
    starts = stops = scans = 0;
    attach();
    message('H');
    message('H');
    wait_ms(300);
    assert(scans == 1 && !port && !setting && !quick && delayed);
    count = 1; // Watcher created after early lock hint.
    wait_ms(1550);
    expect_command('+');
    assert(starts == 1 && !setting && reply && safety && !delayed);
    message('1');
    assert(setting && expiry && !reply);
    count = 2;
    lid = 1;
    reconcile(true);
    expect_command('+');
    message('1');
    assert(setting && !modes && starts == 1);
    message('0'); // Unsolicited snapshot.
    assert(!modes);
    message('D');
    message('D');
    wait_ms(120);
    expect_command('+');
    message('0');
    assert(setting && modes == (BATTERY | AC));
    message('D');
    wait_ms(120);
    expect_command('+');
    message('1');
    assert(setting && !modes);
    count = 1;
    wait_ms(2200);
    assert(!setting && !modes && port);
    message('0');
    assert(!setting);
    count = 0;
    reconcile(false);
    expect_command('-');
    idle();
    int before = scans;
    wait_ms(200);
    assert(scans == before && stops == 1);

    legacy = count = 1;
    lid = 0;
    reconcile(false);
    expect_command('+');
    message('0');
    assert(setting);
    reconcile(true);
    expect_command('+');
    assert(write(wire[1], "1", 1) == 1); // Queued for the old turn.
    count = 0;
    reconcile(false);
    expect_command('-');
    legacy = count = 1;
    reconcile(false);
    assert(reply && obsolete && !setting);
    wait_ms(100);
    expect_command('+');
    assert(reply && !obsolete && !setting && external == -1);
    // Both a display change and a subsequent lid event supersede in-flight reads.
    assert(write(wire[1], "D1", 2) == 2);
    wait_ms(100);
    expect_command('+');
    assert(reply && !setting);
    reconcile(true);
    message('1');
    expect_command('+');
    assert(reply && !setting);
    message('0');
    assert(setting && external == 0);
    setting = 0; // The user's manual reset must outlive the connection.
    close(wire[1]);
    wait_ms(200);
    assert(!connected && peer < 0 && state.overridden);
    idle();

    attach();
    aggregate(0, 0); // Same legacy watcher is still alive on reconnect.
    expect_command('+');
    message('0');
    assert(!setting && state.overridden);
    count = 0;
    reconcile(false);
    expect_command('-');
    assert(!state.overridden);
    legacy = count = 1;
    reconcile(false);
    expect_command('+');
    message('0');
    assert(setting);
    drain = true;
    check_drain();
    assert(acknowledged && drained && !connected);
    close(wire[1]);
    idle();
    close(rootfd);
    return 0;
}
