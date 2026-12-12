#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

#define VS_CHANNEL_NAME "voxsafe_gate"
#define VS_PULSE_ALERT 1

int main(void)
{
    int chid;

    /* QNX-specific API: find the gate's named channel by name. */
    chid = name_open(VS_CHANNEL_NAME, 0);
    if (chid == -1) {
        fprintf(stderr, "alert_pulse: name_open(%s) failed: %s\n",
                VS_CHANNEL_NAME, strerror(errno));
        return 1;
    }

    /*
     * QNX-specific API: send a high-priority collision pulse to the gate
     * channel so it preempts normal vehicle commands.
     */
    if (MsgSendPulse(chid, VS_PRIO_ALERT, VS_PULSE_ALERT, NULL) == -1) {
        fprintf(stderr, "alert_pulse: MsgSendPulse failed: %s\n", strerror(errno));
        close(chid);
        return 1;
    }

    close(chid);
    return 0;
}
