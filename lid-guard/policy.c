#include "guard.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int number(const char *text, int maximum) {
    if (!*text || strspn(text, "0123456789") != strlen(text)) return -1;
    long n = strtol(text, NULL, 10);
    return n > maximum ? -1 : (int)n;
}

static bool hash(const char *s) {
    return strspn(s, "0123456789abcdef") == 64;
}

// Match the installed 0.1.0 wait protocol. Never open a path supplied by a process.
bool watcher(char **a, const char *home, uid_t uid, int64_t now) {
    if (strcmp(a[0], "/bin/sh") || strcmp(a[2], "wait") ||
        (strcmp(a[3], "codex") && strcmp(a[3], "claude"))) return false;
    char path[PATH_MAX];
    int len = snprintf(path, sizeof(path),
        "%s/.%s/plugins/cache/agent-awake-local/agent-awake/0.1.0/scripts/agent-turn-awake.sh",
        home, a[3]);
    if (len < 0 || len >= (int)sizeof(path) || strcmp(a[1], path)) return false;
    const char *namespace = "/md-review-turn-awake/";
    const char *p = strstr(a[4], namespace);
    if (*a[4] != '/') return false;
    if (p) {
        p += strlen(namespace);
    } else {
        char fallback[80];
        snprintf(fallback, sizeof(fallback), "/private/tmp/md-review-turn-awake-%u/", uid);
        if (strncmp(a[4], fallback, strlen(fallback))) return false;
        p = a[4] + strlen(fallback);
    }
    size_t n = strlen(a[3]);
    if (strncmp(p, a[3], n) || p[n] != '-' || !hash(p + n + 1)) return false;
    p += n + 65;
    if (!strncmp(p, "/main-", 6)) p += 6;
    else if (!strncmp(p, "/child-", 7)) p += 7;
    else return false;
    if (!hash(p) || p[64] != '-') return false;
    p += 65;
    size_t digits = strspn(p, "0123456789");
    if (!digits || p[digits] != '-') return false;
    p += digits + 1;
    digits = strspn(p, "0123456789");
    int deadline = number(a[6], INT_MAX);
    return digits && !strcmp(p + digits, ".active") && number(a[5], INT_MAX) >= 0 &&
           deadline > now && deadline - now <= 86400;
}

int parse_setting(char *output) {
    int result = -1;
    for (char *line; (line = strsep(&output, "\n")); ) {
        char key[64], value[16], extra;
        int fields = sscanf(line, "%63s %15s %c", key, value, &extra);
        if (fields < 1 || strcmp(key, "SleepDisabled")) continue;
        if (fields != 2 || result != -1 || (strcmp(value, "0") && strcmp(value, "1"))) return -1;
        result = value[0] - '0';
    }
    return result;
}

// Activation needs two complete profiles. For recovery validate each owned
// profile independently, ignoring the contents of the other named section.
int parse_modes(char *output, int required) {
    int section = 0, headers = 0, seen = 0, modes = 0;
    for (char *line; (line = strsep(&output, "\n")); ) {
        line += strspn(line, " \t");
        size_t len = strlen(line);
        if (len && line[len-1] == '\r') line[--len] = 0;
        while (len && (line[len-1] == ' ' || line[len-1] == '\t')) line[--len] = 0;
        if (!len) continue;
        if (!strcmp(line, "Battery Power:") || !strcmp(line, "AC Power:")) {
            section = *line == 'B' ? BATTERY : AC;
            if ((required & section) && (headers & section)) return -1;
            headers |= section;
            continue;
        }
        if (!section) return -1;
        if (!(required & section)) continue;
        if (strchr(line, ':') || strchr(line, '\r')) return -1;
        char key[64], value[16], extra;
        int fields = sscanf(line, "%63s %15s %c", key, value, &extra);
        if (fields < 1 || !strcmp(key, "powermode") || !strcmp(key, "highpowermode")) return -1;
        if (strcmp(key, "lowpowermode")) continue;
        if (fields != 2 || (seen & section) || (strcmp(value, "0") && strcmp(value, "1"))) return -1;
        seen |= section;
        if (*value == '1') modes |= section;
    }
    return seen == required ? modes : -1;
}

