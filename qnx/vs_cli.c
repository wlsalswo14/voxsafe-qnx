/*
 * Host test harness for the portable gate core (not shipped to QNX).
 *
 * Reads one request per line on stdin and prints one reply per line:
 *   STATE <name>  -> state change (on QNX this comes from /dev/vehicle/state)
 *   ALERT         -> collision alert (on QNX this is a pulse)
 *   STATUS        -> counters
 *   anything else -> command decision
 * CI builds it with gcc -std=c99 -Wall -Wextra -Werror and runs
 * tests/test_c_core.py, which compares every verdict with host/policy.py.
 */
#include <stdio.h>
#include <string.h>

#include "vs_core.h"

int main(void)
{
    vs_gate_t gate;
    char line[VS_LINE_MAX * 2];
    char out[VS_VERDICT_MAX];

    vs_gate_init(&gate);
    while (fgets(line, (int)sizeof(line), stdin) != NULL) {
        if (strncmp(line, "STATE", 5) == 0) {
            (void)vs_gate_set_state(&gate, line, out, sizeof(out));
        } else if (strncmp(line, "ALERT", 5) == 0) {
            vs_gate_alert(&gate, 0, out, sizeof(out));
        } else if (strncmp(line, "STATUS", 6) == 0) {
            vs_gate_status(&gate, out, sizeof(out));
        } else {
            (void)vs_gate_command(&gate, line, out, sizeof(out));
        }
        if (fputs(out, stdout) == EOF) {
            return 1;
        }
        if (fflush(stdout) == EOF) {
            return 1;
        }
    }
    return 0;
}
