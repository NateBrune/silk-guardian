/* Userspace test support for the liveness accounting in
 * silk-tb-monitor.c. The script extracts tb_liveness_update() verbatim
 * and compiles it here against the real protocol header
 * (silk-tb-monitor.h), so the test pins the shipped constants and the
 * shared enum rather than copies of them. */

#ifndef LIVENESS_SUPPORT_H
#define LIVENESS_SUPPORT_H

#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include <stdbool.h>
#include <errno.h>

#include "silk-tb-monitor.h"

static enum tb_liveness_action tb_liveness_update(bool *saw_module,
                                                  int *refusals, int send_ret,
                                                  int send_errno);

static int pass, fail;
static void expect(const char *name, int got, int want) {
    printf("%-56s got=%d want=%d  %s\n", name, got, want,
           got == want ? "PASS" : "FAIL");
    got == want ? pass++ : fail++;
}

#endif /* LIVENESS_SUPPORT_H */
