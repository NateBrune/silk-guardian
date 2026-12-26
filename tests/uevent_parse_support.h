/* Userspace test support for the Thunderbolt uevent filter in
 * silk-tb-monitor.c. The script extracts field_equals() and
 * thunderbolt_uevent() verbatim and compiles them here against minimal
 * userspace types. */

#ifndef UEVENT_PARSE_SUPPORT_H
#define UEVENT_PARSE_SUPPORT_H

#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include <stdbool.h>

static bool field_equals(const char *field, size_t field_len,
                         const char *name, const char *value);
static bool thunderbolt_uevent(const char *payload, size_t payload_len);

static int run(const char *p, int plen)
{
    return thunderbolt_uevent(p, (size_t)plen);
}

/* A string literal with embedded NULs; its length is known at compile
 * time, so the payload bounds are exact. */
#define run_lit(s) run((s), (int)sizeof(s) - 1)

static int pass, fail;
static void expect(const char *name, int got, int want) {
    printf("%-46s got=%d want=%d  %s\n", name, got, want,
           got == want ? "PASS" : "FAIL");
    got == want ? pass++ : fail++;
}

#endif /* UEVENT_PARSE_SUPPORT_H */
