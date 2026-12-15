import test from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

test('lid guard policy, ownership journal, recovery, watcher forms and launchd arguments',
  { skip: process.platform !== 'darwin', timeout: 30000 }, t => {
    const dir = fs.mkdtempSync('/private/tmp/lid-guard-test.');
    t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
    const binary = path.join(dir, 'test');
    execFileSync('/usr/bin/clang', ['-O2', '-Wall', '-Wextra', '-Werror', 'test/lid-guard.c',
      'lid-guard/policy.c', 'lid-guard/observe.c', 'lid-guard/events.c', 'lid-guard/turns.c', '-framework', 'CoreGraphics', '-framework', 'IOKit', '-framework', 'CoreFoundation',
      '-o', binary], {timeout: 20000});
    const input = execFileSync(binary, [dir], {timeout: 5000});
    assert.deepEqual(fs.readdirSync(dir).sort(), ['relay.plist', 'test']);
    const agent = JSON.parse(execFileSync('/usr/bin/plutil', ['-convert', 'json', '-o', '-', path.join(dir, 'relay.plist')]));
    assert.equal(agent.Label, 'local.agent-awake.lid-guard.relay');
    assert.equal(agent.LimitLoadToSessionType, 'Aqua');
    assert.equal(agent.KeepAlive.SuccessfulExit, false);
    assert.equal(agent.RunAtLoad, true);
    assert.deepEqual(agent.ProgramArguments, ['/private/var/db/local.agent-awake.lid-guard/Agent Awake', 'relay', '501']);
    const plist = JSON.parse(execFileSync('/usr/bin/plutil', ['-convert', 'json', '-o', '-', '-'], {input}));
    assert.deepEqual(plist.ProgramArguments, ['/private/var/db/local.agent-awake.lid-guard/Agent Awake',
      'run', '501', '7200', '1800', '20']);
    assert.equal(plist.Label, 'local.agent-awake.lid-guard');
    assert.equal(plist.KeepAlive, true);
  });

test('invalid install options stop before build or privilege requests', () => {
  for (const args of [['--ac-seconds', '0'], ['--battery-seconds', '86401'], ['--min-battery', '101'],
    ['--ac-seconds', '1.5'], ['--min-battery', '20', '--min-battery', '30'], ['--unknown'], ['--bad', '1']]) {
    const r = spawnSync('./lid-guard.sh', ['install', ...args], {timeout: 2000});
    assert.equal(r.status, 64, r.stderr.toString());
  }
});

