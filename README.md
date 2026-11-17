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
