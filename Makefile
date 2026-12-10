BLOCKSDS ?= /opt/blocksds/core
NAME := COITUBE
GAME_TITLE := COITUBE
GAME_SUBTITLE := Exclusiv by COITUBE
GAME_AUTHOR := COITUBE
SOURCEDIRS := source
ARM7ELF := $(BLOCKSDS)/sys/arm7/main_core/arm7_dswifi_maxmod.elf
LIBS := -ldswifi9 -lnds9
LIBDIRS := $(BLOCKSDS)/libs/dswifi $(BLOCKSDS)/libs/libnds
include $(BLOCKSDS)/sys/default_makefiles/rom_arm9/Makefile
