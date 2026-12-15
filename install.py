"""Local Agent Awake installer. Run through ./install.sh as the login user."""
import argparse
import fcntl
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
BASE = Path.home() / ".local/share/agent-awake"
RELEASES = BASE / "releases"
RECEIPT = BASE / "profiles.json"
MARKET = "agent-awake-local"
PLUGIN = "agent-awake@" + MARKET
TOOLS = {"codex": "CODEX_HOME", "claude": "CLAUDE_CONFIG_DIR"}


def version(root):
    versions = set()
    for tool in TOOLS:
        manifest = root / f"plugins/agent-awake/.{tool}-plugin/plugin.json"
        data = json.loads(manifest.read_text())
        if data["name"] != "agent-awake" or not re.fullmatch(r"\d+\.\d+\.\d+", data["version"]):
            raise ValueError(f"Invalid manifest {manifest}")
        versions.add(data["version"])
    if len(versions) != 1:
        raise ValueError("Plugin versions disagree")
    return versions.pop()


def stage(release):
    # Copy only the marketplace and plugin payload. Never publish a partial tree.
    files = [Path(".agents/plugins/marketplace.json"), Path(".claude-plugin/marketplace.json")]
    files.extend(Path("plugins/agent-awake") / name for name in (
        ".claude-plugin/plugin.json", ".codex-plugin/plugin.json", "hooks/claude.json",
        "hooks/codex.json", "scripts/agent-turn-awake.sh"))
    RELEASES.mkdir(exist_ok=True)
    if not release.exists():
        with tempfile.TemporaryDirectory(dir=RELEASES) as tmp:
            for name in files:
                target = Path(tmp) / name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / name, target)
            os.rename(tmp, release)
    if release.is_symlink() or any((release / name).resolve() != release.resolve() / name
                                   or (release / name).read_bytes() != (ROOT / name).read_bytes()
                                   for name in files):
        raise ValueError(f"Release conflict at {release}. Inspect it or use a new version.")


def guard(action):
    result = subprocess.run([ROOT / "lid-guard.sh", action], text=True,
                            stdout=subprocess.PIPE if action == "status" else None)
    if result.stdout:
        print(result.stdout, end="", flush=True)
    if result.returncode:
        raise ValueError(f"Guard {action} failed. Check ./lid-guard.sh status and README recovery steps.")
    return dict(word.split("=", 1) for word in (result.stdout or "").split() if "=" in word)


def running(state):
    return (state.get("daemon") == state.get("relay") == "running"
            and state.get("connected") == "yes" and state.get("drain") == "absent")


def absent(state):
    return state.get("daemon") == state.get("relay") == "uninstalled"


def require_idle(state, expected_running):
    if not (running(state) if expected_running else absent(state)):
        raise ValueError("Guard state changed. Check ./lid-guard.sh status before retrying.")
    if (state.get("leases") != "0" or state.get("legacy") != "0"
            or any(state.get(k) != "absent" for k in ("journal", "batteryJournal", "acJournal", "drain"))):
        raise ValueError("Activity or pending recovery. Finish turns and check ./lid-guard.sh status first.")


