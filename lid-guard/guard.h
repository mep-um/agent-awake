#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#define LABEL "local.agent-awake.lid-guard"
#define ROOT "/private/var/db/" LABEL
#define PROGRAM ROOT "/guard"
#define PLIST "/Library/LaunchDaemons/" LABEL ".plist"

struct limits { int ac, battery, minimum; };
struct sample { int watchers, closed, ac, percent; uint64_t now; };
struct guard { bool armed, closed, overridden; uint64_t since; };

// Profile values double as bits in a successful pmset -g custom snapshot.
enum preference { SLEEP = 0, BATTERY = 1, AC = 2 };

struct operations {
    int (*read_setting)(void);
    bool (*write_setting)(bool);
    int (*read_modes)(int required);
    bool (*write_mode)(enum preference, bool);
    int (*owned)(enum preference);
    bool (*claim)(enum preference);
    bool (*forget)(enum preference);
};

bool recover(const struct operations *ops);
bool restore(const struct operations *ops);
bool step(struct guard *g, struct limits limits, struct sample s, const struct operations *ops);
int number(const char *text, int maximum);
bool watcher(char **args, const char *home, uid_t uid, int64_t now);
int watchers(uid_t uid);
struct sample observe(uid_t uid);
int parse_modes(char *output, int required);
int parse_setting(char *output);