test('isolated installer checks launchd and preserves recovery files across failures', t => {
  const dir = fs.mkdtempSync('/private/tmp/lid-guard-install.');
  t.after(() => fs.rmSync(dir, {recursive: true, force: true}));
  // Rewrite a disposable copy so even a broken command sequence cannot sudo,
  // use system service paths, compile a daemon or call launchctl.
  const script = fs.readFileSync('lid-guard.sh', 'utf8')
    .replaceAll('$HOME/Library/LaunchAgents', dir + '/LaunchAgents')
    .replaceAll('/private/var/db/', dir + '/')
    .replaceAll('/Library/LaunchDaemons/', dir + '/')
    .replaceAll('/usr/bin/sudo', dir + '/sudo')
    .replaceAll('/bin/launchctl', dir + '/launchctl')
    .replaceAll('/usr/bin/clang', dir + '/clang')
    .replaceAll('-S "$root/events"', '-e "$root/events"')
    .replaceAll('/bin/sleep 1', ':');
  const file = path.join(dir, 'cli');
  fs.writeFileSync(file, script, {mode: 0o700});
  const stub = (name, body) => fs.writeFileSync(path.join(dir, name), '#!/bin/sh\nset -eu\n' + body, {mode: 0o700});
  stub('clang', 'for last do :; done\n/bin/cp ./fixture "$last"');
  stub('sudo', `
    case "$1" in
      -v) exit 0 ;;
      -n) shift ;;
      /usr/bin/install) /bin/cp "$8" "$9"; exit 0 ;;
    esac
    case "$1" in
      /bin/mkdir|/bin/rmdir|/bin/rm|"${dir}"/*) exec "$@" ;;
      *) exit 70 ;;
    esac`);
  stub('launchctl', `
    case "$2" in
      gui/*)
        case "$1" in
          print) [ ! -e gui-unknown ] || exit 5; [ -e relay-running ] || exit 113; echo 'state = running' ;;
          bootstrap) [ ! -e broken-relay ] && [ -f "$3" ] || exit 5; touch relay-running
            if [ ! -e silent-relay ]; then touch local.agent-awake.lid-guard/connected; fi ;;
          bootout) [ ! -e running ] && [ ! -e interrupted-relay ] || exit 5; /bin/rm relay-running ;;
          *) exit 70 ;;
        esac
        exit 0 ;;
    esac
    case "$1" in
      print)
        [ ! -e unknown ] || exit 5
        [ -e running ] || exit 113
        echo 'state = running' ;;
      bootstrap) [ ! -e broken ] || exit 5; touch running local.agent-awake.lid-guard/events
        if [ -e local.agent-awake.lid-guard/drain ]; then
          rm -f local.agent-awake.lid-guard/owned local.agent-awake.lid-guard/ac-owned local.agent-awake.lid-guard/battery-owned
          touch local.agent-awake.lid-guard/drained
        fi ;;
      bootout) [ -e local.agent-awake.lid-guard/drained ] && [ ! -e local.agent-awake.lid-guard/owned ] || exit 70
        [ ! -e interrupted ] || exit 5
        /bin/rm running ;;
      *) exit 70 ;;
    esac`);
  stub('fixture', `
    case "$1" in
      status) echo watchers=1 ;;
      publish) echo '{"ProgramArguments":["Agent Awake","relay","'"$2"'"]}'  > "$(dirname "$0")/relay.plist"
        echo "$*" > "$(dirname "$0")/daemon.plist"
        ln "$(dirname "$0")/daemon.plist" local.agent-awake.lid-guard.plist ;;
      drain) root=$(dirname "$0")
        touch "$root/drain"
        if [ -e running ] && [ ! -e failed-restore ]; then
          rm -f "$root/owned" "$root/ac-owned" "$root/battery-owned"
          touch "$root/drained"
        fi ;;
      recover) [ ! -e failed-restore ] ;;
      *) exit 70 ;;
    esac`);
  const call = (...args) => spawnSync(file, args, {cwd: dir, timeout: 3000, encoding: 'utf8'});
  const touch = name => fs.writeFileSync(path.join(dir, name), '');
  const remove = name => fs.unlinkSync(path.join(dir, name));
  const installed = name => fs.existsSync(path.join(dir, 'local.agent-awake.lid-guard' + name));
  const expectSuccess = r => assert.equal(r.status, 0, r.stderr);
  expectSuccess(call('install', '--ac-seconds', '55', '--min-battery', '30'));
  assert.match(fs.readFileSync(path.join(dir, 'local.agent-awake.lid-guard.plist'), 'utf8'), / 55 1800 30/);
  assert.match(call('status').stdout, /daemon=running .*relay=running/);
  const agent = path.join(dir, 'LaunchAgents/local.agent-awake.lid-guard.relay.plist');
  assert.ok(fs.lstatSync(agent).isSymbolicLink());
  touch('unknown');
  assert.equal(call('uninstall').status, 1);
  assert.ok(installed('.plist') && installed('/Agent Awake'));
  remove('unknown');
  touch('failed-restore');
  touch('local.agent-awake.lid-guard/owned');
  assert.equal(call('uninstall').status, 1);
  assert.ok(installed('.plist') && installed('/Agent Awake') && installed('/drain') && installed('/owned'));
  assert.match(call('status').stdout, /daemon=running journal=present drain=requested/);
  remove('failed-restore');
  touch('interrupted');
  assert.equal(call('uninstall').status, 5);
  assert.ok(installed('.plist') && installed('/drained') && !installed('/owned'));
  remove('interrupted');
  touch('interrupted-relay');
  assert.equal(call('uninstall').status, 5);
  assert.ok(installed('/Agent Awake') && installed('/drained') && fs.existsSync(agent));
  remove('interrupted-relay');
  expectSuccess(call('uninstall'));
  assert.ok(!installed(''));
  for (const issue of ['gui-unknown', 'missing-link', 'replaced-link']) {
    expectSuccess(call('install'));
    const target = fs.readlinkSync(agent);
    touch('local.agent-awake.lid-guard/owned');
    touch('local.agent-awake.lid-guard/ac-owned');
    if (issue === 'gui-unknown') touch(issue);
    else {
      fs.unlinkSync(agent);
      if (issue === 'replaced-link') fs.symlinkSync('unrelated', agent);
    }
    assert.equal(call('uninstall').status, 1);
    assert.ok(installed('/drained') && !installed('/owned') && !installed('/ac-owned'));
    assert.ok(installed('/Agent Awake') && installed('.plist') && installed('/relay.plist'));
    assert.ok(fs.existsSync(path.join(dir, 'relay-running')));
    if (issue === 'gui-unknown') remove(issue);
    else {
      if (issue === 'replaced-link') {
        assert.equal(fs.readlinkSync(agent), 'unrelated');
        fs.unlinkSync(agent);
      }
      fs.symlinkSync(target, agent);
    }
    expectSuccess(call('uninstall'));
  }
  // An older installation must still drain and recover using its original path.
  expectSuccess(call('install'));
  const root = path.join(dir, 'local.agent-awake.lid-guard');
  fs.renameSync(path.join(root, 'Agent Awake'), path.join(root, 'guard'));
  touch('local.agent-awake.lid-guard/owned');
  expectSuccess(call('uninstall'));
  assert.ok(!installed(''));
  for (const journal of ['owned', 'battery-owned', 'ac-owned']) {
    expectSuccess(call('install'));
    remove('running');
    touch('local.agent-awake.lid-guard/' + journal);
    expectSuccess(call('uninstall'));
    assert.ok(!installed(''));
  }
  touch('silent-relay');
  assert.equal(call('install').status, 1);
  assert.ok(installed('/Agent Awake') && fs.existsSync(agent));
  expectSuccess(call('uninstall'));
  remove('silent-relay');
  touch('broken-relay');
  assert.equal(call('install').status, 5);
  assert.ok(installed('/Agent Awake') && fs.existsSync(agent));
  expectSuccess(call('uninstall'));
  assert.equal(fs.readdirSync(path.dirname(agent)).length, 0);
  remove('broken-relay');
  touch('broken');
  assert.equal(call('install').status, 5);
  assert.ok(installed('/Agent Awake'));
  expectSuccess(call('uninstall'));
  assert.ok(!installed('') && !installed('.plist'));
});

test('event loop coalesces hook hints, subscribes on demand and releases on expiry, disconnect and drain',
  {skip: process.platform !== 'darwin', timeout: 30000}, t => {
    const dir = fs.mkdtempSync('/private/tmp/lid-guard-events.');
    t.after(() => fs.rmSync(dir, {recursive: true, force: true}));
    const binary = path.join(dir, 'events');
    execFileSync('/usr/bin/clang', ['-O2', '-Wall', '-Wextra', '-Werror', 'test/lid-guard.events.c',
      'lid-guard/policy.c', 'lid-guard/turns.c', '-framework', 'IOKit', '-framework', 'CoreFoundation',
      '-framework', 'CoreGraphics', '-o', binary], {timeout: 20000});
    execFileSync(binary, [dir], {timeout: 9000});
    assert.deepEqual(fs.readdirSync(dir), ['events']);
  });
