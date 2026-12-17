# Agent Awake

Keep your Mac and display awake automatically while Claude Code or Codex works. When the last local turn finishes, your normal idle settings take over.

## Install and activate

You need a Mac laptop, Apple Command Line Tools, and `claude` or `codex` on your `PATH`.

**Keep the lid open and finish active turns first.** The [guard](#automatic-mode) requests admin access to change system sleep and Low Power Mode. Run the installer **without sudo**.

### 1. Install the plugins

This installs for all available clients. You can also [choose one client](#install-for-one-client) or [run a timer without installing](#run-a-timer).

```sh
git clone https://github.com/mep-um/agent-awake.git "$HOME/agent-awake" &&
  cd "$HOME/agent-awake" &&
  ./install.sh
```

Already cloned the repository? Run `./install.sh` from its root.

### 2. Activate the hooks

- **Codex** — Open `/hooks`, review the seven Agent Awake hooks and trust them if appropriate.
- **Claude Code** — Run `/reload-plugins` or start a new session.

### 3. Check that it works

Run these commands from the repository root in Terminal.

| When | Command | Look for |
| --- | --- | --- |
| After activation | `./install.sh status` | `enabled=yes` for your client |
| While Claude Code or Codex works | `./lid-guard.sh status` | `connected=yes` and `leases` above zero |
| After the last task ends | `./lid-guard.sh status` | `leases=0` |

The hooks now run automatically across projects. **Before closing the lid**, [verify the guard](#verify-a-real-turn).

### Install for one client

Use one of these commands in place of `./install.sh` in step 1. Both install the shared listener and guard.

| Client | Command |
| --- | --- |
| Codex only | `./install.sh --codex-home "${CODEX_HOME:-$HOME/.codex}"` |
| Claude Code only | `./install.sh --claude-home "${CLAUDE_CONFIG_DIR:-$HOME/.claude}"` |

For multiple accounts, see [profile selection](docs/profiles-and-config.md#install-in-one-or-more-configuration-homes).

## Automatic mode

A turn is one stretch of work in Claude Code or Codex. The plugins run hooks on your Mac when turns start and finish. A shared login listener prevents idle sleep, display sleep and the automatic screen saver while any tracked turn is active. Each turn has a [configurable time limit](docs/profiles-and-config.md#configure-turn-leases) of 12 hours by default.

The [closed-lid guard](docs/closed-lid-safety.md) can change power settings for the whole Mac, even with the lid open.

- The guard can interfere with manual sleep. Keep your Mac ventilated and never carry it awake in a bag.
- The guard must activate with the lid open. Once you close it, the default limit is **two hours on AC or 30 minutes on battery**. Protection ends below 20% charge, even on AC.
- With the lid closed and no external display, the guard can enable Low Power Mode on both power profiles. When protection ends, the guard restores the settings it changed. The Mac may then sleep.

Only local sessions with the hooks loaded and enabled receive protection. Agent Awake cannot unlock the desktop or guarantee remote access.

## Verify a real turn

Run `./install.sh status` while idle. Check for `enabled=yes` on each selected profile and note the original power settings.

Start a local task long enough to check it from a second Terminal window. Keep the lid open and run `./lid-guard.sh status` twice a few seconds apart. If the Mac started with `SleepDisabled=0`, look for these values.

- `daemon=running journal=present drain=absent`
- `relay=running connected=yes`
- A positive `leases` count, or a positive `legacy` count for an older 0.1.0 session
- `lid=open` and `SleepDisabled=1`

Check the power source, battery, external display, and Low Power Mode values against the Mac's state. The original Low Power Mode values should remain in effect while the lid is open.

`snapshot=unverified` always appears because status is a momentary reading. **Keep the lid open if any readings are unknown or inconsistent.** See [how to check the guard and recover](docs/closed-lid-safety.md#check-the-guard-and-recover) for unsupported power settings or a failed check.

After the last turn ends, check that `leases=0` and the power settings return to their original values.

## Run a timer

For a fixed duration without plugins, keep the lid open and use Terminal in your logged-in macOS desktop session. If you already have the repository, skip the clone step.

```sh
git clone https://github.com/mep-um/agent-awake.git "$HOME/agent-awake"
cd "$HOME/agent-awake"
```

From the repository root, start a four-hour timer.

```sh
./keep-awake.sh 4
```

Choose 1–24 whole hours or omit the number for 12 hours. Each run starts a separate background job that ends automatically. You can close Terminal after the command reports `state=active`.

```text
pid=12345
hours=4
seconds=14400
state=active
job=local.agent-awake.manual.ab12cd34
```

`state=active` means the script verified all three macOS power assertions for that process. To check later, run `pmset -g assertions` and look for your printed PID.

**To stop early**, replace `<job-label>` with the value after `job=` from your own output. This stops only that timer.

```sh
launchctl bootout "gui/$(id -u)/<job-label>"
```

### Optional remote use

You may also ask your ChatGPT dot to run `"$HOME/agent-awake/keep-awake.sh" 4` on your connected Mac. The local task needs shell access to the logged-in GUI session. If the task cannot reach that session, approve that specific keep-awake command or run it from Terminal on the Mac. Keep the ChatGPT app or browser open, the Mac plugged in, and the lid open. If desktop control while locked is needed, configure its separate Settings > Computer Use > Locked use option where available. See [Computer Use locked use](https://learn.chatgpt.com/docs/computer-use#locked-use) and [dot local tasks](https://learn.chatgpt.com/docs/dots/tasks-and-memory#assigned-work).

## Update or remove

Finish active turns and keep the lid open. Pull the latest source in your checkout, then run `./install.sh update` to update the plugin release. The native listener is a separate component. When its code changes, update it separately using [the listener update steps](docs/closed-lid-safety.md#update-the-native-listener).

To remove plugins installed by the wrapper and its managed listener, finish active turns and run this command.

```sh
./install.sh uninstall
```

The wrapper preserves preferences and release directories. It removes the listener only when no registered profiles remain and its recorded relay link still matches. For profile-specific removal, manual setup, or interrupted recovery, see [Profiles, preferences, and manual setup](docs/profiles-and-config.md) and [Closed-lid safety and recovery](docs/closed-lid-safety.md).

## Guides

- [Profiles, preferences, and manual setup](docs/profiles-and-config.md)
- [Closed-lid safety and recovery](docs/closed-lid-safety.md)
- [Internals, behavior, and contributing](docs/internals-and-contributing.md)

## License

Agent Awake is available under the [MIT License](LICENSE).
