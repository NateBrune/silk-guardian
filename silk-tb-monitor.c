#include <errno.h>
#include <linux/netlink.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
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

static int send_trigger(int fd)
{
	union {
		char bytes[NLMSG_SPACE(SILK_TB_TRIGGER_LEN)];
		struct nlmsghdr align;
	} message;
	struct sockaddr_nl dest;
	struct nlmsghdr *nlh;
	ssize_t sent;

	memset(&message, 0, sizeof(message));
	nlh = &message.align;
	nlh->nlmsg_len = NLMSG_LENGTH(SILK_TB_TRIGGER_LEN);
	nlh->nlmsg_type = NLMSG_MIN_TYPE;
	nlh->nlmsg_flags = NLM_F_REQUEST;
	nlh->nlmsg_seq = 1;
	nlh->nlmsg_pid = 0;
	memcpy(NLMSG_DATA(nlh), SILK_TB_TRIGGER, SILK_TB_TRIGGER_LEN);

	memset(&dest, 0, sizeof(dest));
	dest.nl_family = AF_NETLINK;
	dest.nl_pid = 0;

	sent = sendto(fd, nlh, nlh->nlmsg_len, 0,
	              (struct sockaddr *)&dest, sizeof(dest));
	if (sent < 0) {
		if (errno != ECONNREFUSED)
			perror("sendto(SILK_TB_TRIGGER)");
		return -1;
	}

	return 0;
}

int main(void)
{
	char payload[8192];
	int uevent_fd;
	int control_fd;

	uevent_fd = open_uevent_socket();
	if (uevent_fd < 0)
		return EXIT_FAILURE;

	control_fd = open_control_socket();
	if (control_fd < 0) {
		close(uevent_fd);
		return EXIT_FAILURE;
	}

	printf("silk-tb-monitor: watching Thunderbolt hotplug uevents\n");
	fflush(stdout);

	/* Use sigaction() without SA_RESTART: recv() must return EINTR so
	 * the loop can observe `stop` and exit promptly on SIGTERM/SIGINT.
	 * (signal() leaves recv() restarted, so the daemon would otherwise
	 * ignore SIGTERM until systemd's stop timeout SIGKILLs it.) */
	{
		struct sigaction sa;

		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = handle_signal;
		sigaction(SIGTERM, &sa, NULL);
		sigaction(SIGINT, &sa, NULL);
	}

	for (;;) {
		ssize_t count;

		if (stop)
			break;

		count = recv(uevent_fd, payload, sizeof(payload), 0);
		if (count < 0) {
			if (errno == EINTR)
				continue;
			perror("recv(NETLINK_KOBJECT_UEVENT)");
			break;
		}

		if (thunderbolt_uevent(payload, (size_t)count)) {
			if (send_trigger(control_fd) == 0) {
				printf("silk-tb-monitor: Thunderbolt hotplug trigger sent\n");
				fflush(stdout);
			}
		}
	}

	close(control_fd);
	close(uevent_fd);
	return EXIT_SUCCESS;
}
