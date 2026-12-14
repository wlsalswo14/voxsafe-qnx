/*
 * alert_pulse - simulate a collision sensor.
 *
 * Sends one priority-30 pulse to vehicle_gate. The pulse value carries the low
 * 32 bits of ClockCycles() so the gate can print the delivery latency.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

#define VS_POLICY_NO_TABLES
#include "policy_table.h"
#include "vs_qnx.h"

int main(void)
{
    uint32_t stamp;
    int coid;

    /* QNX: the fd returned by open() doubles as a connection ID (coid). */
    coid = open(VS_PATH_CMD, O_WRONLY);
    if (coid == -1) {
        fprintf(stderr, "alert_pulse: open %s failed: %s\n", VS_PATH_CMD, strerror(errno));
        return EXIT_FAILURE;
    }

    /* QNX: ClockCycles() reads the free-running cycle counter. */
    stamp = (uint32_t)ClockCycles();
    /* QNX: a pulse is a non-blocking message; its priority (30) is inherited by the
     * gate thread that receives it, so it is served ahead of priority-10 commands. */
    if (MsgSendPulse(coid, VS_PRIO_ALERT, VS_PULSE_CODE_ALERT, (int)stamp) == -1) {
        fprintf(stderr, "alert_pulse: MsgSendPulse failed: %s\n", strerror(errno));
        (void)close(coid);
        return EXIT_FAILURE;
    }
    printf("alert_pulse: collision pulse sent (priority %d)\n", VS_PRIO_ALERT);

    if (close(coid) == -1) {
        perror("alert_pulse: close");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
