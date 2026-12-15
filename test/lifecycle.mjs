// Isolated login listener, shell hooks, native process events and deadlines.
// Only AGENT_TURN_AWAKE_TEST=1 enables bounded real macOS power assertions.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { execFileSync, spawn } from 'node:child_process';
import { setTimeout as delay } from 'node:timers/promises';
import { createInterface } from 'node:readline';
import { once } from 'node:events';

const live = process.env.AGENT_TURN_AWAKE_TEST === '1';
const hash = value => createHash('sha256').update(value).digest('hex');
const types = ['PreventUserIdleDisplaySleep', 'PreventUserIdleSystemSleep', 'UserIsActive'];
const program = '/private/var/db/local.agent-awake.lid-guard/Agent Awake';

test('one event-driven listener for Codex and Claude', {skip: process.platform !== 'darwin', timeout: 90000}, async t => {
  const run = process.env.AGENT_AWAKE_EVIDENCE_DIR;
  if (live) assert.ok(run && fs.statSync(run).isDirectory() && !(fs.statSync(run).mode & 0o077));
  const scratch = fs.mkdtempSync('/private/tmp/awake-suite.');
  const binary = path.join(scratch, 'Agent Awake');
  const plugin = path.join(scratch, 'plugin');
  const dir = path.join(scratch, 'agent-awake-turns');
  const config = path.join(scratch, 'config.json');
  const env = {PATH: '/usr/bin:/bin', HOME: scratch, TMPDIR: scratch, PLUGIN_ROOT: plugin,
    CLAUDE_PLUGIN_ROOT: plugin, AGENT_AWAKE_CONFIG: config, AGENT_TURN_AWAKE_MAX_SECONDS: '60'};
  const children = new Set(), records = [];
  const stop = async proc => {
    if (proc.exitCode === null && proc.signalCode === null) {
      if (proc.spawnargs[1] === 'owner') proc.stdin.end();
      else proc.kill('SIGTERM');
    }
    await proc.closed;
  };
  t.after(async () => {
    try {
      for (const child of children) await stop(child);
      if (live) fs.writeFileSync(path.join(run, `lifecycle-${Date.now()}.json`), JSON.stringify(records, null, 2));
    } finally { fs.rmSync(scratch, {recursive: true, force: true}); }
  });
  execFileSync('/usr/bin/clang', ['-O2', '-Wall', '-Wextra', '-Werror', `-DTURN_FIXTURE="${scratch}"`,
    ...live ? [] : ['-DMOCK_ASSERTIONS'], 'test/turns.c', 'lid-guard/policy.c',
    '-framework', 'IOKit', '-framework', 'CoreFoundation', '-o', binary], {timeout: 20000});
  fs.copyFileSync(binary, path.join(scratch, 'claude'));
  if (!live) fs.copyFileSync(binary, path.join(scratch, 'inhibitor'));
  fs.cpSync('plugins/agent-awake', plugin, {recursive: true});
  const helper = path.join(plugin, 'scripts/agent-turn-awake.sh');
  const source = fs.readFileSync(helper, 'utf8');
  assert.equal(source.split(program).length, 2, 'redirect only the fixed binary path in the test copy');
  fs.writeFileSync(helper, source.replace(program, binary));
  const markers = (h, id) => fs.readdirSync(dir).filter(n => n.startsWith(`${h}-${hash(id)}-`) && n.endsWith('.active'));
  const invoke = async (h, id, event, extra = {}, overrides = {}) => {
    const hooks = JSON.parse(fs.readFileSync(path.join(plugin, 'hooks', h + '.json'))).hooks;
    const hook = hooks[event][0].hooks[0];
    const argv = h === 'claude' ? [hook.command.replace('${CLAUDE_PLUGIN_ROOT}', overrides.CLAUDE_PLUGIN_ROOT || plugin), ...hook.args] : ['/bin/sh', '-c', hook.command];
    const child = spawn(argv[0], argv.slice(1), {cwd: scratch, env: {...env, ...overrides}, timeout: hook.timeout * 1000});
    let output = '';
    for (const stream of [child.stdout, child.stderr]) stream.on('data', b => output += b);
    child.stdin.end(JSON.stringify({session_id: id, hook_event_name: event, ...extra}));
    assert.deepEqual(await once(child, 'close'), [0, null], `${h} ${event}: ${output}`);
    assert.equal(output, '');
  };
  const launch = (exe, command) => {
    const proc = spawn(exe, [command], {cwd: scratch, env, stdio: ['pipe', 'pipe', 'inherit']});
    children.add(proc);
    proc.closed = once(proc, 'close').then(result => { children.delete(proc); return result; });
    proc.lines = [];
    createInterface({input: proc.stdout}).on('line', line => proc.lines.push(line));
    return proc;
  };
  const eventually = async (predicate, label, ms = 2500) => {
    const limit = performance.now() + ms;
    do {
      if (predicate()) return;
      await delay(30);
    } while (performance.now() < limit);
    assert.fail(JSON.stringify({label, lines: listener.lines.slice(-5), exit: listener.exitCode, signal: listener.signalCode, files: fs.readdirSync(dir)}));
  };
  const owned = pid => execFileSync('/usr/bin/pmset', ['-g', 'assertions'], {encoding: 'utf8', timeout: 3000})
    .split('\n').filter(line => line.trimStart().startsWith(`pid ${pid}(`))
    .flatMap(line => types.filter(type => line.includes(` ${type} named:`))).sort();
  let listener = launch(binary, 'listen');
  const check = async (count, label, ms) => {
    await eventually(() => listener.lines.at(-1)?.startsWith(count + ' '), label, ms);
    assert.equal(listener.exitCode, null);
    assert.equal(listener.signalCode, null);
    const expected = count ? types : [];
    if (live) await eventually(() => JSON.stringify(owned(listener.pid)) === JSON.stringify(expected), label);
    const deadline = Number(listener.lines.at(-1).split(' ')[1]);
    records.push({label, count, deadline, pid: listener.pid, assertions: live ? owned(listener.pid) : undefined});
    if (live) assert.deepEqual(records.at(-1).assertions, expected);
    return deadline;
  };
  await check(0, 'idle at startup');
  for (const h of ['claude', 'codex']) {
    const resume = h === 'claude' ? 'PreToolUse' : 'PreModelRequest';
    const extra = h === 'claude' ? {} : {turn_id: 'turn-a'};
    const call = (event, fields = extra, overrides) => invoke(h, 'session', event, fields, overrides);
    const variable = h === 'codex' ? 'CODEX_HOME' : 'CLAUDE_CONFIG_DIR';
    const root = h === 'codex' ? 'PLUGIN_ROOT' : 'CLAUDE_PLUGIN_ROOT';
    const profile = path.join(scratch, h + ' custom profile');
    const alias = profile + ' alias';
    const cache = path.join(profile, 'plugins/cache/agent-awake-local/agent-awake/0.2.1');
    fs.cpSync(plugin, cache, {recursive: true});
    fs.symlinkSync(profile, alias);
    const duplicate = (event, overrides) => invoke(h, 'duplicate', event, extra, overrides);
    await duplicate(resume, {});
    await duplicate(resume, {[variable]: profile});
    await check(2, h + ' duplicate IDs in separate profiles');
    await duplicate(resume, {[variable]: alias});
    await duplicate('Stop', {[root]: cache});
    await check(1, h + ' cache fallback matches canonical profile');
    assert.equal(markers(h, 'duplicate').length, 1);
    if (h === 'codex') {
      await duplicate(resume, {[variable]: alias});
      assert.equal(fs.readdirSync(dir).filter(name => name.endsWith('.active')).length, 1);
    }
    await duplicate('SessionEnd', {});
    await check(0, h + ' default profile cleanup');
    await call(resume);
    await check(1, h + ' starts from tool/model hook');
    const first = markers(h, 'session');
    assert.equal(first.length, 1);
    await Promise.all(Array.from({length: 4}, () => call(resume, extra, {AGENT_TURN_AWAKE_MAX_SECONDS: '2'})));
    assert.deepEqual(markers(h, 'session'), first);
    if (live) {
      await delay(6200);
      await check(1, h + ' sustained beyond five seconds');
    }
    await call('SubagentStart', {...extra, agent_id: 'a'});
    await call('SubagentStart', {...extra, agent_id: 'b'});
    await invoke(h, 'other', 'UserPromptSubmit', extra);
    await check(4, h + ' parallel work');
    await call('Stop');
    await check(3, h + ' parent stop preserves children');
    await call('SubagentStop', {...extra, agent_id: 'a'});
    await check(2, h + ' sibling survives');
    assert.match(markers(h, 'session')[0], new RegExp('child-' + hash('b')));
    await call('SessionEnd');
    await check(1, h + ' independent session survives');
    await invoke(h, 'other', h === 'codex' ? 'Interrupt' : 'StopFailure', extra);
    await check(0, h + ' final release');
    if (h === 'codex') {
      await call(resume, {});
      await call(resume, {turn_id: 'child', agent_id: 'a'});
      assert.deepEqual(markers(h, 'session'), []);
      await call(resume, {turn_id: 'old'});
      await call(resume, {turn_id: 'new'});
      await call('Stop', {turn_id: 'old'});
      assert.equal(markers(h, 'session').length, 1);
      assert.match(markers(h, 'session')[0], new RegExp(hash('new')));
      await call('Interrupt', {turn_id: 'new'});
      await call(resume, {turn_id: 'new'});
      assert.deepEqual(markers(h, 'session'), []);
      for (let i = 0; i < 20; i++) await call('Stop', {turn_id: 'done-' + i});
      assert.equal(fs.readdirSync(dir).filter(n => n.startsWith(h + '-' + hash('session') + '-done-')).length, 16);
      await call('SessionEnd');
    } else {
      await call('SubagentStart', {agent_id: 'idle'});
      await check(1, 'child');
      await call('Notification');
      await check(0, 'idle notification');
    }
  }
  await Promise.all(Array.from({length: 32}, (_, i) => new Promise((resolve, reject) => {
    const writer = spawn(binary, ['turn', 'start', 'codex', hash('burst'), 'child', hash(String(i)), '60', hash('')], {env});
    writer.once('error', reject);
    writer.once('close', code => code === 0 ? resolve() : reject(Error('burst writer failed')));
  })));
  await check(32, 'coalesced concurrent writer burst');
  await invoke('codex', 'burst', 'SessionEnd');
  await check(0, 'burst cleanup');
  const start = overrides => invoke('codex', 'config', 'UserPromptSubmit', {turn_id: 'test'}, overrides);
  fs.writeFileSync(config, '{"enabled":false}');
  await start();
  assert.deepEqual(markers('codex', 'config'), []);
  fs.writeFileSync(config, '{"enabled":"false","maxTurnSeconds":3}');
  await start({AGENT_TURN_AWAKE_MAX_SECONDS: ''});
  const deadline = await check(1, 'configured lease');
  await delay(1100);
  const old = listener;
  await stop(old);
  if (live) await eventually(() => !owned(old.pid).length, 'relay exit releases assertions');
  listener = launch(binary, 'listen');
  assert.equal(await check(1, 'listener restart'), deadline);
  await check(0, 'absolute lease expires after restart', 4000);
  assert.deepEqual(markers('codex', 'config'), []);
  fs.writeFileSync(config, '{malformed');
  await start({AGENT_TURN_AWAKE_MAX_SECONDS: '', MD_REVIEW_TURN_AWAKE_MAX_SECONDS: '10'});
  assert.ok((await check(1, 'legacy override')) <= Date.now() / 1000 + 10);
  const stale = path.join(dir, markers('codex', 'config')[0]);
  fs.writeFileSync(stale, 'malformed');
  await start({AGENT_TURN_AWAKE_MAX_SECONDS: '00060', MD_REVIEW_TURN_AWAKE_MAX_SECONDS: '1'});
  assert.ok(!fs.existsSync(stale));
  await eventually(() => Number(listener.lines.at(-1).split(' ')[1]) > Date.now() / 1000 + 50, 'new lease supersedes stale marker');
  fs.writeFileSync(config, '{"enabled":false}');
  await invoke('codex', 'config', 'Stop', {turn_id: 'test'});
  await check(0, 'disable still allows cleanup');
  fs.unlinkSync(config);
  const target = path.join(scratch, 'untouched');
  fs.writeFileSync(target, 'safe');
  fs.symlinkSync(target, stale);
  await eventually(() => !fs.existsSync(stale), 'reject symlink marker');
  assert.equal(fs.readFileSync(target, 'utf8'), 'safe');
  await check(0, 'invalid marker cannot arm');
  fs.mkdirSync(stale, {mode: 0o700});
  const legacy = path.join(scratch, 'md-review-turn-awake', 'codex-' + hash('legacy'));
  fs.mkdirSync(legacy, {recursive: true, mode: 0o700});
  const marker = path.join(legacy, 'main-' + hash('old') + '-123-456.active');
  const sibling = path.join(legacy, 'child-' + hash('sibling') + '-123-456.active');
  fs.writeFileSync(marker, '1');
  fs.writeFileSync(sibling, '2');
  await invoke('codex', 'legacy', 'Stop', {turn_id: 'old'});
  assert.ok(!fs.existsSync(marker) && fs.existsSync(sibling));
  await invoke('codex', 'legacy', 'SessionEnd');
  assert.ok(!fs.existsSync(sibling));
  for (const root of ['md-review-turn-awake', 'md-review-turn-awake-' + process.getuid()]) {
    const oldDir = path.join(scratch, root, 'codex-' + hash('upgrade'));
    fs.mkdirSync(oldDir, {recursive: true, mode: 0o700});
    const done = path.join(oldDir, 'done-' + hash(root));
    fs.writeFileSync(done, '', {mode: 0o600});
    await invoke('codex', 'upgrade', 'PreModelRequest', {turn_id: root});
    assert.deepEqual(markers('codex', 'upgrade'), [], 'respects 0.1.0 completion in ' + root);
    assert.ok(fs.existsSync(done));
  }
  const owner = launch(path.join(scratch, 'claude'), 'owner');
  const send = async command => {
    const n = owner.lines.length;
    owner.stdin.write(command);
    await eventually(() => owner.lines.length > n, 'owned Claude fixture did not respond');
  };
  await send('!');
  await check(1, 'headless owner');
  assert.ok(fs.lstatSync(stale).isDirectory(), 'directory with lease name is left untouched');
  fs.rmdirSync(stale);
  assert.ok(markers('claude', 'owner-fixture')[0].includes(`-${owner.pid}-`));
  await delay(5500);
  await check(1, 'no orphan timeout without observed inhibitor');
  await send('+');
  await delay(500);
  await send('-');
  await delay(1000);
  await send('+');
  await delay(4500);
  await check(1, 'replacement inhibitor cancels grace');
  await send('-');
  const lostAt = performance.now();
  await delay(2100);
  await check(1, 'grace retains lease');
  await stop(listener);
  listener = launch(binary, 'listen');
  await check(1, 'remaining grace survives listener restart');
  await check(0, 'original replacement deadline still enforced', 4200);
  const elapsed = performance.now() - lostAt;
  assert.ok(elapsed >= 4700 && elapsed < 6800, 'restart must not reset the five-second grace');
  await send('!');
  await check(1, 'rearmed owner');
  owner.stdin.end();
  assert.deepEqual(await owner.closed, [0, null]);
  await check(0, 'owner exit');
  assert.ok(!fs.readdirSync(dir).some(n => n.endsWith('.active')));
  await stop(listener);
  if (live) await eventually(() => !owned(listener.pid).length, 'all test assertions released');
});
