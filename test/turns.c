// Compiled into a temporary, unprivileged fixture. No daemon socket, service
// paths, power settings or real assertions in the ordinary test build.
#include "../lid-guard/turns.c"
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>

static void publish(int count, int deadline) {
    printf("%d %d\n", count, deadline);
    fflush(stdout);
}

static int fixture_owner(void) {
    extern char **environ;
    pid_t pid = 0;
    for (int ch; (ch = getchar()) != EOF; ) {
        if (ch == '!') {
            if (system("echo '{\"session_id\":\"owner-fixture\",\"hook_event_name\":\"UserPromptSubmit\"}' | \"$CLAUDE_PLUGIN_ROOT/scripts/agent-turn-awake.sh\" start claude")) return 1;
        } else if (ch == '+' && !pid) {
#ifdef MOCK_ASSERTIONS
            char *args[] = {TURN_FIXTURE "/inhibitor", "20", NULL};
#else
            char *args[] = {"/usr/bin/caffeinate", "-i", "-t", "20", NULL};
#endif
            if (posix_spawn(&pid, args[0], NULL, NULL, args, environ)) return 1;
        } else if (ch == '-' && pid) {
            if (waitpid(pid, NULL, WNOHANG) != 0) return 1;
            kill(pid, SIGTERM);
            if (waitpid(pid, NULL, 0) != pid) return 1;
            pid = 0;
        }
        printf("%d\n", pid);
        fflush(stdout);
    }
    if (pid) {
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (!getuid() || argc < 2) return 77;
    if (argc == 9 && !strcmp(argv[1], "turn")) return turn(argv + 2);
    if (!strcmp(argv[1], "20")) { sleep(20); return 0; }
    if (!strcmp(argv[1], "owner")) return fixture_owner();
    if (strcmp(argv[1], "listen")) return 64;
    alarm(85);
    listen_turns(publish);
    dispatch_main();
}
