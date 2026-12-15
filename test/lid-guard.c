// The native test binary never calls main, pmset, observe, run or publish.
#define main daemon_main
#include "../lid-guard/main.c"
#undef main
#include <assert.h>

static const struct limits defaults = {7200, 1800, 20};
static int setting, writes;
static bool fail_off, timeout_on;
static int first_release = -1;
static void note_release(enum preference p) {
    if (first_release < 0) first_release = p;
}

static bool owned(void) {
    struct stat st;
    if (fstatat(directory, "owned", &st, AT_SYMLINK_NOFOLLOW)) {
        assert(errno == ENOENT);
        return false;
    }
    assert(S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0600);
    return true;
}
static int read_fake(void) { return setting; }
static bool write_fake(bool on) {
    assert(owned());
    if (!on) note_release(SLEEP);
    ++writes;
    if (!on && fail_off) return false;
    setting = on;
    return !(on && timeout_on);
}
static int modes, mode_writes[3], fail_enable, fail_disable;
static bool unknown_modes, ignore_write;
static int read_modes_fake(int required) { return unknown_modes ? -1 : modes & required; }
static bool write_mode_fake(enum preference p, bool on) {
    assert(ownership(p) == 1);
    if (!on) note_release(p);
    ++mode_writes[p];
    if (!on && fail_disable == (int)p) return false;
    if (!ignore_write) modes = on ? modes | p : modes & ~p;
    return !on || fail_enable != (int)p; // Simulate a failure after the setting changed.
}
static const struct operations fake = {
    read_fake, write_fake, read_modes_fake, write_mode_fake, ownership, claim, forget
};

static void tick(struct guard *g, int count, int lid, int ac, int percent, uint64_t now, int want) {
    struct sample s = {count, lid, ac, percent, now, 0};
    assert(step(g, defaults, s, &fake));
    assert(setting == want && owned() == g->armed);
}

static void intervals(void) {
    struct guard g = {0};
    tick(&g, 1, 1, 1, 90, 1, 0);
    tick(&g, 1, 0, 1, 90, 2, 1);
    tick(&g, 2, 1, 1, 90, 9000, 1);
    tick(&g, 1, 1, 0, 20, 10799, 1);
    tick(&g, 2, 1, 0, 20, 10800, 0);
    tick(&g, 3, 1, 1, 80, 10801, 0);
    tick(&g, 1, 0, 0, 80, 10802, 1);
    tick(&g, 1, 1, 0, 80, 11000, 1);
    tick(&g, 1, 1, 1, 80, 18199, 1);
    tick(&g, 1, 1, 1, 80, 18200, 0);
    tick(&g, 1, 0, 1, 80, 18201, 1);
    tick(&g, 1, 1, 1, 80, 18202, 1);
    tick(&g, 1, 1, 0, 80, 21000, 0);
    tick(&g, 1, 0, 1, 19, 21001, 0);
    tick(&g, 1, 0, 1, 20, 21002, 1);
    tick(&g, 1, 1, 1, 19, 21003, 0);
    tick(&g, 1, 1, 1, 25, 21004, 0);
    tick(&g, 1, 0, 1, 25, 21005, 1);
    tick(&g, 0, 1, 1, 25, 21006, 0);
    tick(&g, 1, 1, 1, 25, 21007, 0);
    tick(&g, 1, 0, 1, 25, 21008, 1);
    tick(&g, 1, -1, 1, 25, 21009, 0);
    tick(&g, 1, 1, 1, 25, 21010, 0);
    tick(&g, 1, 0, 1, 25, 21011, 1);
    tick(&g, 1, 0, -1, 25, 21012, 0);
    tick(&g, 1, 0, 1, 25, 21013, 1);
    tick(&g, -1, 0, 1, 25, 21014, 0);
}