static bool enable_modes(const struct operations *ops, bool first) {
    int modes = ops->read_modes(BATTERY | AC);
    if (modes < 0) return false;
    // An external change during the interval cancels protection. Never fight it.
    if (!first) return modes == (BATTERY | AC);
    for (int p = BATTERY; p <= AC; ++p) {
        if (modes & p) continue;
        if (!ops->claim(p) || !ops->write_mode(p, true)) return false;
        modes = ops->read_modes(BATTERY | AC);
        if (modes < 0 || !(modes & p)) return false;
    }
    return modes == (BATTERY | AC);
}

static bool restore_mode(const struct operations *ops, enum preference p) {
    int owned = ops->owned(p);
    if (owned != 1) return owned == 0;
    int modes = ops->read_modes(p);
    if (modes < 0) return false; // Keep the journal instead of guessing on a different profile format.
    if (modes & p) {
        if (!ops->write_mode(p, false)) return false;
        modes = ops->read_modes(p);
        if (modes < 0 || (modes & p)) return false;
    }
    return ops->forget(p);
}

static bool restore_modes(const struct operations *ops) {
    bool battery = restore_mode(ops, BATTERY);
    bool ac = restore_mode(ops, AC);
    return battery && ac;
}

bool recover(const struct operations *ops) {
    int owned = ops->owned(SLEEP);
    bool sleep = owned == 1 ? restore(ops) : owned == 0;
    bool modes = restore_modes(ops);
    return sleep && modes;
}

// Called only with our durable claim. Even if a read fails, try to undo the write.
// Keep the claim until we observe zero, including after a timed-out command.
bool restore(const struct operations *ops) {
    if (ops->read_setting() != 0) {
        if (!ops->write_setting(false) || ops->read_setting() != 0) return false;
    }
    return ops->forget(SLEEP);
}

bool step(struct guard *g, struct limits l, struct sample s, const struct operations *ops) {
    if (s.watchers == 0) g->overridden = false;
    bool eligible = !g->overridden && s.watchers > 0 && s.percent >= l.minimum && s.percent <= 100 &&
                    s.ac >= 0 && s.closed >= 0 && (s.external == 0 || s.external == 1);
    bool was_closed = g->closed;
    if (s.closed == 1 && !was_closed) g->since = s.now;
    g->closed = s.closed == 1;
    // A closed lid may only continue an already armed, uninterrupted interval.
    if (g->closed && (!g->armed || s.now - g->since >= (uint64_t)(s.ac ? l.ac : l.battery)))
        eligible = false;
    if (g->armed) {
        int current = ops->read_setting();
        bool saving = g->closed && !s.external;
        if (eligible && current == 1 && saving && enable_modes(ops, !g->saving)) {
            g->saving = true;
            return true;
        }
        if (eligible && current == 1 && !saving) {
            if (!g->saving) return true;
            g->saving = false;
            if (restore_modes(ops)) return true;
            // Reopening normally keeps the guard armed. Failed mode recovery
            // requires a supervised retry, so release sleep before exiting.
            g->armed = false;
            restore(ops);
            return false;
        }
        g->armed = g->saving = false;
        if (current == 0) g->overridden = s.watchers != 0;
        // Never delay a safety release behind profile reads or writes.
        bool sleep = current == 0 ? ops->forget(SLEEP) : restore(ops);
        bool modes = restore_modes(ops);
        return sleep && modes;
    }
    if (!eligible || ops->read_setting() != 0) return true;
    if (!ops->claim(SLEEP)) return false;
    if (!ops->write_setting(true) || ops->read_setting() != 1) return restore(ops);
    g->armed = true;
    return true;
}
