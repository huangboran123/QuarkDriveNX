ifeq ($(strip $(DEVKITPRO)),)
$(error 请在 devkitPro 终端中编译，并设置 DEVKITPRO)
endif

.DEFAULT_GOAL := all
TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

TARGET := QuarkDriveNX
BUILD := build
APP_TITLE := 云栈 · QuarkDrive NX
APP_AUTHOR := 小怪
APP_VERSION := 0.3.1
APP_ICON := $(TOPDIR)/art/icon.jpg
MEDIA_PORTLIBS ?= $(PORTLIBS)

ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
COMMON := $(ARCH) -O2 -g -Wall -Wextra -Wpedantic -ffunction-sections -fdata-sections \
	-finput-charset=UTF-8 -fexec-charset=UTF-8 -D__SWITCH__ \
	-I$(TOPDIR)/include -I$(TOPDIR)/native/include \
	-isystem $(TOPDIR)/third_party -isystem $(LIBNX)/include \
	-isystem $(MEDIA_PORTLIBS)/include -isystem $(PORTLIBS)/include
CFLAGS := $(COMMON) -std=c11
CXXFLAGS := $(COMMON) -std=c++17 -fno-exceptions -fno-rtti
LDFLAGS := $(ARCH) -specs=$(LIBNX)/switch.specs -Wl,-Map,$(TARGET).map
LIBPATHS := -L$(MEDIA_PORTLIBS)/lib -L$(PORTLIBS)/lib -L$(LIBNX)/lib
LIBS := -Wl,--start-group -lmpv -lavfilter -lavformat -lavcodec -lswresample -lswscale -lavutil \
	-lass -lharfbuzz -lfribidi -lfreetype -lpng16 -llua5.1 -lplacebo -lEGL -lglapi -ldrm_nouveau \
	-ldav1d -lwebp -lbz2 -lmbedtls -lmbedx509 -lmbedcrypto -lcurl -lz -lnx -Wl,--end-group
LD := $(CXX)

# Deliberately never compile the old bridge client. Only util is shared.
OBJECTS := main.o qdnx_wire.o qdnx_client.o qdnx_switch.o qdnx_media.o qdnx_image.o qdnx_playback.o \
	qdnx_view.o qdnx_input.o qdnx_playstats.o qdnx_session.o qdnx_vault.o qdnx_vault_switch.o util.o qrcodegen.o

ifneq ($(notdir $(CURDIR)),$(BUILD))
export TOPDIR := $(CURDIR)
export OUTPUT := $(CURDIR)/$(TARGET)
export VPATH := $(TOPDIR)/native/source:$(TOPDIR)/source:$(TOPDIR)/third_party
export DEPSDIR := $(TOPDIR)/$(BUILD)
export OFILES := $(OBJECTS)

.PHONY: all $(BUILD)
all: $(BUILD)

$(BUILD):
	@mkdir -p "$(BUILD)"
	@$(MAKE) --no-print-directory -C "$(BUILD)" -f "$(TOPDIR)/Makefile"

else
NROFLAGS := --icon=$(APP_ICON) --nacp=$(OUTPUT).nacp
.PHONY: all
all: $(OUTPUT).nro

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp $(APP_ICON)
$(OUTPUT).elf: $(OFILES)

-include $(OFILES:.o=.d)
endif
