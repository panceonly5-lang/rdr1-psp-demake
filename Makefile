TARGET = rdr1_demake
OBJS = src/main.o

INCDIR =
CFLAGS = -O2 -G0 -Wall
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)

LIBDIR =
LDFLAGS =
LIBS = -lpspgu -lpspgum -lm

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = RDR1 PSP Demake

PSPDEV ?= /usr/local/pspdev
PSPSDK_CANDIDATES := $(PSPDEV)/psp/sdk $(PSPDEV)/sdk $(shell psp-config --pspsdk-path 2>/dev/null)
PSPSDK := $(firstword $(foreach d,$(PSPSDK_CANDIDATES),$(if $(wildcard $(d)/build.mak),$(d),)))

ifeq ($(PSPSDK),)
$(error Could not locate build.mak inside $(PSPDEV))
endif

include $(PSPSDK)/build.mak
