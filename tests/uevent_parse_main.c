/* Test cases for thunderbolt_uevent(), extracted verbatim from silk-tb-monitor.c by
 * tests/run_uevent_parse.sh and compiled against uevent_parse_support.h.
 *
 * These pin the filter's parsing contract:
 *   - ACTION=add|remove (7-byte prefix) and SUBSYSTEM=thunderbolt
 *     (10-byte prefix, 11-byte value) must both be present to fire;
 *   - fields may appear in any order; extra fields are ignored;
 *   - other actions (change, move, ...) and other subsystems never fire;
 *   - truncated or empty messages are handled without crashing;
 *   - the early exit after both flags are set skips post-match junk.
 *
 * What these cannot prove: that the kernel emits Thunderbolt uevents on
 * hotplug, or the exact shape of a real payload. That needs hardware -
 * see THUNDERBOLT-DETECTION.md, section 6, for the hardware recipe and
 * where the event format comes from. */

#include "uevent_parse_support.h"

int main(void) {
    expect("normal order (add + thunderbolt)",       run_lit("ACTION=add\0SUBSYSTEM=thunderbolt\0DEVNAME=0-1\0SEQNUM=42\0"), 1);
    expect("reversed order (thunderbolt then add)",  run_lit("SUBSYSTEM=thunderbolt\0ACTION=add\0"), 1);
    expect("remove + thunderbolt + long junk after", run_lit("ACTION=remove\0SUBSYSTEM=thunderbolt\0DEVPATH=/devices/virtual/thunderbolt/thunderbolt0-1/x:0-1\0SEQNUM=99\0DRIVER=thunderbolt\0"), 1);
    expect("ACTION=change (not add/remove)",         run_lit("ACTION=change\0SUBSYSTEM=thunderbolt\0"), 0);
    expect("ACTION=add but SUBSYSTEM=usb",           run_lit("ACTION=add\0SUBSYSTEM=usb\0"), 0);
    expect("SUBSYSTEM=thunderbolt_port (strict)",    run_lit("ACTION=add\0SUBSYSTEM=thunderbolt_port\0"), 0);
    /* nlmsg_len cuts the message mid-field: no NUL before the end. */
    expect("truncated message (cut mid-field)",      run("ACTION=add\0SUBSYSTEM=thunderbolt\0", 25), 0);
    expect("empty payload",                          run("", 0), 0);

    printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
