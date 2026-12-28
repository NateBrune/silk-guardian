# Thunderbolt hotplug detection

Branch: `add-thunderbolt-support`
Status: opt-in implementation; hardware validation required

## Summary

Thunderbolt hotplug is not covered by the USB notifier. The Linux
Thunderbolt core has no generic in-module add/remove event API suitable
for silk, and the kernel owns `NETLINK_KOBJECT_UEVENT`. Opening a second
kernel socket for that protocol would fail.

This implementation instead uses two components:

1. `silk-tb-monitor.c` is a root companion that listens to userspace
   kobject uevents on `NETLINK_KOBJECT_UEVENT`.
2. It forwards only `ACTION=add|remove` plus
   `SUBSYSTEM=thunderbolt` events to the module over a private
   `NETLINK_USERSOCK` socket.

The module validates the fixed trigger payload and requires
`CAP_SYS_ADMIN`. The trigger queues one work item, and the shared kill
switch preserves at-most-one firing for a module load.

When `SILK_TB_DETECT` is enabled, the module spawns the monitor itself
at load time via `call_usermodehelper()`, so systemd is optional. A
spawned monitor has no supervisor, so it manages its own lifetime: it
probes the module every `SILK_TB_PING_INTERVAL_S` seconds and exits
once the module has been seen and then refuses
`SILK_TB_MAX_REFUSALS` consecutive probes (`ECONNREFUSED` means the
module's kernel socket is gone). A monitor started before the module
waits as long as it takes.

## Enable

1. Uncomment `SILK_TB_DETECT` in `config.h`.
2. Build and install the module and monitor:

```shell
make clean
make
sudo make install-monitor
sudo insmod silk.ko
```

The module spawns the monitor at load time
(`call_usermodehelper()`); systemd is optional.
`make install-monitor` also installs `silk-tb-monitor.service` for
those who prefer a supervised daemon — but do not run both: two
monitors relay every event twice (the kill switch still fires at most
once per module load, but duplicate triggers are noise).

For a DKMS installation, the module and monitor remain separate: DKMS
manages `silk.ko`, while `make install-monitor` installs the companion
binary and systemd unit. The module's spawn path works with DKMS too —
the binary just has to exist at `/usr/local/sbin/silk-tb-monitor`
before the module is loaded.

The default configuration remains USB-only. A monitor started without
the module waits indefinitely (its probes are refused until the
module's kernel socket appears); one that was running when the module
is unloaded exits after `SILK_TB_MAX_REFUSALS` refused probes (about
a minute at the default interval).

## Security and behavior

- The userspace monitor receives kobject uevents and parses exact
  `ACTION=add`, `ACTION=remove`, and `SUBSYSTEM=thunderbolt` fields.
- It does not run a shell command or expose a shell/sysfs trigger.
- The kernel socket accepts only a fixed `SILK-TB-HOTPLUG` payload from
  a sender with `CAP_SYS_ADMIN`.
- The monitor also probes the module every
  `SILK_TB_PING_INTERVAL_S` seconds with a `SILK-TB-PING` payload. The
  kernel socket validates the exact content and length of every
  message, so probes are silently dropped and can never fire the kill
  switch (pinned by `tests/run_liveness.sh`).
- Every Thunderbolt add/remove event currently fires the kill switch.
  The USB whitelist is not applicable because Thunderbolt devices do not
  have a `usb_device_id`.
- `SILK_DRY_RUN` should be used for hardware testing. It logs the trigger
  and performs no shred or power-off.

## Test

Run the userspace tests:

```shell
make test
make monitor
```

`make test` runs two harnesses, both of which extract functions
verbatim from the shipped sources so they cannot drift:
`run_uevent_parse.sh` checks normal and reversed field order,
add/remove, strict subsystem matching, unrelated events, truncated
payloads, and empty payloads; `run_liveness.sh` checks the monitor's
self-exit state machine (including that the probe payload can never
be a valid trigger) and probes live netlink to pin the
`ECONNREFUSED`-with-no-module assumption.

Build the module as usual:

```shell
make clean
make
```

Build warnings or errors from the kernel's own compiler/headers aside,
the module must build in USB-only, Thunderbolt, and Thunderbolt dry-run
configurations.

## Hardware validation

Use a disposable/test laptop. Save work and enable `SILK_DRY_RUN` first.

1. Plug the dock or cable and verify the device:
   `boltctl list`, `ls /sys/bus/thunderbolt/devices/`.
2. Start monitoring:
   `udevadm monitor -u -s thunderbolt`
   and `dmesg -w`.
3. The module spawns the monitor at `insmod` time — check `dmesg` for
   "Spawned /usr/local/sbin/silk-tb-monitor"; systemd is optional.
   If you prefer the supervised daemon instead, start it before step 4
   and do not run both.
4. Plug and unplug a Thunderbolt device. Confirm matching uevents and
   dry-run kill-switch log messages.
5. With the dry-run result confirmed, remove `SILK_DRY_RUN`, rebuild,
   reload, and perform only the destructive test on the intended
   machine.

The monitor cannot prove that a particular kernel emits the expected
Thunderbolt uevent fields. Hardware and live payload capture are
required before production use.

## Limitations

- A root companion binary is required for Thunderbolt coverage; the
  module spawns it at load time, so systemd is optional (the unit is
  still installed by `make install-monitor` for supervised setups).
- The spawned monitor exits about a minute after the module goes away
  (and waits indefinitely if started before the module); a
  systemd-supervised monitor is restarted instead.
- The kernel trigger listener is only armed while the module is
  loaded; Thunderbolt hotplug in that window is not seen.
- Xdomain, dock, and USB4 behavior can differ by kernel and firmware.
- Remove events count as hotplug events.
- Vendor/product whitelisting for Thunderbolt is not implemented.
