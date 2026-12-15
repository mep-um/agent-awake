#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#define LABEL "local.agent-awake.lid-guard"
#define ROOT "/private/var/db/" LABEL
#define PROGRAM ROOT "/Agent Awake"
#define PLIST "/Library/LaunchDaemons/" LABEL ".plist"

struct limits { int ac, battery, minimum; };
struct sample { int watchers, closed, ac, percent; uint64_t now; int external; };
struct guard { bool armed, closed, overridden, saving; uint64_t since; };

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
int watchers(uid_t uid, void (*found)(pid_t, int));
struct sample observe(int count, int external);
int external_display(void);
int relay(uid_t uid);
int probe(const char *path);
int supervise(uid_t uid, int directory, struct limits limits, const struct operations *ops,
              bool (*draining)(void), bool (*disarm)(const struct operations *));
int parse_modes(char *output, int required);
int parse_setting(char *output);

#define MAX_LEASES 256
int turn(char **args);
void listen_turns(void (*publish)(int count, int deadline));
void refresh_turns(void);
