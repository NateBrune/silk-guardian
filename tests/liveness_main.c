/*
 * Test cases for tb_liveness_update(), extracted verbatim from
 * silk-tb-monitor.c by tests/run_liveness.sh.
 *
 * Pins the self-exit contract:
 *   - refusals before the module has ever been seen never exit (the
 *     documented workflow starts the monitor before insmod, and it
 *     must wait as long as it takes);
 *   - once the module has been seen, SILK_TB_MAX_REFUSALS consecutive
 *     ECONNREFUSED results mean it is gone and the monitor exits;
 *   - any successful send resets the count and latches saw_module;
 *   - other send errors (ENOBUFS, ...) are transient and not counted;
 *   - the liveness probe payload is not a valid trigger in either
 *     length or content, so a ping can never fire the kill switch.
 *
 * Plus one live netlink check of the errno assumption the accounting
 * keys on: with no silk module loaded, sendto() to NETLINK_USERSOCK
 * port 0 must fail with ECONNREFUSED. If a module happens to be
 * loaded on the test machine the probe is delivered instead - also
 * fine, and noted; what is under test is the exit logic, not the
 * module.
 */

#include "liveness_support.h"
#include <linux/netlink.h>
#include <sys/socket.h>
#include <unistd.h>

/* Returns 1 if the probe was refused with ECONNREFUSED (no module
 * loaded: the exit logic's premise holds), 2 if it was delivered (a
 * module is loaded on this machine), -1 on any unexpected error. */
static int live_probe(void)
{
    struct sockaddr_nl dest;
    struct sockaddr_nl self;
    char buf[NLMSG_SPACE(SILK_TB_PING_LEN)];
    struct nlmsghdr *nlh;
    int fd;
    ssize_t sent;

    fd = socket(AF_NETLINK, SOCK_DGRAM, NETLINK_USERSOCK);
    if (fd < 0)
        return -1;

    /* nl_pid 0 -> the kernel autobinds a port; joining no groups needs
     * no privileges, so this runs unprivileged. */
    memset(&self, 0, sizeof(self));
    self.nl_family = AF_NETLINK;
    if (bind(fd, (struct sockaddr *)&self, sizeof(self)) < 0) {
        close(fd);
        return -1;
    }

    memset(buf, 0, sizeof(buf));
    nlh = (struct nlmsghdr *)buf;
    nlh->nlmsg_len = NLMSG_LENGTH(SILK_TB_PING_LEN);
    nlh->nlmsg_type = NLMSG_MIN_TYPE;
    nlh->nlmsg_flags = NLM_F_REQUEST;
    nlh->nlmsg_seq = 1;
    memcpy(NLMSG_DATA(nlh), SILK_TB_PING, SILK_TB_PING_LEN);

    /* The module's kernel socket owns port 0 while the module is
     * loaded (netlink_kernel_create() inserts at port 0 regardless of
     * the protocol unit); nothing else can bind it. */
    memset(&dest, 0, sizeof(dest));
    dest.nl_family = AF_NETLINK;
    dest.nl_pid = 0;

    sent = sendto(fd, buf, nlh->nlmsg_len, 0,
                  (struct sockaddr *)&dest, sizeof(dest));
    close(fd);

    if (sent < 0 && errno == ECONNREFUSED)
        return 1;
    if (sent >= 0)
        return 2;
    return -1;
}

int main(void)
{
    bool seen;
    int n;
    bool all_continue;
    int i;
    int live;

    /* 1. First successful delivery: latches saw_module, never exits. */
    seen = false; n = 0;
    expect("first success latches seen",
           tb_liveness_update(&seen, &n, 0, 0) == TB_LIVENESS_CONTINUE &&
           seen && n == 0, 1);

    /* 2. Refusals before first sight: wait as long as it takes. */
    seen = false; n = 0; all_continue = true;
    for (i = 0; i < SILK_TB_MAX_REFUSALS * 2; i++)
        all_continue = all_continue &&
            (tb_liveness_update(&seen, &n, -1, ECONNREFUSED) == TB_LIVENESS_CONTINUE);
    expect("refusals before first sight never exit",
           all_continue && !seen, 1);

    /* 3. After first sight, below the threshold: keep waiting. */
    seen = true; n = 0; all_continue = true;
    for (i = 0; i < SILK_TB_MAX_REFUSALS - 1; i++)
        all_continue = all_continue &&
            (tb_liveness_update(&seen, &n, -1, ECONNREFUSED) == TB_LIVENESS_CONTINUE);
    expect("below threshold keeps waiting",
           all_continue && n == SILK_TB_MAX_REFUSALS - 1, 1);

    /* 4. After first sight, threshold reached: exit. */
    expect("threshold reached exits",
           tb_liveness_update(&seen, &n, -1, ECONNREFUSED) == TB_LIVENESS_EXIT &&
           n == SILK_TB_MAX_REFUSALS, 1);

    /* 5. A success after partial refusals resets the count. */
    seen = true; n = 5;
    expect("success resets refusals",
           tb_liveness_update(&seen, &n, 0, 0) == TB_LIVENESS_CONTINUE &&
           n == 0 && seen, 1);

    /* 6. Transient (non-ECONNREFUSED) errors are not counted. */
    seen = true; n = 0; all_continue = true;
    for (i = 0; i < SILK_TB_MAX_REFUSALS * 2; i++)
        all_continue = all_continue &&
            (tb_liveness_update(&seen, &n, -1, ENOBUFS) == TB_LIVENESS_CONTINUE);
    expect("transient errors not counted",
           all_continue && n == 0, 1);

    /* 7. The probe payload can never be a valid trigger: the module
     *    validates the exact content and length of every control
     *    message, so a ping is silently dropped there. */
    expect("ping payload length differs from trigger",
           SILK_TB_PING_LEN != SILK_TB_TRIGGER_LEN, 1);
    expect("ping payload content differs from trigger",
           strcmp(SILK_TB_PING, SILK_TB_TRIGGER) != 0, 1);

    /* 8. The errno assumption the accounting keys on, live. */
    live = live_probe();
    expect("live probe: refused (no module) or delivered (module present)",
           live > 0, 1);
    if (live == 2)
        printf("  note: a silk module is loaded here; the probe was delivered\n");

    printf("%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}