class Profile:
    def __init__(self, tool, home):
        self.tool = tool
        self.home = home
        self.codex = tool == "codex"
        self.scope = [] if self.codex else ["--scope", "user"]

    def call(self, *args, query=False):
        env = dict(os.environ, **{TOOLS[self.tool]: self.home})
        command = [self.tool, "plugin", *args]
        result = subprocess.run(command, env=env, text=True, check=True,
                                stdout=subprocess.PIPE if query else None)
        if query:
            return json.loads(result.stdout)

    def inspect(self):
        print(f"{self.tool} home={self.home}", end=" ", flush=True)
        if not Path(self.home).exists():
            self.source, self.version, self.enabled = None, None, False
            print("directory absent")
            return
        data = self.call("marketplace", "list", "--json", query=True)
        entries = data["marketplaces"] if self.codex else data
        markets = [m for m in entries if m["name"] == MARKET]
        self.source = None
        if markets:
            market, = markets
            source = market["marketplaceSource"] if self.codex else market
            if (source["sourceType"] if self.codex else source["source"]) != ("local" if self.codex else "directory"):
                raise ValueError(f"Conflicting marketplace {MARKET}")
            self.source = Path(source["source"] if self.codex else source["path"]).resolve()
        if self.codex:
            entries = self.call("list", "--marketplace", MARKET, "--json", query=True)["installed"]
            plugins = [p for p in entries if p["pluginId"] == PLUGIN]
        else:
            plugins = [p for p in self.call("list", "--json", query=True) if p["id"] == PLUGIN]
            if any(p["scope"] != "user" for p in plugins):
                raise ValueError(f"Inspect non-user installation of {PLUGIN} before proceeding.")
        plugin, = plugins or [{}]
        self.version = plugin.get("version")
        self.enabled = plugin.get("enabled") is True
        print(f"marketplace={self.source or 'absent'} version={self.version or 'absent'} "
              f"enabled={'yes' if self.enabled else 'no'}", flush=True)

    def validate(self):
        if self.source:
            manifest = ".agents/plugins/marketplace.json" if self.codex else ".claude-plugin/marketplace.json"
            if (self.source.parent != RELEASES.resolve() or version(self.source) != self.source.name
                    or json.loads((self.source / manifest).read_text()) != json.loads((ROOT / manifest).read_text())):
                raise ValueError(f"Unrecognized marketplace {self.source}. Inspect it before proceeding.")
        elif self.version:
            raise ValueError(f"Existing {PLUGIN} without its marketplace. Inspect it before proceeding.")

    def current(self, release):
        return self.source == release.resolve() and self.version == release.name

    def install(self, release):
        if self.source != release.resolve():
            if self.source and self.codex:
                self.call("marketplace", "remove", MARKET)
            self.call("marketplace", "add", str(release), *self.scope)
        if self.codex:
            self.call("add", PLUGIN)
        else:
            self.call("update" if self.version else "install", PLUGIN, *self.scope)
        self.inspect()
        if not self.current(release) or not self.enabled:
            raise ValueError(f"Could not verify enabled {PLUGIN}. Check the native plugin manager.")

    def remove(self):
        if self.version:
            if self.codex:
                self.call("remove", PLUGIN)
            else:
                self.call("uninstall", PLUGIN, *self.scope, "--keep-data")
        if self.source:
            self.call("marketplace", "remove", MARKET, *self.scope)
        self.inspect()
        if self.source or self.version:
            raise ValueError(f"Removal incomplete for {PLUGIN}")


def relay_identity():
    link = Path.home() / "Library/LaunchAgents/local.agent-awake.lid-guard.relay.plist"
    try:
        info = link.lstat()
    except FileNotFoundError:
        return None
    if stat.S_ISLNK(info.st_mode):
        return [info.st_dev, info.st_ino, info.st_ctime_ns]
    return None


def save(profiles, installed_relay):
    with tempfile.NamedTemporaryFile(mode="w", dir=BASE, delete=False) as out:
        json.dump({"profiles": sorted(profiles), "installed_relay": installed_relay}, out, indent=2)
    os.replace(out.name, RECEIPT)


def discover():
    found = set()
    for tool, variable in TOOLS.items():
        marker = "config.toml" if tool == "codex" else "settings.json"
        base = Path.home() / ("." + tool)
        for candidate in [base, *base.parent.glob(base.name + "-*")]:
            if (candidate / marker).is_file():
                found.add((tool, str(candidate.resolve())))
        if os.environ.get(variable):
            candidate = Path(os.environ[variable]).expanduser()
            if candidate.is_dir():
                found.add((tool, str(candidate.resolve())))
    return sorted(found)


