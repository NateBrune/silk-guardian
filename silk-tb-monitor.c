/*
 * silk-tb-monitor: privileged companion for the silk kernel module.
 *
 * The module cannot subscribe to Thunderbolt hotplug events directly
 * (no exported thunderbolt event API, tb_bus_type is not exported to
 * modules, and the kernel already owns the NETLINK_KOBJECT_UEVENT
 * socket), so this monitor runs as root, watches the kernel uevent
 * stream for Thunderbolt device add/remove events, and relays each
 * match to the module over a private NETLINK_USERSOCK control socket,
 * where the module re-validates the message and fires its kill switch.
 *
 * Lifecycle: normally started as a systemd service; the module can
 * also spawn it itself at load time (call_usermodehelper()). When
 * spawned that way there is no supervisor, so the monitor manages its
 * own lifetime: it probes the module every SILK_TB_PING_INTERVAL_S
 * seconds and exits once the module has been seen and then refuses
 * SILK_TB_MAX_REFUSALS consecutive probes (ECONNREFUSED means the
 * module's kernel socket is gone). Before the module has ever been
 * seen, refusals are ignored: the documented workflow starts the
 * monitor before insmod, and it must wait as long as it takes.
 */

#include <errno.h>
#include <linux/netlink.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "silk-tb-monitor.h"

static volatile sig_atomic_t stop;

static void handle_signal(int signum)
{
	(void)signum;
	stop = 1;
}

static bool field_equals(const char *field, size_t field_len,
                         const char *name, const char *value)
{
	size_t name_len = strlen(name);
	size_t value_len = strlen(value);

	if (field_len != name_len + 1 + value_len)
		return false;
	if (memcmp(field, name, name_len) != 0)
		return false;
	if (field[name_len] != '=')
		return false;
	return memcmp(field + name_len + 1, value, value_len) == 0;
}

static bool thunderbolt_uevent(const char *payload, size_t payload_len)
{
	bool action_match = false;
	bool tb_subsystem = false;
	const char *field = payload;
	const char *end = payload + payload_len;

	while (field < end) {
		const char *nul = memchr(field, '\0', (size_t)(end - field));
		size_t field_len;

		if (!nul)
			break;
		field_len = (size_t)(nul - field);

		if (field_equals(field, field_len, "ACTION", "add") ||
		    field_equals(field, field_len, "ACTION", "remove"))
			action_match = true;
		if (field_equals(field, field_len, "SUBSYSTEM", "thunderbolt"))
			tb_subsystem = true;

		if (action_match && tb_subsystem)
			return true;
		field = nul + 1;
	}

	return false;
}

/*
 * Liveness accounting for the private trigger socket.
 *
 * Two rules keep the monitor honest in both deployment modes:
 *
 *   - Before the module has ever been seen, refusals are ignored: the
 *     documented workflow starts the monitor before insmod, and it
 *     must wait as long as it takes.
 *   - Once the module has been seen, SILK_TB_MAX_REFUSALS consecutive
 *     ECONNREFUSED results mean it is gone (unloaded): exit instead of
 *     lingering forever. Without a supervisor -- the module spawns this
 *     process via call_usermodehelper() -- lingering would leak one
 *     process per module unload.
 *
 * Any other send error (ENOBUFS, EAGAIN, ...) is transient: it is not
 * counted and does not exit.
 *
 * Extracted verbatim by tests/run_liveness.sh, so the test cannot
 * drift from it.
 */
static enum tb_liveness_action tb_liveness_update(bool *saw_module,
						  int *refusals, int send_ret,
						  int send_errno)
{
	if (send_ret >= 0) {
		*saw_module = true;
		*refusals = 0;
		return TB_LIVENESS_CONTINUE;
	}

	if (send_errno == ECONNREFUSED) {
		(*refusals)++;
		if (*saw_module && *refusals >= SILK_TB_MAX_REFUSALS)
			return TB_LIVENESS_EXIT;
	}

	return TB_LIVENESS_CONTINUE;
}

static int open_uevent_socket(void)
{
	struct sockaddr_nl addr;
	int fd;

	fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
	if (fd < 0) {
		perror("socket(NETLINK_KOBJECT_UEVENT)");
		return -1;
	}

	memset(&addr, 0, sizeof(addr));
	addr.nl_family = AF_NETLINK;
	addr.nl_groups = 1;

	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("bind(NETLINK_KOBJECT_UEVENT)");
		close(fd);
		return -1;
	}

	return fd;
}

static int open_control_socket(void)
{
	struct sockaddr_nl addr;
	int fd;

	fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_USERSOCK);
	if (fd < 0) {
		perror("socket(NETLINK_USERSOCK)");
		return -1;
	}

	memset(&addr, 0, sizeof(addr));
	addr.nl_family = AF_NETLINK;

	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("bind(NETLINK_USERSOCK)");
		close(fd);
		return -1;
	}

	return fd;
}

/*
 * Send a fixed control payload to the module's kernel socket (the
 * NETLINK_USERSOCK socket bound to port 0). Returns 0 on success, or
 * -1 with errno set. Used for both the hotplug trigger and the
 * liveness probe; the module silently ignores anything that is not
 * the exact trigger payload.
 */
