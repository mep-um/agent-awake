# Profiles, preferences, and manual setup

[Back to the Agent Awake README](../README.md)

A profile is the directory where a client keeps its configuration. Each profile has its own plugin registration. All profiles share the same native listener. The installer builds it only when absent and reuses a connected listener. See [how to update the listener](closed-lid-safety.md#update-the-native-listener) when its source changes.

## Install in one or more configuration homes

Run `./install.sh` from the repository root as your logged-in user. It detects the current homes from `CODEX_HOME` and `CLAUDE_CONFIG_DIR`, falling back to `~/.codex` and `~/.claude`. It installs for each available CLI on `PATH`.

Preview the directories the installer can find. This does not launch either client or the guard.

```sh
./install.sh discover
```

Discovery checks immediate children of your home named `~/.codex` or `~/.codex-*` with `config.toml`, and `~/.claude` or `~/.claude-*` with `settings.json`. It also includes an existing directory selected by either environment variable. A backup directory can match. Review the list before installing. If you recognize every result and want to include them all, run `./install.sh --all-profiles`.

For selected homes, repeat an option for every configuration directory. Explicit paths select only those homes. Install creates missing directories. Aliases of the same directory count once per tool.

```sh
./install.sh --codex-home "$HOME/.codex" --codex-home "$HOME/.codex-work" \
  --claude-home "$HOME/.claude" --claude-home "$HOME/.claude-work"
```

Launch each client with the matching configuration variable set. Standard profile-local plugin cache paths can identify the profile when the variable is absent. Profiles share one listener, guard, and preference file. Distinct homes can use identical session and turn IDs independently.

The wrapper records selected homes in `~/.local/share/agent-awake/profiles.json`. With no explicit paths, status, update, and uninstall use registered homes. If none are registered, status and update use current homes. Bare uninstall leaves unmanaged profiles alone. To inspect every discovered profile, run `./install.sh status --all-profiles`.

If a registered home is unavailable, reconnect its volume or restore access before updating or removing it. Uninstall keeps the registration and shared jobs while that home is missing. If an installation step fails, inspect status, resolve the issue, and rerun the same command. The wrapper checks for active work between profile changes, so earlier profiles may already have changed when a later step fails.

## Configure turn leases

A lease records how long one turn can keep the Mac awake if the client misses its stop event. This limit is independent of the closed-lid limits and the standalone timer.

Both plugins read `~/.config/agent-awake/config.json`, or `$XDG_CONFIG_HOME/agent-awake/config.json` when `XDG_CONFIG_HOME` is set. Copy [config.example.json](../config.example.json) to that location to make preferences explicit. The example uses the defaults.

```json
{
  "enabled": true,
  "maxTurnSeconds": 43200
}
```

`enabled` defaults to true. Only the JSON boolean `false` disables new assertions. It does not cancel an existing lease. `maxTurnSeconds` accepts an integer from 1 through 86400 and defaults to 43200 seconds, or 12 hours. Existing leases keep their original deadline. Stop and cleanup events do not use this setting, so normal release still works after preferences change. Missing, malformed, or invalid fields use built-in defaults.

Set `AGENT_AWAKE_CONFIG` to select a different config file. Lease-limit precedence is `AGENT_TURN_AWAKE_MAX_SECONDS`, then the legacy `MD_REVIEW_TURN_AWAKE_MAX_SECONDS`, then the config file, then the default. An invalid selected value uses the default.

Use each client's native plugin settings for project-specific enablement. Disabling a plugin or removing hooks during an active turn can remove its Stop callback. The lease can then remain until its owner exits or its deadline expires. Finish active work first when possible.

## Update plugin releases

Pull the latest source in the trusted checkout, then run this command.

```sh
./install.sh update
```

The wrapper stages the plugin under `~/.local/share/agent-awake/releases/<version>`. Existing release contents are checked before reuse. A conflict needs inspection or a new version directory. For updates, use the release from the new checkout and repeat the activation steps. Keep old release directories until no running session uses them.

For a release containing changed plugin scripts, Codex may require renewed trust in `/hooks`. Claude can load changes with `/reload-plugins` or a new session. The wrapper does not restart running clients.

## Install plugins manually

Use the wrapper when possible. For manual setup, first install the native listener from a trusted checkout with Apple Command Line Tools. Keep the lid open and finish active turns. Run `./lid-guard.sh install` as your normal user without `sudo`. It requests administrator authorization. The manual plugin commands below install a fixed copy, so later checkout edits cannot change that copy.

From the repository root, copy the plugin payload and its documentation to a new versioned release directory. The `mkdir` command deliberately fails if that release directory already exists. Choose a new version directory for an update instead of overwriting files used by active sessions. Keep the directory name aligned with the version in the plugin manifests.

```sh
mkdir -p "$HOME/.local/share/agent-awake/releases"
awake_release="$HOME/.local/share/agent-awake/releases/0.2.1"
mkdir "$awake_release" &&
tar -cf - .agents .claude-plugin plugins lid-guard lid-guard.sh README.md docs LICENSE config.example.json |
  tar -xf - -C "$awake_release"
```

After the copy succeeds, use the same Terminal window so `$awake_release` stays set. Run only the commands for the clients you use. For a first install, use the commands below. For an upgrade, skip to the next block.

```sh
claude plugin marketplace add "$awake_release" --scope user
claude plugin install agent-awake@agent-awake-local --scope user
codex plugin marketplace add "$awake_release"
codex plugin add agent-awake@agent-awake-local
```

For a manual upgrade, finish active turns first and prepare a new version directory. Claude can point its marketplace to the new release and update the plugin. Codex requires removing the previous marketplace registration before adding the new path.

```sh
claude plugin marketplace add "$awake_release" --scope user
claude plugin update agent-awake@agent-awake-local --scope user
codex plugin marketplace remove agent-awake-local
codex plugin marketplace add "$awake_release"
codex plugin add agent-awake@agent-awake-local
```

In Codex, review and trust this plugin's seven definitions in `/hooks`. In an existing Claude session, use `/reload-plugins` when convenient or start a new session. Verify that each client loaded the intended plugin before removing any old keep-awake setup.

## Remove a profile or manual installation

To remove selected profiles, give each explicit path to the wrapper.

```sh
./install.sh uninstall --claude-home "$HOME/.claude-work"
```

With no paths, the wrapper removes registered profiles. Native plugin managers remove the plugin and its dedicated marketplace. Preferences, plugin data, and release directories remain. When the last registered profile is removed, the wrapper removes jobs it installed if the recorded relay link still matches. Jobs installed or replaced manually stay in place. If an identity check fails, inspect the status and remove only the installation you recognize.

For a manual plugin installation, finish active turns and use the native managers. Run only the commands for clients you installed. Claude's uninstall command keeps plugin data.

```sh
claude plugin uninstall agent-awake@agent-awake-local --scope user --keep-data
claude plugin marketplace remove agent-awake-local --scope user
codex plugin remove agent-awake@agent-awake-local
codex plugin marketplace remove agent-awake-local
```

Remove a release directory only after no sessions use it. Never sweep other plugin caches or temporary state. Remove the native listener separately with `./lid-guard.sh uninstall` after confirming no other profile depends on it.

See the official [Claude plugin scope and activation guide](https://code.claude.com/docs/en/plugins/install), [Claude hook execution guide](https://code.claude.com/docs/en/hooks), and [Codex plugin hooks and trust guide](https://learn.chatgpt.com/docs/hooks#plugin-bundled-hooks).
