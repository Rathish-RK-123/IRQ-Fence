# Makefile - build the IRQ-Fence sample driver against an INSTALLED IRQ-Fence
# package: public headers ($(IRQF_PREFIX)/include) and libirqf_client only.
# Nothing from the IRQ-Fence source tree is used.
#
#   make IRQF_PREFIX=/opt/irqf                      (native QNX 8.0 target compiler)
#   make IRQF_PREFIX=... CC="qcc -Vgcc_ntoaarch64le" (QNX SDP 8.0 host; NOT verified
#                                                     by the project: no SDP was available)
#   make IRQF_PREFIX=... SHARED=1                   (link libirqf_client.so.2 instead)
#
# The resulting irqf-sample-driver uses the SYNTHETIC backend (software event
# source, no hardware interrupt). A hardware driver supplies its own backend
# (see sample_backend.h) and links the same way.
IRQF_PREFIX ?= /opt/irqf
CC ?= cc
CFLAGS ?= -std=c11 -D_QNX_SOURCE -O2 -g -Wall -Wextra
CPPFLAGS += -I$(IRQF_PREFIX)/include
ifeq ($(SHARED),1)
LDLIBS += -L$(IRQF_PREFIX)/lib -lirqf_client -Wl,-rpath,$(IRQF_PREFIX)/lib
else
LDLIBS += $(IRQF_PREFIX)/lib/libirqf_client.a
endif

SRCS = irqf_sample_driver.c sample_backend_synth.c

irqf-sample-driver: $(SRCS) sample_backend.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(SRCS) $(LDLIBS)

clean:
	rm -f irqf-sample-driver

.PHONY: clean
