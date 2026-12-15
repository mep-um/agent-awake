// Run the actual wrapper in a disposable checkout. No real agent CLI or guard.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {spawnSync} from 'node:child_process';

const relay = 'Library/LaunchAgents/local.agent-awake.lid-guard.relay.plist';

function fixture(t) {
  const dir = fs.mkdtempSync('/private/tmp/awake-install.');
  t.after(() => fs.rmSync(dir, {recursive: true, force: true}));
  const home = path.join(dir, 'login home');
  const repo = path.join(dir, 'test repo');
  fs.mkdirSync(home);
  fs.mkdirSync(repo);
  for (const name of ['install.sh', 'install.py', '.agents', '.claude-plugin', 'plugins']) {
    fs.cpSync(name, path.join(repo, name), {recursive: true});
  }
  const stub = (name, code) => fs.writeFileSync(path.join(dir, name), '#!/bin/sh\nset -eu\n' + code, {mode: 0o700});
  stub('test repo/lid-guard.sh', `
    echo "guard $1" >> "$HOME/log"
    case "$1" in
      install)
        touch "$HOME/running"
        mkdir -p "$HOME/Library/LaunchAgents"
        ln -s "$HOME/running" "$HOME/${relay}" ;;
      uninstall) rm "$HOME/running" "$HOME/${relay}" ;;
      status)
        if [ -e "$HOME/active" ]; then LEASES=1; fi
        if [ -e "$HOME/running" ]; then
          echo "daemon=running relay=running connected=\${CONNECTED:-yes}"
        else
          echo 'daemon=uninstalled relay=uninstalled connected=no'
        fi
        echo "leases=\${LEASES:-0} legacy=0 journal=absent batteryJournal=absent acJournal=absent drain=absent" ;;
      *) exit 71 ;;
    esac`);
  for (const name of ['codex', 'claude']) stub(name, `
    tool=\${0##*/}
    if [ "$tool" = codex ]; then dir=$CODEX_HOME; else dir=$CLAUDE_CONFIG_DIR; fi
    cd "$dir"
    echo "$tool $dir $*" >> "$HOME/log"
    market="$tool-market"
    plugin="$tool-plugin"
    case "$*" in
      "plugin marketplace list --json")
        if [ "\${START_DURING:-}" = inventory ]; then touch "$HOME/active"; fi
        [ "$tool" != codex ] || printf '{"marketplaces":'
        if [ -f "$market" ]; then
          printf '[{"name":"agent-awake-local","source":"directory","path":"%s","marketplaceSource":{"sourceType":"local","source":"%s"}}]' "$(cat "$market")" "$(cat "$market")"
        else printf '[]'; fi
        [ "$tool" != codex ] || printf '}';;
      "plugin list --json"|"plugin list --marketplace agent-awake-local --json")
        [ "$tool" != codex ] || printf '{"installed":'
        if [ -f "$plugin" ]; then
          printf '[{"id":"agent-awake@agent-awake-local","pluginId":"agent-awake@agent-awake-local","version":"%s","enabled":true,"scope":"user"}]' "$(cat "$plugin")"
        else printf '[]'; fi
        [ "$tool" != codex ] || printf '}';;
      "plugin marketplace add "*) echo "$4" > "$market" ;;
      "plugin marketplace remove "*) rm "$market" ;;
      "plugin add "*|"plugin install "*|"plugin update "*)
        [ "$tool" != "\${FAIL_TOOL:-}" ] || exit 23
        basename "$(cat "$market")" > "$plugin"
        if [ "\${START_DURING:-}" = install ]; then touch "$HOME/active"; fi ;;
      "plugin remove "*|"plugin uninstall "*"--scope user --keep-data")
        rm "$plugin"
        if [ "\${START_DURING:-}" = removal ]; then touch "$HOME/active"; fi ;;
      *) exit 70 ;;
    esac`);
  const run = (args = [], env = {}, ok = true) => {
    const result = spawnSync(path.join(repo, 'install.sh'), args, {encoding: 'utf8', cwd: dir, timeout: 15000,
      env: {PATH: dir + ':/usr/bin:/bin', HOME: home, ...env}});
    assert.equal(result.status, ok ? 0 : 1, result.stdout + result.stderr + String(result.error || ''));
    return result.stdout + result.stderr;
  };
  const log = () => fs.readFileSync(path.join(home, 'log'), 'utf8');
  return {dir, home, repo, run, log};
}

