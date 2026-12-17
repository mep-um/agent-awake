# Internals, behavior, and contributing

[Back to the Agent Awake README](../README.md)

These notes describe the source in this checkout. The plugin payload and native listener have separate lifecycles. Plugin manifests carry the plugin version. `lid-guard.sh` compiles the listener from the checkout and installs it separately. The wrapper installs the listener only when it is absent, then reuses a connected listener. `./install.sh update` can therefore update a plugin release while the listener remains on a different build. Update changed listener code with the separate uninstall and install steps in [Closed-lid safety and recovery](closed-lid-safety.md#update-the-native-listener).

## Runtime overview

Claude and Codex hooks call `plugins/agent-awake/scripts/agent-turn-awake.sh`. It hashes session and turn keys and asks the installed helper to create or release a lease. It stores no prompt text or raw conversation identifier. The login relay watches the per-user `agent-awake-turns` directory under the default macOS temporary directory, aggregates active turns, and owns three bounded macOS power assertions. The privileged daemon checks the relay's identity and aggregate, enforces the deadline, limits the total to 256 active leases, and monitors lid, display, battery, and power state.

The daemon leaves a pre-existing `SleepDisabled=1` alone. Before changing a zero, it writes a root-only ownership journal. Low Power Mode uses separate battery and AC journals. On stop or restart the daemon restores settings recorded in those journals and retains ownership records when it cannot verify restoration. The relay and daemon use a local socket and check peer identity. The daemon does not open user lease files or run commands from the relay. A program running as the login user can still imitate activity, so the mechanism assumes a trusted account.

### Installed files

| Location | Purpose |
| --- | --- |
| `/private/var/db/local.agent-awake.lid-guard` | Root-owned executable, local socket and recovery records named `owned`, `battery-owned` and `ac-owned` |
| `/Library/LaunchDaemons/local.agent-awake.lid-guard.plist` | System job that supervises the daemon |
| `~/Library/LaunchAgents/local.agent-awake.lid-guard.relay.plist` | Link that starts the relay in the installing user's graphical session |

The listener also watches legacy 0.1.0 markers in `md-review-turn-awake` under the default user temporary directory and in `/private/tmp/md-review-turn-awake-UID`, where `UID` is the numeric user ID. Custom cache paths can prevent legacy detection. A default-profile 0.2.1 stop can clear matching old markers. Keep old releases available until sessions using them have ended.

## Hook completion and interruption behavior

- Claude starts leases for prompts, tool use, and child starts. Stop, StopFailure, SubagentStop, idle notification, and SessionEnd release matching work.
- Codex starts leases for prompts and model requests, and pairs child start and stop events. The `Stop`, `Interrupt` and `SessionEnd` events release matching work. Repeated starts keep the original deadline. A late stop cannot clear a newer turn. The 16 most recently completed turn keys in a session suppress late model requests. Independent sessions and child scopes retain separate leases.
- If a client omits a stop event, protection can remain active until the owning process exits or the lease expires. If the relay cannot identify the owner, it relies on matching events and the deadline.
- A shared Codex server can outlive its client. A Stop hook that continues the same turn can look like a late model request for a completed turn. Suppression can leave that continuation unprotected. Resuming work without a fresh start can also leave it without a lease.
- For Claude, the relay watches for a direct `/usr/bin/caffeinate` child of the owning process on attachment, forks, child execs, and exits. After it observes one, it allows five seconds for a replacement after the inhibitor exits. The marker retains this state and any pending deadline across listener restarts.
- Headless Claude sessions without an observed `caffeinate` process rely on matching stop events, owner exit and lease expiry.
- While work is active, a 30-second safety check revalidates leases and their owners. The relay sends the aggregate lease count and deadline to the daemon.
- Bare sessions, disabled hooks or plugins, remote execution, and sessions that have not loaded the plugin receive no local protection.

The default lease expires after 12 hours to recover from a missing end event. See [Profiles, preferences, and manual setup](profiles-and-config.md#configure-turn-leases) for configuration.

## Run contributor checks

The ordinary macOS suite uses simulated assertions, temporary fixtures, and test-owned processes. It exercises the event loop, hook definitions, concurrent writes, cleanup, restart deadlines, owner exit, Claude inhibitor replacement, closed-lid power changes, and the guard protocol. It does not establish physical closed-lid behavior.

With Node.js, Apple Command Line Tools, and macOS, run the relevant suite from the repository root.

```sh
node --test test/install.mjs test/lid-guard.mjs test/lifecycle.mjs
```

`test/lid-guard.mjs` specifically covers guard policy, journals, watcher arguments, event handling, and installation using temporary fixtures and simulated power and launchd operations. These checks do not require administrator access.

The opt-in lifecycle check briefly creates real macOS power assertions using a test-owned Claude fixture. It does not connect to the installed daemon, launch an agent, or change saved power settings. It matches all three assertion types to the test listener PID. Store its evidence in a private directory.

```sh
awake_evidence="$(mktemp -d /private/tmp/agent-awake-evidence.XXXXXX)"
AGENT_TURN_AWAKE_TEST=1 AGENT_AWAKE_EVIDENCE_DIR="$awake_evidence" \
  node --test test/lifecycle.mjs
```

### Check an installed build

1. Compare the SHA-256 of the installed `scripts/agent-turn-awake.sh` in each client with the [source helper](../plugins/agent-awake/scripts/agent-turn-awake.sh). Confirm the client loaded the expected hooks.
2. [Verify a real turn](../README.md#verify-a-real-turn) in your own session. Look for a rise in the lease count and use `pmset -g assertions` to check for `PreventUserIdleSystemSleep`, `PreventUserIdleDisplaySleep` and `UserIsActive` under Agent Awake.
3. Confirm the assertions disappear when the last tracked turn ends. Leave other users' sessions alone.

See the official [Claude hook execution guide](https://code.claude.com/docs/en/hooks) and [Codex plugin hooks and trust guide](https://learn.chatgpt.com/docs/hooks#plugin-bundled-hooks).