static void recovery(void) {
    struct guard g = {0};
    writes = 0;
    setting = 1;
    tick(&g, 1, 0, 1, 80, 1, 1);
    tick(&g, 0, 1, 1, 80, 2, 1);
    assert(!writes && !owned());
    setting = 0;
    assert(claim(SLEEP) && !claim(SLEEP)); // crash before pmset
    assert(restore(&fake) && !writes && !owned());
    timeout_on = true;
    tick(&g, 1, 0, 1, 80, 3, 0);
    assert(writes == 2);
    timeout_on = false;
    tick(&g, 1, 0, 1, 80, 4, 1);
    setting = 0; // A manual off must persist across further samples of this turn.
    tick(&g, 1, 0, 1, 80, 4, 0);
    tick(&g, 2, 0, 1, 80, 4, 0);
    tick(&g, 0, 0, 1, 80, 4, 0);
    tick(&g, 1, 0, 1, 80, 4, 1);
    fail_off = true;
    assert(!restore(&fake) && owned() && setting == 1);
    fail_off = false;
    assert(restore(&fake) && !owned() && !setting);
    g = (struct guard){0};
    tick(&g, 1, 1, 1, 80, 5, 0);
    struct limits custom = {4, 3, 35};
    assert(step(&g, custom, (struct sample){1, 0, 1, 34, 6, 0}, &fake) && !setting);
    assert(step(&g, custom, (struct sample){1, 0, 1, 35, 7, 0}, &fake) && setting);
    assert(step(&g, custom, (struct sample){1, 1, 1, 35, 8, 0}, &fake) && setting);
    assert(step(&g, custom, (struct sample){1, 1, 1, 35, 12, 0}, &fake) && !setting);
}

static void profiles(void) {
    for (int original = 0; original <= (BATTERY | AC); ++original) {
        struct guard g = {0};
        modes = original;
        memset(mode_writes, 0, sizeof(mode_writes));
        tick(&g, 1, 0, 1, 80, 0, 1);
        assert(modes == original && !mode_writes[BATTERY] && !mode_writes[AC]);
        for (int cycle = 1; cycle <= 2; ++cycle) {
            tick(&g, 1, 1, 1, 80, cycle * 10, 1);
            tick(&g, 2, 1, 0, 80, cycle * 10 + 1, 1);
            tick(&g, 1, 1, 1, 80, cycle * 10 + 2, 1);
            assert(modes == (BATTERY | AC));
            for (int p = BATTERY; p <= AC; ++p) {
                assert(ownership(p) == !(original & p));
                assert(mode_writes[p] == ((original & p) ? 0 : cycle * 2 - 1));
            }
            tick(&g, 1, 0, 1, 80, cycle * 10 + 3, 1);
            assert(modes == original && !ownership(BATTERY) && !ownership(AC));
        }
        tick(&g, 0, 0, 1, 80, 30, 0);
        assert(modes == original);
    }
    struct guard g = {0};
    modes = 0;
    tick(&g, 1, 0, 1, 80, 1, 1);
    fail_enable = AC;
    first_release = -1;
    tick(&g, 1, 1, 1, 80, 2, 0);
    assert(first_release == SLEEP);
    assert(!modes && !ownership(BATTERY) && !ownership(AC));
    fail_enable = 0;
    tick(&g, 1, 1, 1, 80, 3, 0);
    tick(&g, 1, 0, 1, 80, 4, 1);
    unknown_modes = true;
    tick(&g, 1, 1, 1, 80, 5, 0);
    unknown_modes = false;
    tick(&g, 1, 0, 1, 80, 6, 1);
    ignore_write = true;
    tick(&g, 1, 1, 1, 80, 7, 0);
    ignore_write = false;
    tick(&g, 1, 0, 1, 80, 8, 1);
    tick(&g, 1, 1, 1, 80, 9, 1);
    modes = BATTERY; // External reset cancels closed-lid protection.
    tick(&g, 1, 1, 1, 80, 10, 0);
    assert(!modes);
    tick(&g, 1, 0, 1, 80, 11, 1);
    tick(&g, 1, 1, 1, 80, 12, 1);
    fail_disable = BATTERY;
    assert(!step(&g, defaults, (struct sample){1, 0, 1, 80, 13, 0}, &fake));
    assert(!setting && !owned() && modes == BATTERY && ownership(BATTERY) && !ownership(AC));
    fail_disable = 0;
    assert(recover(&fake) && !modes && !ownership(BATTERY));
    tick(&g, 1, 0, 1, 80, 14, 1);
    tick(&g, 1, 1, 1, 80, 15, 1);
    first_release = -1;
    assert(recover(&fake) && !modes && !setting); // Simulated restart.
    assert(first_release == SLEEP);
    assert(claim(AC) && recover(&fake) && !ownership(AC)); // Crash before write.
    const struct sample release[] = {
        {0, 1, 1, 80, 3, 0}, {1, 1, 1, 19, 3, 0}, {1, -1, 1, 80, 3, 0},
        {1, 1, -1, 80, 3, 0}, {1, 1, 0, 80, 1802, 0}, {1, 1, 1, 80, 7202, 0}
    };
    for (size_t i = 0; i < sizeof(release) / sizeof(*release); ++i) {
        g = (struct guard){0};
        tick(&g, 1, 0, 1, 80, 1, 1);
        tick(&g, 1, 1, 1, 80, 2, 1);
        first_release = -1;
        assert(step(&g, defaults, release[i], &fake));
        assert(first_release == SLEEP);
        assert(!setting && !modes && !owned() && !ownership(BATTERY) && !ownership(AC));
    }
    g = (struct guard){0};
    tick(&g, 1, 0, 1, 80, 1, 1);
    tick(&g, 1, 1, 1, 80, 2, 1);
    setting = 0;
    tick(&g, 1, 1, 1, 80, 3, 0);
    assert(!modes);
    g = (struct guard){0};
    tick(&g, 1, 0, 1, 80, 1, 1);
    tick(&g, 1, 1, 1, 80, 2, 1);
    unknown_modes = true;
    assert(!step(&g, defaults, (struct sample){1, 1, 1, 80, 3, 0}, &fake));
    assert(!setting && !owned() && ownership(BATTERY) && ownership(AC));
    unknown_modes = false;
    assert(recover(&fake) && !modes);
}

