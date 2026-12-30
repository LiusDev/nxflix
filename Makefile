# Builds nxflix.nro. Run inside the docker/Dockerfile environment, or
# with devkitPro and the packages listed there. Host tests: see tests/Makefile.
ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set. Run ./build.sh, which uses Docker)
endif
include $(DEVKITPRO)/libnx/switch_rules

NAME := nxflix
OUT := build/switch
APP_TITLE := NXFlix
APP_AUTHOR := personal build, based on NXMP
# Releases set it: ./build.sh APP_VERSION=1.2.3. The app never updates 0.0.0.
APP_VERSION ?= 0.0.0

PKG := $(PORTLIBS)/bin/aarch64-none-elf-pkg-config
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CPPFLAGS := -D__SWITCH__ -DNXFLIX_LIBJPEG -Isrc/platform -isystem third_party -isystem third_party/imgui \
	-isystem $(LIBNX)/include $(shell $(PKG) --cflags mpv libcurl libjpeg)
CXXFLAGS := -std=gnu++20 -O2 -g -Wall -Wextra -Wno-missing-field-initializers -ffunction-sections -fdata-sections -MMD -MP $(ARCH)
# Keep libmpv/FFmpeg's native Switch networking intact. The desktop tests use
# linker wrappers to exercise the server allowlist; wrapping these symbols in
# the statically linked Switch player crashes numeric loopback HLS loads.
LDFLAGS := -specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,--gc-sections
LIBS := -L$(LIBNX)/lib -Wl,--start-group $(shell $(PKG) --static --libs mpv libcurl libjpeg) -Wl,--end-group

SOURCES := $(wildcard src/core/*.cpp src/platform/*.cpp third_party/imgui/*.cpp)
OBJECTS := $(SOURCES:%.cpp=$(OUT)/%.o)
SHADERS := $(OUT)/romfs/shaders/imgui_vsh.dksh $(OUT)/romfs/shaders/imgui_fsh.dksh
ROMFS := $(patsubst romfs/%,$(OUT)/romfs/%,$(shell find romfs -type f))

.PHONY: all clean FORCE
all: $(NAME).nro

$(NAME).nro: $(OUT)/$(NAME).elf $(OUT)/$(NAME).nacp $(SHADERS) $(ROMFS) icon.jpg
	elf2nro $< $@ --icon=icon.jpg --nacp=$(OUT)/$(NAME).nacp --romfsdir=$(OUT)/romfs
# Changes only when the version does
$(OUT)/version: FORCE
	@mkdir -p $(@D)
	@echo '$(APP_VERSION)' | cmp -s - $@ || echo '$(APP_VERSION)' > $@
$(OUT)/src/platform/main.o: $(OUT)/version
$(OUT)/src/platform/main.o: CPPFLAGS += -DNXFLIX_VERSION='"$(APP_VERSION)"'
$(OUT)/$(NAME).nacp: Makefile $(OUT)/version
	@mkdir -p $(@D)
	nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@
$(OUT)/$(NAME).elf: $(OBJECTS)
	$(CXX) $(LDFLAGS) $^ $(LIBS) -o $@
$(OUT)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(OUT)/romfs/shaders/%_vsh.dksh: shaders/%_vsh.glsl
	@mkdir -p $(@D)
	uam -s vert -o $@ $<
$(OUT)/romfs/shaders/%_fsh.dksh: shaders/%_fsh.glsl
	@mkdir -p $(@D)
	uam -s frag -o $@ $<
$(OUT)/romfs/%: romfs/%
	@mkdir -p $(@D)
	cp $< $@
clean:
	rm -rf $(OUT) $(NAME).nro
-include $(OBJECTS:.o=.d)
