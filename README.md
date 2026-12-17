# Agent Awake

Agent Awake keeps your Mac and display awake while you work. It leaves your saved idle timeouts alone.

| What you want | How it works | What you need |
| --- | --- | --- |
| [Stay awake for a fixed time](#run-a-timer) | A temporary job runs for 1–24 hours with the lid open. | A logged-in macOS desktop session |
| [Follow Claude Code or Codex automatically](#automatic-mode) | Hooks start protection when local work begins and release it after the last active turn. | A Mac laptop, Apple Command Line Tools, the relevant CLI and administrator access |

## Get the source

Open Terminal on your Mac and clone the repository. If you already have a checkout, open that directory instead. Run the commands in these guides from the repository root.

```sh
git clone https://github.com/mep-um/agent-awake.git "$HOME/agent-awake"
cd "$HOME/agent-awake"
```

## Run a timer

Keep the lid open. For four hours of protection, run the following command. The timer works without plugins or an installation step.

```sh
./keep-awake.sh 4
```

Omit the number for 12 hours. Each run starts a separate background job that ends automatically. You can close Terminal after the command reports `state=active`.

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

## Automatic mode

A turn is one stretch of work in Claude Code or Codex. The plugins run hooks on your Mac when turns start and finish. A shared login listener prevents idle sleep, display sleep and the automatic screen saver while any tracked turn is active. Each turn has a [configurable time limit](docs/profiles-and-config.md#configure-turn-leases) of 12 hours by default.

**Before installing**, review the [closed-lid safety guide](docs/closed-lid-safety.md). Automatic mode installs a privileged guard that can change power settings for the whole Mac, even with the lid open.

- The guard can interfere with manual sleep. Keep your Mac ventilated and never carry it awake in a bag.
- The guard must activate with the lid open. Once you close it, the default limit is **two hours on AC or 30 minutes on battery**. Protection ends below 20% charge, even on AC.
- With the lid closed and no external display, the guard can enable Low Power Mode on both power profiles. When protection ends, the guard restores the settings it changed. The Mac may then sleep.

Only local sessions with the hooks loaded and enabled receive protection. Agent Awake cannot unlock the desktop or guarantee remote access.

## Install and activate

Use a trusted checkout and make sure the `codex` or `claude` command is on your `PATH`. Finish active turns and keep the lid open. Run the installer as your logged-in user **without sudo**. It requests administrator authorization for the shared macOS jobs.

Choose **one** command. The first installs for every available client. The other two select a single client and its current configuration directory.

| Install for | Command |
| --- | --- |
| All available clients | `./install.sh` |
| Codex only | `./install.sh --codex-home "${CODEX_HOME:-$HOME/.codex}"` |
| Claude Code only | `./install.sh --claude-home "${CLAUDE_CONFIG_DIR:-$HOME/.claude}"` |

For multiple accounts, see [profile selection](docs/profiles-and-config.md#install-in-one-or-more-configuration-homes). Activate the plugin in each client you selected.

- **Codex** — Open `/hooks`, review the seven Agent Awake definitions and trust them if appropriate.
- **Claude Code** — Run `/reload-plugins` or start a new session.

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