static void hotplug(void) {
    for (int original = 0; original <= (BATTERY | AC); ++original) {
        struct guard g = {0};
        modes = original;
        memset(mode_writes, 0, sizeof(mode_writes));
        assert(step(&g, defaults, (struct sample){1, 0, 1, 80, 1, 1}, &fake));
        assert(step(&g, defaults, (struct sample){1, 1, 1, 80, 2, 1}, &fake));
        assert(setting && modes == original && !mode_writes[BATTERY] && !mode_writes[AC]);
        tick(&g, 1, 1, 1, 80, 300, 1);
        assert(modes == (AC | BATTERY));
        assert(step(&g, defaults, (struct sample){2, 1, 0, 80, 1600, 1}, &fake));
        assert(setting && modes == original && !ownership(BATTERY) && !ownership(AC));
        tick(&g, 1, 1, 0, 80, 1801, 1);
        assert(modes == (AC | BATTERY) && g.since == 2);
        tick(&g, 1, 1, 0, 80, 1802, 0);
        assert(modes == original);
        assert(step(&g, defaults, (struct sample){1, 1, 1, 80, 1803, 1}, &fake));
        assert(!setting && modes == original);
        tick(&g, 1, 0, 0, 80, 1804, 1);
        tick(&g, 1, 1, 0, 80, 1805, 1);
        assert(step(&g, defaults, (struct sample){1, 1, 0, 80, 1806, -1}, &fake));
        assert(!setting && modes == original);
    }
    modes = 0;
}

static const char *bad_profile;
static int readable;
static int partial_snapshot(int required) {
    char output[512];
    snprintf(output, sizeof(output), "%s%s Power:\n lowpowermode %d\n",
             bad_profile, readable == AC ? "AC" : "Battery", !!(modes & readable));
    return parse_modes(output, required);
}

static void independent_recovery(void) {
    struct operations partial = fake;
    partial.read_modes = partial_snapshot;
    const char *invalid[] = {"", "lowpowermode 2\n", "lowpowermode 1\nlowpowermode 0\n",
        "lowpowermode 1\npowermode 2\n", "lowpowermode 1\nhighpowermode 1\n"};
    for (readable = BATTERY; readable <= AC; ++readable) {
        int other = readable == AC ? BATTERY : AC;
        const char *name = other == AC ? "AC" : "Battery";
        for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid) + 2; ++i) {
            char bad[256] = "";
            if (i == 1) snprintf(bad, sizeof(bad), "%s Power:\nlowpowermode 1\n%s Power:\nlowpowermode 1\n", name, name);
            if (i >= 2) snprintf(bad, sizeof(bad), "%s Power:\n%s", name, invalid[i-2]);
            bad_profile = bad;
            assert(claim(SLEEP) && claim(AC) && claim(BATTERY));
            setting = 1;
            modes = BATTERY | AC;
            int old_writes = mode_writes[other];
            assert(partial_snapshot(BATTERY | AC) == -1);
            assert(!recover(&partial));
            assert(!setting && !owned() && modes == other);
            assert(!ownership(readable) && ownership(other) && mode_writes[other] == old_writes);
            assert(recover(&fake) && !modes && !ownership(other));
        }
    }
}

