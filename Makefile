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

PSPSDK := $(shell psp-config --pspsdk-path 2>/dev/null)
ifneq ($(wildcard $(PSPSDK)/lib/build.mak),)
include $(PSPSDK)/lib/build.mak
else
include $(PSPSDK)/build.mak
endif