const options = {skip: process.platform !== 'darwin', timeout: 30000};
test('custom roots, aliases, additive registration, upgrade and scoped removal', options, t => {
  const {dir, home, repo, run, log} = fixture(t);
  const first = path.join(dir, 'arbitrary path');
  const alias = path.join(dir, 'alias');
  fs.mkdirSync(first);
  fs.symlinkSync(first, alias);
  const next = path.join(dir, 'second');
  const other = path.join(dir, 'third');
  const targets = ['--codex-home', first, '--codex-home', alias, '--codex-home', next,
    '--claude-home', first, '--claude-home', other];
  run(targets);
  assert.equal(log().match(/plugin marketplace add/g).length, 4);
  assert.equal(log().match(/guard install/g).length, 1);
  assert.equal(fs.existsSync(path.join(home, '.codex')), false);
  run(targets);
  assert.equal(log().match(/plugin marketplace add/g).length, 4);
  assert.equal(log().match(/guard install/g).length, 1);
  assert.equal(run(['status']).match(/version=0.2.1 enabled=yes/g).length, 4);
  const checkout = path.join(repo, 'plugins/agent-awake');
  const helper = path.join(checkout, 'scripts/agent-turn-awake.sh');
  fs.appendFileSync(helper, '\n# newer source\n');
  assert.match(run(['update'], {}, false), /Release conflict/);
  for (const tool of ['codex', 'claude']) {
    const file = path.join(checkout, '.' + tool + '-plugin/plugin.json');
    fs.writeFileSync(file, fs.readFileSync(file, 'utf8').replace('0.2.1', '0.2.2'));
  }
  assert.match(run(['update'], {LEASES: '1'}, false), /Finish turns/);
  run(['update']);
  assert.equal(run(['status']).match(/version=0.2.2 enabled=yes/g).length, 4);
  assert.equal(log().match(/guard install/g).length, 1);
  run(['uninstall', '--codex-home', first]);
  assert.equal(run(['status']).match(/version=0.2.2 enabled=yes/g).length, 3);
  assert.doesNotMatch(log(), /guard uninstall/);
  run(['uninstall']);
  assert.equal(log().match(/guard uninstall/g).length, 1);
  assert.ok(fs.existsSync(path.join(home, '.local/share/agent-awake/releases/0.2.1')));
});

test('environment selection, failure recovery, manual guard and marketplace conflict', options, t => {
  const {dir, home, run, log} = fixture(t);
  const env = {CODEX_HOME: path.join(dir, 'one'), CLAUDE_CONFIG_DIR: path.join(dir, 'two')};
  fs.writeFileSync(path.join(home, 'running'), '');
  assert.match(run([], {...env, CONNECTED: 'no'}, false), /Guard incomplete/);
  assert.match(run([], {...env, FAIL_TOOL: 'claude'}, false), /23/);
  run([], env);
  assert.equal(run(['status']).match(/version=0.2.1 enabled=yes/g).length, 2);
  const unknown = path.join(dir, 'unrelated');
  fs.writeFileSync(path.join(env.CODEX_HOME, 'codex-market'), unknown);
  assert.match(run(['uninstall'], {}, false), /Unrecognized marketplace/);
  assert.doesNotMatch(log(), /plugin (uninstall|remove)/);
  run(['uninstall', '--claude-home', env.CLAUDE_CONFIG_DIR]);
  assert.doesNotMatch(log(), /guard (install|uninstall)/);
  assert.match(run(['status', '--codex-home', unknown]), /directory absent/);
  assert.equal(fs.existsSync(unknown), false);
});

