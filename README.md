# Agent Awake

Keep a local Mac awake while Claude Code or Codex is working, then restore normal
idle behavior when the tracked turn finishes. This plugin prevents idle system
sleep and display sleep and suppresses the automatic screen saver. It does not
change saved macOS timeouts, explicit locking/sleep, or closed-lid behavior.

One shared shell helper has separate Claude and Codex hook definitions. Enabled
hooks run automatically through the agent runtime; no skill invocation is needed.
User-level installation makes the plugin available across projects. Plugins and
hooks can still be disabled, and Codex requires native hook trust. This is a
personal setting, not an administrator-enforced policy.

This is an unreleased macOS development package maintained in a private
repository. No public license has been selected or public release made. Source
validation, native installation and activation are separate checks.

## Run manually from your dot

Tell your dot:

> On my connected Mac, run
> `/Users/mepum/development/agent-awake/keep-awake.sh 4`
> to keep it awake for four hours. Report the result.

Or run it yourself from this directory:

```sh
./keep-awake.sh 4  # four hours
./keep-awake.sh    # default: 12 hours
```

The optional argument is a number of whole hours from 1 to 24, defaulting to 12
when omitted. The script starts a temporary job in the logged-in user's macOS session,
verifies the three `caffeinate -diu` power assertions, and returns. It prints
the PID, duration, and job label. macOS owns the process after the invoking
command exits. The job unregisters itself at the time limit and is not installed
at login. Each invocation is independent; run it once for the period you want
covered.

This is manual: no installation, skill, hook activation or saved macOS settings
change is needed. It works separately from the automatic plugin described below
and does not read the plugin's configuration. The dot must run it on the connected
Mac, through a local task with shell access, while the Mac is still reachable.
If the local task blocks access to the user’s launchd session, approve that
specific keep-awake command or run it from a Terminal window on the Mac.
Keep the ChatGPT app and browser open, the Mac plugged in, and a laptop lid open.

