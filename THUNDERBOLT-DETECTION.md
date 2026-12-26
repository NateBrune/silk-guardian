# Thunderbolt hotplug detection

Branch: `add-thunderbolt-support`
Status: opt-in implementation; hardware validation required

## Summary

Thunderbolt hotplug is not covered by the USB notifier. The Linux
Thunderbolt core has no generic in-module add/remove event API suitable
for silk, and the kernel owns `NETLINK_KOBJECT_UEVENT`. Opening a second
kernel socket for that protocol would fail.

This implementation instead uses two components:

1. `silk-tb-monitor.c` is a root service that listens to userspace
   kobject uevents on `NETLINK_KOBJECT_UEVENT`.
2. It forwards only `ACTION=add|remove` plus
   `SUBSYSTEM=thunderbolt` events to the module over a private
   `NETLINK_USERSOCK` socket.

The module validates the fixed trigger payload and requires
`CAP_SYS_ADMIN`. The trigger queues one work item, and the shared kill
switch preserves at-most-one firing for a module load.

## Enable

1. Uncomment `SILK_TB_DETECT` in `config.h`.
2. Build and install the module and monitor:

```shell
make clean
make
sudo make install-monitor
sudo systemctl enable --now silk-tb-monitor.service
sudo insmod silk.ko
```

For a DKMS installation, the module and monitor remain separate: DKMS
manages `silk.ko`, while `make install-monitor` installs the companion
binary and systemd unit.

The default configuration remains USB-only. The monitor is harmless if
started without the module because delivery is rejected with
`ECONNREFUSED`.

## Security and behavior

- The userspace monitor receives kobject uevents and parses exact
  `ACTION=add`, `ACTION=remove`, and `SUBSYSTEM=thunderbolt` fields.
- It does not run a shell command or expose a shell/sysfs trigger.
- The kernel socket accepts only a fixed `SILK-TB-HOTPLUG` payload from
  a sender with `CAP_SYS_ADMIN`.
- Every Thunderbolt add/remove event currently fires the kill switch.
  The USB whitelist is not applicable because Thunderbolt devices do not
  have a `usb_device_id`.
- `SILK_DRY_RUN` should be used for hardware testing. It logs the trigger
  and performs no shred or power-off.

## Test

Run the userspace parser test:

```shell
make test
make monitor
```

The test extracts `thunderbolt_uevent()` from `silk-tb-monitor.c`, then
checks normal and reversed field order, add/remove, strict subsystem
matching, unrelated events, truncated payloads, and empty payloads.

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
3. Start the monitor:
   `sudo systemctl enable --now silk-tb-monitor.service`
4. Plug and unplug a Thunderbolt device. Confirm matching uevents and
   dry-run kill-switch log messages.
5. With the dry-run result confirmed, remove `SILK_DRY_RUN`, rebuild,
   reload, and perform only the destructive test on the intended
   machine.

The monitor cannot prove that a particular kernel emits the expected
Thunderbolt uevent fields. Hardware and live payload capture are
required before production use.

## Limitations

- A root/systemd companion is now required for Thunderbolt coverage.
- The monitor must keep running; systemd restarts it if it exits.
- The kernel listener is only armed after the module loads and the
  monitor starts.
- Xdomain, dock, and USB4 behavior can differ by kernel and firmware.
- Remove events count as hotplug events.
- Vendor/product whitelisting for Thunderbolt is not implemented.
