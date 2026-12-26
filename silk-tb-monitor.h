/*
 * Privileged netlink control message used by silk-tb-monitor to tell
 * the silk module that a Thunderbolt add/remove uevent was observed.
 *
 * NETLINK_USERSOCK is used only as a private carrier. The module does
 * not listen to NETLINK_KOBJECT_UEVENT, so it cannot conflict with the
 * kernel's own kobject-uevent socket.
 */
#ifndef SILK_TB_MONITOR_H
#define SILK_TB_MONITOR_H

#define SILK_TB_TRIGGER "SILK-TB-HOTPLUG"
#define SILK_TB_TRIGGER_LEN (sizeof(SILK_TB_TRIGGER) - 1)

/*
 * Liveness probe.
 *
 * The module validates every control message against the exact
 * SILK_TB_TRIGGER payload and silently drops anything else, so the
 * monitor can periodically ping the module without any risk of
 * firing the kill switch: SILK_TB_PING differs from the trigger in
 * both length and content (pinned by tests/run_liveness.sh).
 *
 * The module's kernel socket owns NETLINK_USERSOCK port 0 while the
 * module is loaded (netlink_kernel_create() inserts at port 0,
 * regardless of protocol unit), so a sendto() to port 0 that fails
 * with ECONNREFUSED means the module is gone. The monitor exits after
 * SILK_TB_MAX_REFUSALS consecutive refusals -- but only once it has
 * seen the module at least once, so the documented "start the monitor
 * before insmod" workflow waits as long as it takes. This replaces
 * systemd's Restart=always as the cleanup path: when the module
 * spawns the monitor itself (call_usermodehelper), there is no
 * supervisor to reap a leftover process after unload.
 */
#define SILK_TB_PING "SILK-TB-PING"
#define SILK_TB_PING_LEN (sizeof(SILK_TB_PING) - 1)
#define SILK_TB_PING_INTERVAL_S 5
#define SILK_TB_MAX_REFUSALS 12

/* Result of tb_liveness_update() in silk-tb-monitor.c; shared with the
 * test harness so both compile against the same definition. */
enum tb_liveness_action {
	TB_LIVENESS_CONTINUE,
	TB_LIVENESS_EXIT,
};

#endif /* SILK_TB_MONITOR_H */