test('discovery previews marked profiles and existing environment homes without launching clients', options, t => {
  const {dir, home, run, log} = fixture(t);
  const env = {CODEX_HOME: path.join(dir, 'somewhere else')};
  fs.mkdirSync(env.CODEX_HOME);
  for (const name of ['.codex', '.codex-red team', '.claude', '.claude-123', '.codex-skip', 'elsewhere']) {
    const folder = path.join(home, name);
    fs.mkdirSync(folder);
    if (name !== '.codex-skip') fs.writeFileSync(path.join(folder, name.startsWith('.claude') ? 'settings.json' : 'config.toml'), '');
  }
  fs.symlinkSync(path.join(home, '.codex'), path.join(home, '.codex-alias'));
  const preview = run(['discover'], env);
  assert.equal(preview.match(/ home=/g).length, 5);
  assert.match(preview, /somewhere else/);
  assert.match(preview, /red team/);
  assert.doesNotMatch(preview, /alias|skip|elsewhere/);
  assert.equal(fs.existsSync(path.join(home, 'log')), false);
  assert.equal(fs.existsSync(path.join(home, '.local')), false);
  run(['install', '--all-profiles'], env);
  assert.equal(log().match(/plugin marketplace add/g).length, 5);
  assert.equal(run(['status', '--all-profiles'], env).match(/enabled=yes/g).length, 5);
  assert.equal(run(['status']).match(/enabled=yes/g).length, 5);
  assert.doesNotMatch(log(), /skip|elsewhere/);
});

test('an unavailable registered home blocks uninstall until access returns', options, t => {
  const {dir, home, run, log} = fixture(t);
  const external = path.join(dir, 'external storage');
  run(['--codex-home', external, '--claude-home', path.join(dir, 'local')]);
  fs.renameSync(external, external + '.offline');
  assert.match(run(['status']), /directory absent/);
  assert.match(run(['uninstall'], {}, false), /Restore access/);
  assert.match(run(['uninstall', '--codex-home', external], {}, false), /Restore access/);
  assert.doesNotMatch(log(), /guard uninstall|plugin (uninstall|remove)/);
  assert.ok(fs.existsSync(path.join(home, 'running')));
  fs.renameSync(external + '.offline', external);
  assert.equal(run(['status']).match(/enabled=yes/g).length, 2);
  run(['uninstall']);
  assert.match(log(), /guard uninstall/);
});

test('a manually replaced relay is retained on last profile removal', options, t => {
  const {dir, home, run, log} = fixture(t);
  run(['--codex-home', path.join(dir, 'profile')]);
  const link = path.join(home, relay);
  fs.renameSync(link, link + '.old');
  fs.symlinkSync(path.join(home, 'running'), link);
  run(['update']);
  assert.match(run(['uninstall']), /Relay identity changed/);
  assert.doesNotMatch(log(), /guard uninstall/);
  assert.ok(fs.existsSync(link));
});

test('guard activity during inventory or between profile changes stops the next change', options, t => {
  const {home, run, log} = fixture(t);
  const active = path.join(home, 'active');
  assert.match(run([], {START_DURING: 'inventory'}, false), /Finish turns/);
  assert.doesNotMatch(log(), /guard install|plugin marketplace add/);
  fs.unlinkSync(active);
  assert.match(run([], {START_DURING: 'install'}, false), /Finish turns/);
  assert.equal(log().match(/plugin marketplace add/g).length, 1);
  fs.unlinkSync(active);
  run([]);
  assert.match(run(['uninstall'], {START_DURING: 'removal'}, false), /Finish turns/);
  assert.equal(log().match(/plugin (remove|uninstall)/g).length, 1);
  assert.doesNotMatch(log(), /guard uninstall/);
  fs.unlinkSync(active);
  run(['uninstall']);
  assert.match(log(), /guard uninstall/);
});
