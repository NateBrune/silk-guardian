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

#endif /* SILK_TB_MONITOR_H */
