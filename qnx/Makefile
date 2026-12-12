QCC ?= qcc
CCFLAGS ?= -Vgcc_ntox86_64
CPPFLAGS ?= -Iqnx
TARGETS := vehicle_gate vx_bridge alert_pulse

.PHONY: all clean

all: $(TARGETS)

vehicle_gate: qnx/vehicle_gate.c qnx/policy_table.h
	$(QCC) $(CCFLAGS) $(CPPFLAGS) -o $@ qnx/vehicle_gate.c

vx_bridge: qnx/vx_bridge.c
	$(QCC) $(CCFLAGS) $(CPPFLAGS) -o $@ qnx/vx_bridge.c

alert_pulse: qnx/alert_pulse.c qnx/policy_table.h
	$(QCC) $(CCFLAGS) $(CPPFLAGS) -o $@ qnx/alert_pulse.c

clean:
	rm -f $(TARGETS)
