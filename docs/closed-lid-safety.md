# Closed-lid safety and recovery

[Back to the Agent Awake README](../README.md)

The login listener tracks work in your account. A separate privileged daemon changes system power settings and records which changes it needs to undo. Read this guide before using the automatic plugin with a closed lid.

## Limits and defaults

The guard starts only after it observes active work while the lid is open. It sets `pmset disablesleep 1` while work is active, which can affect manual sleep even with the lid open. Keep the Mac ventilated and out of a bag while it is awake. This does not unlock the desktop or ensure network or remote-control availability.

The first observed lid closure starts one shared interval for overlapping turns. Time asleep counts toward the limit. A power-source change applies the new limit to the full elapsed interval.

| Setting | Default |
| --- | --- |
| Closed-lid interval on AC | 2 hours (7200 seconds) |
| Closed-lid interval on battery | 30 minutes (1800 seconds) |
| Minimum charge | 20%, including while connected to AC |

Both power profiles must report one `lowpowermode` value of `0` or `1` in `pmset -g custom`. Missing or duplicate values and formats such as `powermode` or `highpowermode` are unsupported. The guard cannot confirm closed-lid protection with an unsupported format.

While the lid is closed with no external display, the guard enables Low Power Mode for battery and AC, changing only profiles that were off. This can reduce performance. An online external display, including a sleeping or mirrored display, keeps the original modes. Connecting a display or reopening the lid restores modes changed by the guard. Disconnecting the last display while the lid is closed enables Low Power Mode if protection remains active. Display changes do not restart the closed-lid interval.

The guard restores its changes on low charge, missing power or lid data, relay loss, logout, lease expiry, elapsed closed-lid limit, or the last turn ending. It cannot restart closed-lid protection until the lid opens again. A manual reset of `SleepDisabled` while work is active also suppresses rearming until activity ends or the daemon restarts.

When protection ends, normal macOS sleep behavior resumes. The Mac may sleep before all power settings have been restored. Check them again after waking the Mac.

## Install the listener manually

Skip this section if you used `./install.sh`. It installs the listener and plugins together. For manual setup, use a trusted checkout on macOS with Apple Command Line Tools. Finish active turns, keep the lid open, and run as the logged-in GUI user without prefixing the command with `sudo`. First check status, then install the guard.

```sh
./lid-guard.sh status
./lid-guard.sh install
```

The install command asks for administrator authorization. It builds with Apple's clang as your user, installs a root-owned daemon and adds a login relay for your graphical session. The jobs appear as **Agent Awake** in Login Items. Installing the plugins alone does not install the listener.

For custom limits, use the following example **instead of** the default install command above. It sets one hour on AC, 15 minutes on battery and a 30% minimum charge. Use whole seconds from 1 through 86400 and a percentage from 1 through 100.

```sh
./lid-guard.sh install --ac-seconds 3600 --battery-seconds 900 --min-battery 30
```

Uninstall and reinstall to change these values. Keep your choices for the listener update procedure below.

## Check the guard and recover

With a turn active and the lid open, check status twice a few seconds apart before relying on protection.

```sh
./lid-guard.sh status
```

With the lid open during an active turn, and `SleepDisabled=0` before protection, look for these values.

- `daemon=running journal=present drain=absent`
- `relay=running connected=yes`
- A positive `leases` count for 0.2.x turns or a positive `legacy` count for 0.1.0 turns
- `lid=open` and `SleepDisabled=1`

Check the expected power source and charge. The status also reports `lowPowerBattery` and `lowPowerAC`. While the lid is open, these should match their original values. `external` is `1` for an online non-built-in display, `0` when none is present, and `-1` when detection fails.

The wrapper prints `snapshot=unverified` on every status run. Status is a momentary check, and the journal or power setting can belong to a crashed instance during restart. The probe reads the daemon's last aggregate and checks legacy watchers for the current user. It cannot verify which daemon armed `SleepDisabled`. Unknown values, a nonzero exit, `drain=requested`, unsupported `lowpowermode` data, or changing readings mean protection is not established. Do not close the lid until repeated status checks are stable and all required values are known.

After work ends, repeat the status check. Confirm absent journals and the original power values. If the guard changed `SleepDisabled`, expect `SleepDisabled=0`. Check `lowPowerBattery` and `lowPowerAC` against the values from before protection. The guard leaves a pre-existing `SleepDisabled=1` unchanged.

### If power settings do not return to normal

The daemon records ownership before changing settings and retries recovery through launchd after a crash. A crash can leave sleep disabled or Low Power Mode enabled until recovery succeeds. Do not manually delete the guard or its journals. The daemon restores sleep first, then each power profile. If the Mac sleeps during cleanup, check again after it wakes. If a profile is unreadable, its journal remains for a later retry. Avoid other tools that write these settings concurrently because macOS has no ownership token for them.

### Remove the listener or recover an interrupted installation

Finish all turns first. Removing the listener stops automatic protection for **every profile**, including those with plugins still installed. From the installing account, keep the lid open and run the recovery command.

```sh
./lid-guard.sh uninstall
```

The command requests administrator authorization and restores recorded changes before removing the jobs and files. If it cannot confirm disarm within 30 seconds, launchd supervision remains active. Retry uninstall after the interruption or failed recovery. Use the same command after an interrupted install that copied the binary. If only an empty `/private/var/db/local.agent-awake.lid-guard` directory remains, inspect it first. Remove only that empty directory with `sudo rmdir /private/var/db/local.agent-awake.lid-guard`.

## Update the native listener

`./install.sh update` updates plugin releases. It reuses an already connected listener, even when the listener source changed. The plugin version and native listener build can therefore differ.

To update the native listener from the current checkout, finish all active turns, keep the lid open, and record any custom limits. The commands below use the defaults. If you customized the limits, add your original options to the install command before running it.

```sh
./lid-guard.sh uninstall && ./lid-guard.sh install
```

Protection pauses between those commands. The listener accepts the existing 0.2.0 and 0.2.1 hook protocol, so this update does not require changing hook trust. After a manual replacement, the wrapper may leave these jobs installed when you uninstall the last plugin. Use the [manual removal steps](#remove-the-listener-or-recover-an-interrupted-installation) if needed. Confirm stable status before relying on protection again. If any step is interrupted, check status and retry recovery before continuing.