static int send_control(int fd, const char *payload, size_t payload_len)
{
	union {
		char bytes[NLMSG_SPACE(SILK_TB_TRIGGER_LEN > SILK_TB_PING_LEN ?
				       SILK_TB_TRIGGER_LEN : SILK_TB_PING_LEN)];
		struct nlmsghdr align;
	} message;
	struct sockaddr_nl dest;
	struct nlmsghdr *nlh;
	ssize_t sent;

	memset(&message, 0, sizeof(message));
	nlh = &message.align;
	nlh->nlmsg_len = NLMSG_LENGTH(payload_len);
	nlh->nlmsg_type = NLMSG_MIN_TYPE;
	nlh->nlmsg_flags = NLM_F_REQUEST;
	nlh->nlmsg_seq = 1;
	nlh->nlmsg_pid = 0;
	memcpy(NLMSG_DATA(nlh), payload, payload_len);

	memset(&dest, 0, sizeof(dest));
	dest.nl_family = AF_NETLINK;
	dest.nl_pid = 0;

	sent = sendto(fd, nlh, nlh->nlmsg_len, 0,
	              (struct sockaddr *)&dest, sizeof(dest));
	if (sent < 0)
		return -1;

	return 0;
}

static bool deadline_passed(const struct timespec *now,
			    const struct timespec *deadline)
{
	return now->tv_sec > deadline->tv_sec ||
	       (now->tv_sec == deadline->tv_sec &&
		now->tv_nsec >= deadline->tv_nsec);
}

static int timespec_timeout_ms(const struct timespec *now,
			       const struct timespec *deadline)
{
	if (deadline_passed(now, deadline))
		return 0;
	return (int)((deadline->tv_sec - now->tv_sec) * 1000 +
		     (deadline->tv_nsec - now->tv_nsec) / 1000000);
}

int main(void)
{
	char payload[8192];
	int uevent_fd;
	int control_fd;
	bool saw_module = false;
	bool module_gone = false;
	int refusals = 0;
	struct timespec now;
	struct timespec next_ping;

	uevent_fd = open_uevent_socket();
	if (uevent_fd < 0)
		return EXIT_FAILURE;

	control_fd = open_control_socket();
	if (control_fd < 0) {
		close(uevent_fd);
		return EXIT_FAILURE;
	}

	/* Use sigaction() without SA_RESTART: poll() and recv() must return
	 * EINTR so the loop can observe `stop` and exit promptly on
	 * SIGTERM/SIGINT. (signal() leaves the syscalls restarted, so the
	 * daemon would otherwise ignore SIGTERM until systemd's stop timeout
	 * SIGKILLs it.) */
	{
		struct sigaction sa;

		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = handle_signal;
		sigaction(SIGTERM, &sa, NULL);
		sigaction(SIGINT, &sa, NULL);
	}

	/*
	 * Log through syslog, not stdout: a call_usermodehelper()-spawned
	 * monitor has no stdout/stderr, and /dev/log is the one channel
	 * that reaches the journal in both deployment modes (systemd unit
	 * and module spawn).
	 */
	openlog("silk-tb-monitor", LOG_PID, LOG_DAEMON);
	syslog(LOG_INFO,
	       "watching for Thunderbolt hotplug uevents; probing the silk module every %d s",
	       SILK_TB_PING_INTERVAL_S);

	clock_gettime(CLOCK_MONOTONIC, &now);
	next_ping = now;
	next_ping.tv_sec += SILK_TB_PING_INTERVAL_S;

	while (!stop) {
		struct pollfd pfd = { .fd = uevent_fd, .events = POLLIN };
		int rc;
		ssize_t count;

		clock_gettime(CLOCK_MONOTONIC, &now);
		rc = poll(&pfd, 1, timespec_timeout_ms(&now, &next_ping));
		if (rc < 0) {
			if (errno == EINTR)
				continue;
			syslog(LOG_ERR, "poll(NETLINK_KOBJECT_UEVENT) failed: %s",
			       strerror(errno));
			break;
		}

		if (rc > 0) {
			count = recv(uevent_fd, payload, sizeof(payload), 0);
			if (count < 0) {
				if (errno == EINTR)
					continue;
				syslog(LOG_ERR, "recv(NETLINK_KOBJECT_UEVENT) failed: %s",
				       strerror(errno));
				break;
			}

			if (thunderbolt_uevent(payload, (size_t)count)) {
				int ret = send_control(control_fd,
						      SILK_TB_TRIGGER,
						      SILK_TB_TRIGGER_LEN);
				int err = ret < 0 ? errno : 0;

				if (tb_liveness_update(&saw_module, &refusals,
						      ret, err) == TB_LIVENESS_EXIT) {
					module_gone = true;
					break;
				}

				if (ret == 0)
					syslog(LOG_INFO, "Thunderbolt hotplug trigger sent");
				else if (err != ECONNREFUSED)
					syslog(LOG_WARNING, "trigger send failed: %s",
					       strerror(err));
			}
		}

		/* Liveness probe, on schedule and independent of events. */
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (deadline_passed(&now, &next_ping)) {
			int ret = send_control(control_fd,
					      SILK_TB_PING,
					      SILK_TB_PING_LEN);
			int err = ret < 0 ? errno : 0;

			/*
			 * A refusal before the module has ever been seen is
			 * the documented start-before-insmod workflow; stay
			 * quiet and keep waiting.
			 */
			if (ret < 0 && err != ECONNREFUSED)
				syslog(LOG_WARNING, "liveness probe failed: %s",
				       strerror(err));

			if (tb_liveness_update(&saw_module, &refusals,
					      ret, err) == TB_LIVENESS_EXIT) {
				module_gone = true;
				break;
			}

			/* Reschedule from now, not from the stale deadline. */
			next_ping = now;
			next_ping.tv_sec += SILK_TB_PING_INTERVAL_S;
		}
	}

	if (module_gone)
		syslog(LOG_INFO,
		       "silk module no longer present (%d consecutive refused probes); exiting",
		       refusals);

	close(control_fd);
	close(uevent_fd);
	closelog();

	return (stop || module_gone) ? EXIT_SUCCESS : EXIT_FAILURE;
}