def main():
    parser = argparse.ArgumentParser(prog="./install.sh")
    parser.add_argument("action", nargs="?", default="install",
                        choices=["install", "status", "update", "uninstall", "discover"])
    parser.add_argument("--all-profiles", action="store_true",
                        help="install or inspect every home shown by discover")
    for tool in TOOLS:
        parser.add_argument(f"--{tool}-home", action="append", default=[], metavar="PATH",
                            help="repeat to select multiple configuration directories")
    args = parser.parse_args()
    if os.getuid() == 0 or sys.platform != "darwin":
        raise ValueError("Run on macOS as your login user, without sudo.")
    selected = [(tool, path) for tool in TOOLS for path in getattr(args, tool + "_home")]
    if args.action == "discover" or args.all_profiles:
        if selected or args.action not in ("discover", "install", "status"):
            parser.error("Use discover or --all-profiles separately from explicit homes, update and uninstall.")
        selected = discover()
        if args.action == "discover":
            for tool, home in selected:
                print(f"{tool} home={home}")
            return
        if not selected:
            raise ValueError("No profiles discovered. Specify configuration directories explicitly.")
    os.umask(0o077)
    if args.action != "status":
        BASE.mkdir(parents=True, exist_ok=True)
        lock = os.open(BASE, os.O_RDONLY)
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    receipt = json.loads(RECEIPT.read_text()) if RECEIPT.exists() else {"profiles": []}
    registered = set()
    for tool, home in receipt["profiles"]:
        if tool not in TOOLS or not Path(home).is_absolute() or str(Path(home).resolve()) != home:
            raise ValueError(f"Check stale profile in {RECEIPT}")
        registered.add((tool, home))
    installed_relay = receipt.get("installed_relay")
    if not selected and args.action != "install":
        selected = sorted(registered)
    if not selected and args.action != "uninstall":
        selected = [(tool, os.environ.get(var) or str(Path.home() / ("." + tool)))
                    for tool, var in TOOLS.items() if shutil.which(tool)]
    if not selected and args.action in ("install", "update"):
        raise ValueError("Install Codex or Claude Code and put its CLI on PATH first.")
    profiles = {}
    for tool, path in selected:
        if not path or not shutil.which(tool):
            raise ValueError(f"Check {tool} CLI and configuration directory.")
        home = Path(path).expanduser().resolve()
        if args.action == "install":
            home.mkdir(parents=True, exist_ok=True)
        elif (args.action == "update" or (args.action == "uninstall" and (tool, str(home)) in registered)) and not home.is_dir():
            raise ValueError(f"Missing configuration directory: {home}. Restore access and retry.")
        if home.exists() and not home.is_dir():
            raise ValueError(f"Not a directory: {home}")
        profiles[tool, str(home)] = Profile(tool, str(home))

    for profile in profiles.values():
        profile.inspect()
        if args.action != "status":
            profile.validate()
    state = guard("status")
    if args.action == "status":
        return
    if not running(state) and not absent(state):
        raise ValueError("Guard incomplete. Inspect ./lid-guard.sh status and README recovery steps.")
    if args.action == "uninstall":
        was_running = running(state)
        for key, profile in profiles.items():
            if profile.source or profile.version:
                require_idle(state or guard("status"), was_running)
                profile.remove()
                state = None
            if key in registered and not Path(profile.home).is_dir():
                raise ValueError(f"Lost access to {profile.home}. Restore access and retry.")
            registered.discard(key)
            save(registered, installed_relay)
        if not registered and installed_relay:
            if was_running:
                require_idle(state or guard("status"), True)
                if installed_relay == relay_identity():
                    guard("uninstall")
                else:
                    print("Relay identity changed. Leaving the current jobs installed.")
            save(registered, None)
        return

    release = RELEASES / version(ROOT)
    if absent(state):
        require_idle(state, False)
    stage(release)
    if absent(state):
        guard("install")
        installed_relay = relay_identity()
        save(registered, installed_relay)
        state = guard("status")
        if not running(state):
            raise ValueError("Listener not connected. Check ./lid-guard.sh status before retrying.")
    for key, profile in profiles.items():
        if not profile.current(release):
            require_idle(state or guard("status"), True)
        registered.add(key)
        save(registered, installed_relay)
        if not profile.current(release):
            profile.install(release)
            state = None
        elif not profile.enabled:
            raise ValueError(f"{PLUGIN} is disabled. Review its native settings.")
    print("Review and trust Codex hooks in /hooks. Use /reload-plugins in Claude or start fresh sessions.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError) as error:
        sys.exit(f"Agent Awake: {error}\nCheck ./install.sh status, resolve the issue and retry the same command.")
