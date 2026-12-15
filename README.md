# Agent Awake

Keep a local Mac awake while Claude Code or Codex is working, then restore normal
idle behavior when the tracked turn finishes. The 0.2.1 plugins require the Agent Awake login listener. It prevents idle
system and display sleep and suppresses the automatic screen saver while work
is active. Installing the listener also installs a privileged closed-lid guard
that can temporarily disable machine-wide sleep and change Low Power Mode.
Read the guard limits below before installing. Saved idle timeouts stay intact.

One shared shell helper has separate Claude and Codex hook definitions. Enabled
hooks run automatically through the agent runtime; no skill invocation is needed.
User-level installation makes the plugin available across projects. Plugins and
hooks can still be disabled, and Codex requires native hook trust. This is a
personal setting, not an administrator-enforced policy.

This is an unreleased macOS development package maintained in a private
repository. No public license has been selected or public release made. Source
validation, native installation and activation are separate checks.

## Install or update

From a trusted checkout on a Mac laptop, run as your login user with Apple
Command Line Tools and a current Codex or Claude Code CLI on your PATH.
Keep the lid open and finish active turns first. Read the
[guard limits](#install-the-login-listener-and-closed-lid-guard) before installing.
The installer asks for administrator authorization for the two shared macOS
jobs if needed. Run the wrapper **without sudo**.

```sh
./install.sh
```

This installs the plugin for each available CLI in its current configuration
home. Codex uses `CODEX_HOME` or `~/.codex`. Claude uses `CLAUDE_CONFIG_DIR` or
`~/.claude`. The installer copies the plugin and marketplace into
`~/.local/share/agent-awake/releases/0.2.1` and checks the native installation.
An existing release with different contents is a conflict. Repeating the command
reuses an intact release and connected listener, including custom guard limits.

**Activate each profile.** In Codex open `/hooks`, review all seven definitions
and trust them if appropriate. Changed scripts can require fresh approval.
In Claude use `/reload-plugins` or start a new session. The installer does
not grant trust or restart running clients. Check a real turn as described
under [Verify](#verify) before relying on protection.

### Multiple configuration homes

Preview existing homes without running either client or the guard. Then
install in all of them only if you recognize every result.

```sh
./install.sh discover
./install.sh --all-profiles
```

Discovery checks immediate children of your login home matching `~/.codex`
or `~/.codex-*` with a `config.toml`, and `~/.claude` or `~/.claude-*` with
a `settings.json`. It includes existing directories selected by either
environment variable. A backup can match too. Use `./install.sh status
--all-profiles` to inspect those targets through their native managers.

For any other location or for only some profiles, repeat either option.
Explicit paths select **only** the listed homes. Install creates missing
directories. Aliases of the same directory count once per tool.

```sh
./install.sh --codex-home "$HOME/.codex" --codex-home "/Volumes/Work/Code Profile" \
  --claude-home "$HOME/Personal Claude" --claude-home "/Volumes/Work/Claude"
```

Launch each client with the corresponding configuration variable set.
The hooks also recognize standard profile-local plugin cache paths when
the variable is absent. Distinct homes can use identical session and turn IDs
independently. All profiles share the same listener, guard and default preferences.

```sh
./install.sh status
./install.sh update
./install.sh uninstall --claude-home "$HOME/Personal Claude"
./install.sh uninstall
```

Status, update and uninstall use homes recorded across installs in the private
`~/.local/share/agent-awake/profiles.json`, or only the explicit paths supplied.
With no registrations, status and update use current homes and bare uninstall
leaves unmanaged profiles alone. Use install to adopt an existing manual
0.2.0 release from the standard release directory. For updates, check out the
new version first and repeat the activation steps above. If a step fails,
inspect status, correct the issue and rerun the command. The installer checks
for activity after inspecting the profiles and again between profile changes.
If work starts, earlier profiles may already have changed. Finish the work
before retrying. If a registered home is unavailable, reconnect its volume or
restore access before updating or removing that profile. Uninstall keeps its
registration and the shared jobs while the home is missing.

Uninstall removes this plugin and its dedicated marketplace through the native
managers. It preserves preferences, plugin data and release directories. The
last registered removal also removes jobs installed by the wrapper if the
login relay link still matches its installation record. Jobs installed or
replaced manually stay in place, as do jobs whose identity cannot be verified.
See the manual recovery steps below if needed. Keep old releases until all
sessions that use them have ended.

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

## Install the login listener and closed-lid guard

The wrapper handles these jobs. For manual setup, install them **before** enabling the plugins.
With the listener absent the new hooks cannot keep the Mac awake. The system
daemon can temporarily set `pmset disablesleep 1` during plugin activity.
Running a standalone `caffeinate` command cannot arm the guard.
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

Installation builds with Apple's clang as your user. Both jobs use the name
**Agent Awake** in Login Items. The installer places the root-owned executable
in `/private/var/db/local.agent-awake.lid-guard` and a KeepAlive job in
`/Library/LaunchDaemons/local.agent-awake.lid-guard.plist`. A link in
`~/Library/LaunchAgents/local.agent-awake.lid-guard.relay.plist` starts the
same binary as one unprivileged relay in your graphical login session.

Each hook calls the installed binary briefly to update a private lease in
`agent-awake-turns` under the default macOS user temporary directory. The
writer uses hashed session and scope keys, the owner PID and start time when
available, and an absolute deadline. No prompt or raw conversation ID is
stored. The relay watches the directory and owns one shared set of three
bounded power assertions. It reconstructs unexpired leases on startup. Leave
the private directories in place.

The relay reports the active count and last deadline over a local socket in the
root-owned installation directory. Each side checks the peer UID. The daemon
also checks the installed relay executable path, limits the aggregate to 256
active leases and enforces the deadline independently. It never opens user
lease files or runs commands supplied by the relay. Programs running as the
login user can imitate turn activity. This mechanism assumes a trusted account.

For sessions still using **0.1.0**, the relay also watches the legacy
`md-review-turn-awake` directory under the default macOS temporary directory
and `/private/tmp/md-review-turn-awake-UID`. The daemon validates old watcher
and direct caffeinate child arguments against the standard plugin cache paths
and lease deadlines. It scans at connection, on legacy activity hints and while
legacy watchers remain. Custom paths can prevent legacy detection. A default-profile 0.2.1 stop
can clear matching old markers. Late Codex model requests honor completed
turns in either legacy directory. Keep older releases available until their
sessions have ended.

With a turn active, **wait for** `./lid-guard.sh status` **before closing the lid**.
Look for `daemon=running journal=present drain=absent`, `relay=running connected=yes`,
a positive `leases` count for 0.2.x or `legacy` count for 0.1.0, `lid=open`,
the expected power source and charge,
and `SleepDisabled=1`. The `external` field is 1 for an online non-built-in
display, 0 for none and -1 if detection failed.
These are momentary clues. During a restart, the journal and power setting
can belong to a crashed instance even when launchd reports a running process.
The probe reads the last aggregate recorded by the daemon and checks legacy
watchers for the calling user. It cannot verify which daemon armed the setting.
Repeat the check after a few seconds and wait for stable
readings. Treat unknown values and pending removal as unprotected. Check
again after the last turn ends for absent journals, `SleepDisabled=0` and
your original `lowPowerBattery` and `lowPowerAC` values. Do a supervised
short trial before relying on actual lid behavior.

- After startup and brief checks around hook activity, both jobs wait for
  events while idle. The first active lease or legacy watcher starts lid,
  power and display monitoring. The last one ending stops it. During a turn,
  process exits and lease and lid deadlines trigger checks. A 30-second
  safety check revalidates active lease markers and their owners, checks for
  manual changes and refreshes the display state. It stops when work ends.
- The guard must arm while open. The first observed closure starts one
  shared clock for all overlapping turns. It counts
  time asleep. AC allows two hours and battery allows 30 minutes. Changing
  source applies the new limit to the entire elapsed interval.
- With the lid closed and no external display, the guard enables **Low Power
  Mode** on battery and AC, changing only profiles that were off. It can
  reduce performance. With any external display online, even a sleeping
  or mirrored one, the guard keeps your original modes. Connecting one or
  reopening the lid restores the profiles the guard changed. Disconnecting
  the last external display while still closed enables Low Power Mode if
  protection remains active. Display changes never restart the clock.
- Both profiles must report a single `lowpowermode` value of 0 or 1 in
  `pmset -g custom`. Other power mode formats are unsupported. If the guard
  cannot confirm both modes or detects a manual reset during closure, it
  gives up closed-lid protection and attempts to restore its changes.
- Below 20% charge, even on AC, or on missing telemetry, relay loss, logout,
  expiry or the last turn ending, the guard restores its changes. It cannot rearm while closed,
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
sees no activity or restarts.

Run `./lid-guard.sh uninstall` from the installing account to request permanent
disarm and restore any recorded change before unloading both jobs and
removing the installed files.
The request survives restarts. If the guard cannot confirm disarm within
30 seconds, uninstall leaves launchd supervision in place for recovery.
Retry uninstall after any interruption or failed recovery. Also use this
command after an interrupted installation that copied the binary. If only an
empty installation directory remains after an interruption, inspect it first and use
`sudo rmdir /private/var/db/local.agent-awake.lid-guard` to remove it.
Removing the plugins alone leaves both jobs installed. Removing the jobs also
ends normal idle protection for 0.2.x turns. To replace an older installation,
keep the lid open, uninstall the old jobs and install the new ones before
updating the plugins. There is a gap in lid protection during replacement.

Run `node --test test/lid-guard.mjs` from the repository root to test the
policy, journal, watcher arguments, event loop and installer with temporary
fixtures and simulated power and launchd operations. The tests require no admin access and
do not establish physical closed-lid behavior.

## Manual plugin installation

Use a fixed release copy so editing or switching branches in this repository
cannot change live Claude hooks. Claude uses a local marketplace in place;
Codex keeps its own installed copy. From the repository root:

```sh
awake_release="$HOME/.local/share/agent-awake/releases/0.2.1"
# Choose a new version directory for an update; do not overwrite an active release.
mkdir -p "$awake_release"
tar -cf - .agents .claude-plugin plugins lid-guard lid-guard.sh README.md config.example.json |
  tar -xf - -C "$awake_release"
claude plugin marketplace add "$awake_release" --scope user
claude plugin install agent-awake@agent-awake-local --scope user
codex plugin marketplace add "$awake_release"
codex plugin add agent-awake@agent-awake-local
```

For an **upgrade**, finish active turns first. Prepare the new release directory
as above. Replace the four fresh-install plugin commands with these commands.
Codex requires removing the old marketplace registration before changing its
path. Adding the plugin clears the previous cache.

```sh
claude plugin marketplace add "$awake_release" --scope user
claude plugin update agent-awake@agent-awake-local --scope user
codex plugin marketplace remove agent-awake-local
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
  turn. The 16 most recently completed Codex turn keys suppress late model
  requests in that session. Independent sessions and child scopes retain
  separate leases, so stopping one leaves the others protected.
- This package depends on the installed harness delivering those events. It does
  not claim exhaustive native subagent resume/cancel or internal request-order
  coverage. Native Claude interruption detection depends on an inhibitor actually
  observed as a direct `/usr/bin/caffeinate` child of the owning process.
  The relay checks on attachment, forks, child execs and exits. It allows five
  seconds for a replacement before releasing the turn. It records the observed
  inhibitor and any pending deadline as an extended attribute of that turn’s
  marker, so restarting the listener does not reset the grace period. Headless
  sessions with no observed inhibitor use paired events, owner exit and lease
  expiry. If an
  owner cannot be identified, only paired events and expiry apply.
- A shared Codex server can outlive its client. In that case owner-exit cleanup
  alone is insufficient; Stop/Interrupt/SessionEnd and the lease remain important.
- Bare sessions, disabled hooks/plugins, remote execution, and sessions that have
  not loaded the plugin do not receive this local protection.

## Verify

Run `node --test test/install.mjs test/lid-guard.mjs test/lifecycle.mjs` on macOS with Node.js
and Apple Command Line Tools. The ordinary suite uses simulated assertions,
temporary fixtures and test-owned processes. It checks the real event loop,
hook definitions, concurrent writes, cleanup, restart deadlines, owner exit,
Claude inhibitor replacement and the guard protocol.

To verify bounded **real macOS assertions**, use a private evidence directory.
This run briefly inhibits idle sleep and uses short-lived native caffeinate
children in a test-owned Claude fixture. It does not connect to the live daemon,
launch an agent or change saved power settings.

```sh
awake_evidence="$(mktemp -d /private/tmp/agent-awake-evidence.XXXXXX)"
AGENT_TURN_AWAKE_TEST=1 AGENT_AWAKE_EVIDENCE_DIR="$awake_evidence" \
  node --test test/lifecycle.mjs
```

Both variants copy the source plugin to a temporary folder and replace only
the fixed binary path in the copy. They compile a scratch listener and writer
and use their own configuration and lease directory. The real assertion check
matches all three assertion types to the test listener PID.

Native acceptance additionally requires each tool to report the intended loaded
hook set, a real owned turn to increase the relay lease count and show
three assertions for Agent Awake, and completion of the last turn to release
them. Compare the helper SHA-256 at both installed roots with the source.
Do not use another person's active conversation as a test fixture.

## Manual removal or update

Finish active work, then use the native plugin managers to uninstall
`agent-awake@agent-awake-local` (`claude plugin uninstall … --scope user --keep-data` and
`codex plugin remove …`). Preserve the config if you want to reuse it. Remove a
release directory only after nothing still uses it; never sweep other plugin
caches or temporary state. Updates use a new versioned release, native plugin
installation/update, renewed Codex trust where required, and fresh activation
checks in each client.

Official references: [Claude plugin scope and activation](https://code.claude.com/docs/en/plugins/install),
[Claude hook execution](https://code.claude.com/docs/en/hooks),
[Codex plugin hooks and trust](https://learn.chatgpt.com/docs/hooks#plugin-bundled-hooks).