`state=active` verifies power assertions, not browser/computer-control permissions
or whether the desktop is unlocked. `caffeinate` cannot unlock the Mac or override
closed-lid sleep. If you need ChatGPT to control a locked desktop, configure its
separate **Settings > Computer Use > Locked use** option where available. See
[Computer Use](https://learn.chatgpt.com/docs/computer-use#locked-use) and
[dot local tasks](https://learn.chatgpt.com/docs/dots/tasks-and-memory#assigned-work).
Try a small computer/browser task before leaving. You can inspect the active
assertions later with `pmset -g assertions`, matching the printed PID. To stop
early, run `launchctl bootout gui/$(id -u)/<job-label>` using the exact label
printed by the script. Never use `killall caffeinate`, which affects other work.

## Optional closed-lid guard

For a Mac laptop with the **0.1.0** plugins already working, this separate
system daemon can temporarily set `pmset disablesleep 1`. Only active plugin
watchers can arm the guard. A standalone `caffeinate` command cannot.
This is a machine-wide power change that can interfere
with manual sleep even while the lid is open. Keep the Mac ventilated, never
carry it awake in a bag, and keep a charger available. It cannot unlock the
desktop, guarantee remote control, or override every macOS sleep condition.

From a trusted checkout with Apple Command Line Tools installed, run these
commands as your normal login user, without prefixing them with sudo.

```sh
./lid-guard.sh status    # read-only probe, also works before installation
./lid-guard.sh install   # asks for administrator authorization
```

Installation builds with Apple's clang as your user. It installs a root-owned
binary in `/private/var/db/local.agent-awake.lid-guard` and a KeepAlive job in
`/Library/LaunchDaemons/local.agent-awake.lid-guard.plist`. It leaves the
plugin cache, trust settings and hooks alone. The daemon checks only the
installing user's watcher processes and their direct caffeinate children. It
matches the default `~/.codex` and `~/.claude` cache paths, the wait arguments
and lease deadline. Custom paths and different releases need a fresh check.
Process arguments are activity hints, not authentication. Other programs
running as that user could imitate them. The daemon never executes their paths.

With a turn active, **wait for** `./lid-guard.sh status` **before closing the lid**.
Look for `daemon=running journal=present drain=absent`, a positive watcher
count, `lid=open`, the expected power source and charge, and `SleepDisabled=1`.
These are momentary clues. During a restart, the journal and power setting
can belong to a crashed instance even when launchd reports a running process.
The probe checks watchers for the calling user and cannot verify which daemon
armed the setting. Repeat after several polling intervals and wait for stable
readings. Treat unknown values and pending removal as unprotected. Check
again after the last turn ends for absent journals, `SleepDisabled=0` and
your original `lowPowerBattery` and `lowPowerAC` values. Do a supervised
short trial before relying on actual lid behavior.

- The guard polls about every two seconds and must arm while open. The first
  observed closure starts one shared clock for all overlapping turns. It counts
  time asleep. AC allows two hours and battery allows 30 minutes. Changing
  source applies the new limit to the entire elapsed interval.
- On closure during a protected turn, the guard enables **Low Power Mode**
  for both battery and AC so switching sources keeps it active. It changes
  only profiles that were off. Reopening the lid restores those profiles
  while keeping the turn awake. Closing again starts a new interval with
  a fresh check of both profiles. Low Power Mode may reduce performance.
- Both profiles must report a single `lowpowermode` value of 0 or 1 in
  `pmset -g custom`. Other power mode formats are unsupported. If the guard
  cannot confirm both modes or detects a manual reset during closure, it
  gives up closed-lid protection and attempts to restore its changes.
- Below 20% charge, even on AC, or on missing telemetry, expiry or the last
  watcher ending, the guard restores its changes. It cannot rearm while closed,
  even after a restart. Reopen the lid to begin another interval. The plugin's
  normal 12-hour turn lease stays in effect independently.
- To customize at installation, use, for example,
  `./lid-guard.sh install --ac-seconds 3600 --battery-seconds 900 --min-battery 30`.
  Limits are whole seconds from 1 to 86400 and a percentage from 1 to 100.
  Uninstall first to change these values or replace the binary.

The daemon leaves a pre-existing `SleepDisabled=1` alone. Before changing
each zero it creates a separate root-only journal in its installation directory.
The sleep journal is `owned`. Low Power Mode uses `battery-owned` and
`ac-owned`. On stop or restart it checks those records and retries recovery
through launchd if restoration fails. A crash can leave sleep disabled or
Low Power Mode enabled until recovery succeeds. When protection ends, the
guard restores sleep first and then each readable profile independently.
If the Mac sleeps immediately, the remaining cleanup resumes on wake.
An unreadable profile keeps its journal for a later retry. Avoid other tools that
write these settings concurrently. macOS has no ownership token for these
switches, so simultaneous writes cannot be distinguished. An observed manual
reset of `SleepDisabled` to zero while armed suppresses rearming until the daemon
sees no watchers or restarts.

Run `./lid-guard.sh uninstall` to request permanent disarm and restore any
recorded change before unloading the service and removing the installed files.
The request survives restarts. If the guard cannot confirm disarm within
30 seconds, uninstall leaves launchd supervision in place for recovery.
Retry uninstall after any interruption or failed recovery. Also use this
command after an interrupted installation that copied the binary. If only an
empty installation directory remains after an interruption, inspect it first and use
`sudo rmdir /private/var/db/local.agent-awake.lid-guard` to remove it.
Removing the plugins alone does not uninstall the daemon.

Run `node --test test/lid-guard.mjs` from the repository root to test the
policy, journal, watcher arguments and installer with temporary fixtures and
simulated power and launchd operations. The tests require no admin access and
do not establish physical closed-lid behavior.

## Install a local release

Use a fixed release copy so editing or switching branches in this repository
cannot change live Claude hooks. Claude uses a local marketplace in place;
Codex keeps its own installed copy. From the repository root:

```sh
awake_release="$HOME/.local/share/agent-awake/releases/0.1.0"
# Choose a new version directory for an update; do not overwrite an active release.
mkdir -p "$awake_release"
tar -cf - .agents .claude-plugin plugins README.md config.example.json |
  tar -xf - -C "$awake_release"
claude plugin marketplace add "$awake_release" --scope user
claude plugin install agent-awake@agent-awake-local --scope user
codex plugin marketplace add "$awake_release"
codex plugin add agent-awake@agent-awake-local
```

In Codex, open `/hooks` and review/trust this plugin's seven definitions. Installing
alone does not approve hooks. A changed plugin script requires renewed trust.
In an existing Claude session use `/reload-plugins` when it is convenient, or
start a new session. Do not assume that installation refreshed a running session.
Verify the loaded plugin before removing any old keep-awake configuration.

## Configure

Both installations read `~/.config/agent-awake/config.json`, or
`$XDG_CONFIG_HOME/agent-awake/config.json` when XDG_CONFIG_HOME is set. Copy
`config.example.json` there to make preferences explicit:

```json
{
  "enabled": true,
  "maxTurnSeconds": 43200
}
```

`enabled: false` prevents new assertions. It does not cancel an existing lease.
The lease limit is an integer from 1 to 86400 seconds, defaulting to 43200 (12h).
Existing assertions retain their original deadline. Stop and cleanup ignore this
configuration, so changing preferences does not prevent normal release. Missing,
malformed or invalid fields use the built-in default; only the JSON boolean false
turns protection off. There is no stdout output from the hook.

`AGENT_AWAKE_CONFIG` selects another config file. Lease precedence is
`AGENT_TURN_AWAKE_MAX_SECONDS`, the legacy `MD_REVIEW_TURN_AWAKE_MAX_SECONDS`,
then the config file, then the default. An invalid selected value uses the default.
Use each harness's native plugin enable/disable settings for project-specific
preferences. Disabling/uninstalling hooks during a turn may remove its Stop
callback; an existing assertion can then remain until its owner exits or its lease
expires. Prefer finishing active work first.

## Behavior and limits

- Claude starts on prompts, tool use and child starts; Stop, StopFailure,
  SubagentStop, idle notification and SessionEnd release matching work.
- Codex also uses PreModelRequest for automatic turns, plus Interrupt and paired
  child events. Repeated starts are idempotent and late stops cannot clear a newer
  turn. Independent sessions and child scopes have separate assertions.
- This package depends on the installed harness delivering those events. It does
  not claim exhaustive native subagent resume/cancel or internal request-order
  coverage. Native Claude interruption detection depends on an inhibitor actually
  observed in the owning process; headless operation uses paired events, owner
  exit and the lease instead.
- A shared Codex server can outlive its client. In that case owner-exit cleanup
  alone is insufficient; Stop/Interrupt/SessionEnd and the lease remain important.
- Bare sessions, disabled hooks/plugins, remote execution, and sessions that have
  not loaded the plugin do not receive this local protection.
- The legacy `md-review-turn-awake` temporary namespace and wait arguments remain
  for compatibility with older project hooks. They do not restrict project scope.
  Those older hooks do not read this package's JSON preferences. Preserve them
  until sessions relying on them have ended or replacement activation is verified.

## Verify

The opt-in lifecycle test creates bounded real macOS assertions in owned temporary
folders outside Git. It replays Claude exec-form hooks and Codex shell-form hooks,
checks concurrent/independent work, configuration and cleanup, and removes its
fixtures. It does not launch an agent or prove native hook dispatch.

```sh
awake_evidence="$(mktemp -d /private/tmp/agent-awake-evidence.XXXXXX)"
AGENT_TURN_AWAKE_TEST=1 AGENT_AWAKE_EVIDENCE_DIR="$awake_evidence" \
  node --test test/lifecycle.mjs
```

Node.js is needed only for these tests; the runtime uses macOS shell utilities.
To replay exact installed files, also set `AGENT_TURN_AWAKE_TEST_INSTALLED=1`,
`AGENT_AWAKE_CLAUDE_PLUGIN_ROOT` and `AGENT_AWAKE_CODEX_PLUGIN_ROOT` to the roots
reported by the respective native plugin manager. The test still uses an owned
HOME/config and cannot change personal settings.

Native acceptance additionally requires each tool to report the intended loaded
hook set, a real owned turn to produce the three owned assertions, and completion
to release them. Compare the helper SHA-256 at both installed roots with the source.
Do not use another person's active conversation as a test fixture.

## Remove or update

Finish active work, then use the native plugin managers to uninstall
`agent-awake@agent-awake-local` (`claude plugin uninstall … --scope user` and
`codex plugin remove …`). Preserve the config if you want to reuse it. Remove a
release directory only after nothing still uses it; never sweep other plugin
caches or temporary state. Updates use a new versioned release, native plugin
installation/update, renewed Codex trust where required, and fresh activation
checks in each client.

Official references: [Claude plugin scope and activation](https://code.claude.com/docs/en/plugins/install),
[Claude hook execution](https://code.claude.com/docs/en/hooks),
[Codex plugin hooks and trust](https://learn.chatgpt.com/docs/hooks#plugin-bundled-hooks).