#define HASH "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define SCRIPT "/plugins/cache/agent-awake-local/agent-awake/0.1.0/scripts/agent-turn-awake.sh"
static void parsing(void) {
    char *a[] = {"/bin/sh", "/Users/test/.codex" SCRIPT, "wait", "codex",
        "/var/folders/x/T/md-review-turn-awake/codex-" HASH "/main-" HASH "-1234-456.active",
        "0", "1797329619"};
    assert(watcher(a, "/Users/test", 501, 1797286419));
    assert(!watcher(a, "/Users/other", 501, 1797286419));
    assert(!watcher(a, "/Users/test", 501, 1797329619));
    a[3] = "claude";
    assert(!watcher(a, "/Users/test", 501, 1797286419));
    a[1] = "/Users/test/.claude" SCRIPT;
    a[4] = "/tmp/md-review-turn-awake/claude-" HASH "/child-" HASH "-1234-456.active";
    assert(watcher(a, "/Users/test", 501, 1797286419));
    a[4] = "/private/tmp/md-review-turn-awake-501/claude-" HASH "/child-" HASH "-1234-456.active";
    assert(watcher(a, "/Users/test", 501, 1797286419));
    assert(!watcher(a, "/Users/test", 50, 1797286419));
    assert(!watcher(a, "/Users/test", 502, 1797286419));
    a[4] = "/tmp/md-review-turn-awake/claude-" HASH "/child-123.active";
    assert(!watcher(a, "/Users/test", 501, 1797286419));
    assert(parse_setting((char[]){" sleep 1\n SleepDisabled\t\t0\n"}) == 0);
    assert(parse_setting((char[]){" SleepDisabled 1\n"}) == 1);
    assert(parse_setting((char[]){" SleepDisabled 1 junk\n"}) == -1);
    assert(parse_setting((char[]){" SleepDisabled 0\n SleepDisabled 1\n"}) == -1);
    assert(parse_setting((char[]){"sleep 1\n"}) == -1);
    assert(parse_modes((char[]){"Battery Power:\n sleep 1\n lowpowermode 0\nAC Power:\n lowpowermode 1\n"}, BATTERY | AC) == AC);
    assert(parse_modes((char[]){" AC Power:\n lowpowermode 0\nBattery Power:\n lowpowermode\t1\n"}, BATTERY | AC) == BATTERY);
    assert(parse_modes((char[]){"AC Power:\n lowpowermode 0\n"}, BATTERY | AC) == -1);
    assert(parse_modes((char[]){"Battery Power:\nlowpowermode 0\nAC Power:\nlowpowermode 1\npowermode 2"}, BATTERY | AC) == -1);
    assert(parse_modes((char[]){"Battery Power:\nlowpowermode 0\nAC Power:\nlowpowermode 1\nhighpowermode 1"}, BATTERY | AC) == -1);
    assert(parse_modes((char[]){"Battery Power:\nlowpowermode 2\nAC Power:\nlowpowermode 0"}, BATTERY | AC) == -1);
    assert(parse_modes((char[]){"Battery Power:\nlowpowermode 0\nlowpowermode 0\nAC Power:\nlowpowermode 0"}, BATTERY | AC) == -1);
    assert(parse_modes((char[]){"Battery Power:\nlowpowermode 0\nAC Power:\nlowpowermode 0 junk"}, BATTERY | AC) == -1);
    assert(parse_modes((char[]){"Battery Power:\nlowpowermode 0\nUPS Power:\nAC Power:\nlowpowermode 1"}, BATTERY | AC) == -1);
}

int main(int argc, char **argv) {
    assert(getuid() && argc == 2);
    directory = open(argv[1], O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    assert(directory >= 0 && !flock(directory, LOCK_EX | LOCK_NB));
    intervals();
    recovery();
    profiles();
    hotplug();
    independent_recovery();
    parsing();
    assert(!owned());
    assert(claim(SLEEP));
    setting = 1;
    assert(claim(AC));
    modes = AC;
    assert(marker("drain", false) && draining());
    fail_off = true;
    first_release = -1;
    assert(!disarm(&fake) && owned() && setting == 1 && !modes && !ownership(AC));
    assert(first_release == SLEEP);
    assert(faccessat(directory, "drained", F_OK, 0) && errno == ENOENT);
    fail_off = false;
    assert(disarm(&fake) && !owned() && !setting);
    assert(!faccessat(directory, "drained", F_OK, 0));
    assert(!claim(SLEEP)); // No rearm, even after an interrupted uninstall and restart.
    setting = 1;
    assert(disarm(&fake) && setting == 1); // External 1, no journal.
    assert(!unlinkat(directory, "drained", 0) && !unlinkat(directory, "drain", 0));
    int agent = openat(directory, "relay.plist", O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(agent >= 0 && agent_plist(agent, 501) > 0 && !close(agent));
    assert(plist(STDOUT_FILENO, 501, defaults) > 0);
}
