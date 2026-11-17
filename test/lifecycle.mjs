// Explicit host probe: creates bounded macOS assertions, never changes timeouts.
// AGENT_TURN_AWAKE_TEST=1 AGENT_AWAKE_EVIDENCE_DIR=<private-dir> node --test test/lifecycle.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import { fileURLToPath } from 'node:url';
import { createHash, randomUUID } from 'node:crypto';
import { execFileSync, spawn } from 'node:child_process';
import { setTimeout as delay } from 'node:timers/promises';

const root = fileURLToPath(new URL('../plugins/agent-awake/', import.meta.url));
const enabled = process.platform === 'darwin' && process.env.AGENT_TURN_AWAKE_TEST === '1';
const hash = value => createHash('sha256').update(value).digest('hex');
const types = ['PreventUserIdleSystemSleep', 'PreventUserIdleDisplaySleep', 'UserIsActive'];

test('configured turn-awake commands retain independent work and release assertions', { skip: !enabled, timeout: 90000 }, async t => {
  const run = process.env.AGENT_AWAKE_EVIDENCE_DIR;
  assert.ok(run && fs.statSync(run).isDirectory(), 'select an existing private evidence directory');
  const installed = process.env.AGENT_TURN_AWAKE_TEST_INSTALLED === '1';
  const scratch = fs.mkdtempSync(path.join(os.tmpdir(), 'agent-awake-test-'));

  const fixtureHome = path.join(scratch, 'fixture-home');
  const pluginRoots = Object.fromEntries(['claude', 'codex'].map(h => {
    const suppliedRoot = process.env[`AGENT_AWAKE_${h.toUpperCase()}_PLUGIN_ROOT`];
    if (installed) {
      assert.ok(suppliedRoot && path.isAbsolute(suppliedRoot), 'installed checks require exact plugin roots');
      return [h, suppliedRoot];
    }
    const fixturePlugin = path.join(fixtureHome, 'plugins', h, 'agent-awake');
    fs.cpSync(root, fixturePlugin, {recursive: true});
    return [h, fixturePlugin];
  }));
  const helper = path.join(pluginRoots.claude, 'scripts/agent-turn-awake.sh');
  // HOME/config stay owned even when checking the installed executable bytes.
  const configFile = path.join(fixtureHome, '.config/agent-awake/config.json');
  fs.mkdirSync(path.dirname(configFile), {recursive: true});
  const env = { ...process.env, HOME: fixtureHome, TMPDIR: scratch, AGENT_AWAKE_CONFIG: configFile, AGENT_TURN_AWAKE_MAX_SECONDS: '60', MD_REVIEW_TURN_AWAKE_MAX_SECONDS: '' };
  const records = [];
  const assertionOwners = new Map();
  const rememberOwner = async pid => {
    if (assertionOwners.has(pid)) return;
    assert.ok(Number.isSafeInteger(pid) && pid > 0, 'known owned utility PID');
    const until = performance.now() + 1500;
    while (performance.now() < until) {
      let output = '';
      try { output = execFileSync('/usr/bin/pgrep', ['-P', String(pid), '-x', 'caffeinate'], {encoding: 'utf8'}); }
      catch (error) { if (error.status !== 1) throw error; }
      const owners = output.trim().split(/\s+/).filter(Boolean).map(Number);
      if (owners.length) {
        assert.equal(owners.length, 1, 'exactly one owned caffeinate child');
        assert.ok(owners.every(value => Number.isSafeInteger(value) && value > 0));
        const active = assertionsForOwners(owners);
        if (JSON.stringify(active) !== JSON.stringify([...types].sort())) { await delay(25); continue; }
        assertionOwners.set(pid, owners);
        records.push({utilityPid: pid, assertionOwnerPids: owners, activeTypes: active});
        return;
      }
      await delay(25);
    }
    assert.fail(`no assertion-owning child observed for owned utility ${pid}`);
  };
  const configs = Object.fromEntries(['claude', 'codex'].map(h => {
    const file = path.join(pluginRoots[h], 'hooks', `${h}.json`);
    const config = JSON.parse(fs.readFileSync(file, 'utf8'));
    for (const [event, groups] of Object.entries(config.hooks)) config.hooks[event] = groups.map(group => ({...group, hooks: group.hooks.filter(hook => hook.command?.includes('/scripts/agent-turn-awake.sh'))})).filter(group => group.hooks.length);
    return [h, config];
  }));
  const projects = new Map();
  const sessions = new Map();
  const session = harness => {
    const id = `awake-probe-${randomUUID()}`;
    sessions.set(id, harness);
    const project = path.join(scratch, `project-${sessions.size}`); fs.mkdirSync(project); projects.set(id, project);
    assert.throws(() => execFileSync('/usr/bin/git', ['rev-parse', '--show-toplevel'], {cwd: project, stdio: 'pipe'}), 'fixture is outside any Git tree');
    return id;
  };
  const sessionDir = (h, id) => path.join(scratch, 'md-review-turn-awake', `${h}-${hash(id)}`);
  const markers = (h, id) => {
    const dir = sessionDir(h, id);
    return fs.existsSync(dir) ? fs.readdirSync(dir).filter(n => n.endsWith('.active')).map(n => ({ name: n, pid: Number(fs.readFileSync(path.join(dir, n), 'utf8')) })) : [];
  };
  const call = (h, id, event, extra = {}, overrides = {}) => new Promise((resolve, reject) => {
    const hook = configs[h].hooks[event][0].hooks[0];
    const args = hook.args || [];
    assert.ok(args.every(arg => /^(start|stop|claude|codex)$/.test(arg)));
    const command = h === 'claude' ? hook.command.replaceAll('${CLAUDE_PLUGIN_ROOT}', pluginRoots[h]) : '/bin/sh';
    const commandArgs = h === 'claude' ? args : ['-c', hook.command];
    const child = spawn(command, commandArgs, { cwd: projects.get(id), env: { ...env, PLUGIN_ROOT: pluginRoots[h], CLAUDE_PLUGIN_ROOT: pluginRoots[h], CLAUDE_PROJECT_DIR: projects.get(id), ...overrides }, stdio: ['pipe', 'pipe', 'pipe'] });
    let stdout = '', stderr = '';
    child.stdout.on('data', b => { stdout += b; }); child.stderr.on('data', b => { stderr += b; });
    child.once('error', reject);
    child.once('close', async code => {
      try {
        if (code !== 0 || stdout || stderr) throw Error(`${h}/${event}: ${code}: ${stdout}${stderr}`);
        const starts = args[0] === 'start' || hook.command.endsWith(' start codex');
        if (starts) await Promise.all(markers(h, id).map(marker => rememberOwner(marker.pid)));
        resolve();
      } catch (error) { reject(error); }
    });
    child.stdin.end(JSON.stringify({ session_id: id, cwd: projects.get(id), hook_event_name: event, ...extra }));
  });
  const assertionsForOwners = owners => {
    const lines = execFileSync('/usr/bin/pmset', ['-g', 'assertions'], { encoding: 'utf8' }).split('\n');
    return lines.flatMap(line => {
      const match = /^\s*pid (\d+)\(caffeinate\):/.exec(line);
      return match && owners.includes(Number(match[1])) ? types.filter(type => line.includes(` ${type} named:`)) : [];
    }).sort();
  };
  const assertions = pid => {
    const owners = assertionOwners.get(pid);
    assert.ok(owners?.length, 'release checks require a previously observed assertion owner');
    return assertionsForOwners(owners);
  };
  const check = (label, pid, expected) => {
    const actual = assertions(pid);
    records.push({ label, pid, actual, at: new Date().toISOString() });
    assert.deepEqual(actual, [...expected].sort(), label);
  };
  try {
    await t.test('observer rejects an owned process without an assertion child', async () => {
      const child = spawn('/bin/sleep', ['5'], {stdio: 'ignore'});
      const closed = new Promise(resolve => child.once('close', resolve));
      assert.ok(child.pid > 0);
      try { await assert.rejects(rememberOwner(child.pid), /no assertion-owning child/); }
      finally { if (child.exitCode === null && child.signalCode === null && child.pid > 0) child.kill('SIGTERM'); await closed; }
    });
    for (const h of ['codex', 'claude']) await t.test(h, async () => {
      const id = session(h), other = session(h);
      const extra = h === 'codex' ? { turn_id: 'turn-a' } : {};
      const resumeEvent = h === 'codex' ? 'PreModelRequest' : 'PreToolUse';
      // Start without UserPromptSubmit, then repeat concurrent model/tool hooks.
      await call(h, id, resumeEvent, extra);
      const first = markers(h, id)[0]; assert.ok(first?.pid > 0);
      await Promise.all(Array.from({ length: 4 }, () => call(h, id, resumeEvent, extra)));
      assert.deepEqual(markers(h, id), [first], 'idempotent parallel callbacks');
      await delay(6500);
      check(`${h}: sustained beyond five seconds`, first.pid, types);
      await call(h, id, 'SubagentStart', { ...extra, agent_id: 'child-a' });
      await call(h, id, 'SubagentStart', { ...extra, agent_id: 'child-b' });
      await call(h, other, 'UserPromptSubmit', extra);
      const childA = markers(h, id).find(m => m.name.startsWith(`child-${hash('child-a')}`));
      const childB = markers(h, id).find(m => m.name.startsWith(`child-${hash('child-b')}`));
      const otherPid = markers(h, other)[0].pid;
      await call(h, id, 'Stop', extra); await delay(1400);
      check(`${h}: parent stopped`, first.pid, []);
      check(`${h}: child A survives parent`, childA.pid, types);
      check(`${h}: child B survives parent`, childB.pid, types);
      check(`${h}: other session survives`, otherPid, types);
      await call(h, id, 'SubagentStop', { ...extra, agent_id: 'child-a' }); await delay(1400);
      check(`${h}: one child stopped`, childA.pid, []);
      check(`${h}: sibling remains`, childB.pid, types);
      await call(h, id, 'SessionEnd'); await delay(1400);
      check(`${h}: session end clears child`, childB.pid, []);
      await call(h, other, h === 'codex' ? 'Interrupt' : 'StopFailure', extra); await delay(1400);
      check(`${h}: interrupt/failure cleanup`, otherPid, []);
      if (h === 'codex') {
        await call(h, id, 'PreModelRequest');
        await call(h, id, 'PreModelRequest', { turn_id: 'background-child', agent_id: 'background' });
        assert.equal(markers(h, id).length, 0, 'unpaired requests do not arm');
        await call(h, id, 'PreModelRequest', { turn_id: 'turn-old', agent_id: null });
        const oldPid = markers(h, id)[0].pid;
        await call(h, id, 'PreModelRequest', { turn_id: 'turn-new' });
        const pid = markers(h, id)[0].pid;
        await call(h, id, 'Stop', { turn_id: 'turn-old' }); await delay(1100);
        check('superseded Codex watcher exits', oldPid, []);
        check('late old Stop preserves new Codex turn', pid, types);
        await call(h, id, 'Stop', { turn_id: 'turn-new' });
        await call(h, id, 'PreModelRequest', { turn_id: 'turn-new' });
        assert.equal(markers(h, id).length, 0, 'completed turn cannot re-arm');
        for (let i = 0; i < 20; i++) await call(h, id, 'Stop', { turn_id: `done-${i}` });
        assert.equal(fs.readdirSync(sessionDir(h, id)).filter(n => n.startsWith('done-')).length, 16);
      } else {
        await call(h, id, 'SubagentStart', { agent_id: 'child-c' });
        const pid = markers(h, id)[0].pid;
        await call(h, id, 'Notification'); await delay(1400);
        check('Claude delayed idle cleanup', pid, []);
      }
      await call(h, id, 'SessionEnd');
      await call(h, id, 'UserPromptSubmit', extra, { AGENT_TURN_AWAKE_MAX_SECONDS: '2' });
      const leasePid = markers(h, id)[0].pid;
      await delay(3500);
      check(`${h}: abandoned lease expires`, leasePid, []);
      assert.equal(markers(h, id).length, 0);
      await call(h, id, resumeEvent, { turn_id: 'after-lease' });
      const rearmed = markers(h, id)[0]; assert.ok(rearmed?.pid > 0);
      const samples = [];
      for (let i = 0; i < 10; i++) {
        const started = performance.now();
        await call(h, id, resumeEvent, { turn_id: 'after-lease' });
        samples.push(performance.now() - started);
      }
      samples.sort((a, b) => a - b);
      records.push({ harness: h, fastPathMedianMs: samples[5], fastPathP95Ms: samples[9] });
      assert.deepEqual(markers(h, id), [rearmed], 'lease recovery is stable');
      fs.writeFileSync(path.join(sessionDir(h, id), rearmed.name), '99999999\n');
      await call(h, id, resumeEvent, { turn_id: 'after-lease' });
      const recovered = markers(h, id)[0];
      assert.notEqual(recovered.pid, rearmed.pid, 'stale marker is replaced');
      await delay(1400);
      check(`${h}: stale watcher cleans only its old marker`, rearmed.pid, []);
      check(`${h}: replacement survives old watcher exit`, recovered.pid, types);
    });
    await t.test('shared configuration applies to new leases and never blocks cleanup', async () => {
      const id = session('codex');
      fs.writeFileSync(configFile, JSON.stringify({enabled: false}));
      await call('codex', id, 'UserPromptSubmit', {turn_id: 'disabled'});
      assert.equal(markers('codex', id).length, 0);
      fs.writeFileSync(configFile, JSON.stringify({enabled: 'false', maxTurnSeconds: 2}));
      await call('codex', id, 'UserPromptSubmit', {turn_id: 'config-lease'}, {AGENT_TURN_AWAKE_MAX_SECONDS: ''});
      const first = markers('codex', id)[0].pid;
      await delay(3400); check('configured short lease expires', first, []);
      fs.writeFileSync(configFile, '{malformed');
      await call('codex', id, 'UserPromptSubmit', {turn_id: 'malformed'});
      const active = markers('codex', id)[0].pid; check('malformed config preserves default protection', active, types);
      fs.writeFileSync(configFile, JSON.stringify({enabled: false}));
      await call('codex', id, 'Stop', {turn_id: 'malformed'}); await delay(1400);
      check('disable does not block Stop cleanup', active, []);
      fs.rmSync(configFile);
    });
    await t.test('headless Claude stays protected and owner death releases', async () => {
      const id = session('claude');
      const dir = sessionDir('claude', id); fs.mkdirSync(dir, { recursive: true });
      const marker = path.join(dir, 'owned-headless.active'); fs.writeFileSync(marker, '');
      const owner = spawn('/bin/sleep', ['20'], { stdio: 'ignore' });
      const ownerClosed = new Promise(resolve => owner.once('close', resolve));
      assert.ok(owner.pid > 0);
      const watcher = spawn('/usr/bin/caffeinate', ['-diu', '-t', '15', helper, 'wait', 'claude', marker, String(owner.pid), String(Math.floor(Date.now() / 1000) + 15)], { env, stdio: 'ignore' });
      const watcherClosed = new Promise(resolve => watcher.once('close', resolve));
      assert.ok(watcher.pid > 0);
      try {
        await rememberOwner(watcher.pid);
        await delay(7000);
        check('headless owner without native inhibitor remains protected', watcher.pid, types);
        owner.kill('SIGTERM'); await ownerClosed; await watcherClosed;
        check('headless owner exit releases', watcher.pid, []);
        assert.equal(fs.existsSync(marker), false);
      } finally {
        if (owner.exitCode === null && owner.signalCode === null && owner.pid > 0) owner.kill('SIGTERM');
        await ownerClosed;
        fs.rmSync(marker, { force: true });
        await watcherClosed;
      }
    });
  } finally {
    await Promise.all([...sessions].map(([id, h]) => call(h, id, 'SessionEnd').catch(e => { records.push({ cleanupError: e.message }); })));
    await delay(1600);
    fs.writeFileSync(path.join(run, `lifecycle-${Date.now()}.json`), JSON.stringify(records, null, 2) + '\n');
    assert.ok([...sessions].every(([id, h]) => markers(h, id).length === 0), 'owned markers cleaned');
    for (const pid of assertionOwners.keys()) assert.deepEqual(assertions(pid), [], 'all observed owned assertions released');
    const ids = [...assertionOwners.keys(), ...[...assertionOwners.values()].flat()];
    if (ids.length) {
      let remaining = '';
      try { remaining = execFileSync('/bin/ps', ['-p', ids.join(','), '-o', 'pid=,stat='], {encoding: 'utf8'}); }
      catch (error) { if (error.status !== 1) throw error; }
      assert.equal(remaining.trim(), '', 'recorded owned utility and caffeinate processes exited');
    }
    fs.rmSync(scratch, { recursive: true });
  }
});
