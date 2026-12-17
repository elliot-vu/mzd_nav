# Makefile — hud_osm: libpatch-blmjcicarplay.so (CarPlay HUD + speed-limit engine) + công cụ.
#
#   make so        # build .so ARMv7 glibc trong Docker (image hud_osm-m3-builder) -> build/so/
#   make lanetest  # build tools/lanetest TĨNH musl armv7 qua Docker              -> build/lanetest
#   make host      # build native tools/splimd_host (test trên máy dev)           -> build/splimd_host
#   make btle_shim # build libbtle_shim.so (LD_PRELOAD vào bds) trong Docker      -> build/so_btle/
#   make btle_test # test host native (ASan+UBSan) cho tools/btle_shim/btle_core
#   make test      # gom: core_test lane_test match_test hud_logic_test splim_logic_test
#                  #       script_test (tests/run_all.sh) + host --marks-selftest + lane_regression.sh + btle_test
#   make core_test / hud_logic_test / splim_logic_test / script_test  # từng suite riêng
#   make payload   # chép .so + libbtle_shim.so + scripts/settings-row.sh vào installer/app/
#   make btle_payload # chép libbtle_shim.so vào installer_btle/app/ (bộ cài USB RIÊNG)
#                  # và tạo lại installer/app/checksums.txt
#   make clean
#
# Layout: cphud/ (C++ .so, AGPL) · core/ (C99 libc+libm, dùng chung .so và tools/) ·
#         tools/ (lanetest, splimd_host) · scripts/ (build_index*.py, settings-row.sh).
#
# Toolchain .so: m3-toolchain (gcc 4.9.1, glibc 2.11) nằm trong image tại /opt/m3-toolchain.

DOCKER      ?= docker
TC_IMAGE    ?= hud_osm-m3-builder
TC_DIR      ?= /opt/m3-toolchain
TRIPLE      := arm-cortexa9_neon-linux-gnueabi
MUSL_IMAGE  ?= muslcc/x86_64:armv7l-linux-musleabihf

BUILD   := build
APP     := installer/app
DRUN    := $(DOCKER) run --rm --platform linux/amd64 -v "$(CURDIR)":/work -w /work

.PHONY: all so lanetest host lane_test match_test core_test hud_logic_test splim_logic_test script_test test payload clean _so vmprobe _vmprobe btle_shim _btle_shim btle_test btle_payload hudsigntest hudtest_payload usercfg usercfg_host usercfg_test usercfg_smoke
all: so lanetest host

# ---------------------------------------------------------------- .so (chạy trong container)
so:
	$(DRUN) $(TC_IMAGE) make -f Makefile _so
	@echo "built -> $(BUILD)/so/libpatch-blmjcicarplay.so"

# Phần dưới chạy BÊN TRONG container (toolchain ở $(TC_DIR)).
CXX     := $(TC_DIR)/bin/$(TRIPLE)-g++
CC_ARM  := $(TC_DIR)/bin/$(TRIPLE)-gcc
SYSROOT := $(TC_DIR)/$(TRIPLE)/sysroot
SODIR   ?= $(BUILD)/so
EXTRA_DEFS ?=

ARCH := -march=armv7-a -mtune=cortex-a9 -mfpu=neon

# -D_GLIBCXX_USE_CXX11_ABI=0: libstdc++ 6.0.14 trên xe chỉ biết ABI string cũ (COW).
# -fvisibility=hidden: giấu symbol; -fPIC bắt buộc cho .so.
# SPLIM_SYSCALL_CLOCK: core/ đọc đồng hồ bằng syscall -> không cần -lrt (không thêm NEEDED).
CXXFLAGS_SO := -std=c++11 --sysroot=$(SYSROOT) $(ARCH) -fPIC -fvisibility=hidden \
               -D_GLIBCXX_USE_CXX11_ABI=0 -Icore -Iusercfg \
               -O3 -DNDEBUG -ffunction-sections -fdata-sections -flto $(EXTRA_DEFS)
CFLAGS_SO   := -std=c99 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -fPIC -fvisibility=hidden \
               -Icore -Iusercfg -DSPLIM_SYSCALL_CLOCK -O2 -DNDEBUG -ffunction-sections -fdata-sections -flto $(EXTRA_DEFS)
LDFLAGS_SO  := --sysroot=$(SYSROOT) -shared -Wl,--no-undefined -lpthread -ldl -lm \
               -O3 -flto -Wl,--gc-sections -Wl,-s -Wl,-soname,libpatch-blmjcicarplay.so

CPP_SRCS := $(shell find cphud -name '*.cpp' -type f)
# .so dùng thêm phần client dùng chung của usercfg (parse dòng settings + HTTP loopback); phần còn lại của usercfg/ KHÔNG vào .so.
C_SRCS   := $(wildcard core/*.c) usercfg/usercfg_logic.c usercfg/usercfg_net.c
CPP_OBJS := $(patsubst %.cpp,$(SODIR)/%.o,$(CPP_SRCS))
C_OBJS   := $(patsubst %.c,$(SODIR)/%.o,$(C_SRCS))

_so: $(SODIR)/libpatch-blmjcicarplay.so

$(SODIR)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) -MD $(CXXFLAGS_SO) -c $< -o $@

$(SODIR)/%.o: %.c
	@mkdir -p $(@D)
	$(CC_ARM) -MD $(CFLAGS_SO) -c $< -o $@

$(SODIR)/libpatch-blmjcicarplay.so: $(CPP_OBJS) $(C_OBJS)
	$(CXX) $^ $(LDFLAGS_SO) -o $@

-include $(CPP_OBJS:.o=.d) $(C_OBJS:.o=.d)

# ---------------------------------------------------------------- usercfg (chương trình riêng, musl tĩnh ARMv7; nguồn trong usercfg/)
USERCFG_SRCS := usercfg/main.c usercfg/usercfg_logic.c usercfg/usercfg_net.c core/splim_config.c core/dbus_wire.c core/splim_util.c
usercfg: $(BUILD)/usercfg

$(BUILD)/usercfg: $(USERCFG_SRCS) $(wildcard usercfg/*.h core/*.h)
	@mkdir -p $(BUILD)
	$(DRUN) $(MUSL_IMAGE) sh -c 'cc -std=gnu99 -O2 -Wall -Wextra -march=armv7-a -mtune=cortex-a9 -mfpu=neon -static \
	  -Icore -Iusercfg -o $(BUILD)/usercfg $(USERCFG_SRCS) -lpthread && strip $(BUILD)/usercfg'
	@file $(BUILD)/usercfg

# host: bản có D-Bus GIẢ (UC_HOST_STUB, độ trễ $$UC_STUB_DELAY_MS) cho smoke test
usercfg_host: $(BUILD)/usercfg_host
$(BUILD)/usercfg_host: $(USERCFG_SRCS) $(wildcard usercfg/*.h core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -DUC_HOST_STUB -Icore -Iusercfg -o $@ $(USERCFG_SRCS) -lpthread

usercfg_test: $(BUILD)/usercfg_test
	$(BUILD)/usercfg_test
$(BUILD)/usercfg_test: usercfg/test/usercfg_logic_test.c usercfg/usercfg_logic.c core/splim_config.c core/splim_util.c $(wildcard usercfg/*.h core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Icore -Iusercfg -o $@ usercfg/test/usercfg_logic_test.c usercfg/usercfg_logic.c core/splim_config.c core/splim_util.c

usercfg_smoke: $(BUILD)/usercfg_host
	sh usercfg/test/smoke.sh $(BUILD)/usercfg_host

# ---------------------------------------------------------------- lanetest (musl tĩnh ARMv7)
lanetest: $(BUILD)/lanetest

$(BUILD)/lanetest: tools/lanetest.c core/dbus_wire.c core/dbus_wire.h core/splim_types.h
	@mkdir -p $(BUILD)
	$(DRUN) $(MUSL_IMAGE) sh -c 'cc -O2 -Wall -march=armv7-a -mtune=cortex-a9 -mfpu=neon -static \
	  -Icore -o $(BUILD)/lanetest tools/lanetest.c core/dbus_wire.c && strip $(BUILD)/lanetest'
	@file $(BUILD)/lanetest

# ---------------------------------------------------------------- hudsigntest (musl tĩnh ARMv7, bộ thử biển tốc độ HUD)
hudsigntest: $(BUILD)/hudsigntest

$(BUILD)/hudsigntest: tools/hudsigntest.c core/dbus_wire.c core/dbus_wire.h core/splim_types.h
	@mkdir -p $(BUILD)
	$(DRUN) $(MUSL_IMAGE) sh -c 'cc -O2 -Wall -march=armv7-a -mtune=cortex-a9 -mfpu=neon -static \
	  -Icore -o $(BUILD)/hudsigntest tools/hudsigntest.c core/dbus_wire.c && strip $(BUILD)/hudsigntest'
	@file $(BUILD)/hudsigntest

# chép vào installer_hudtest/app/ (bộ USB RIÊNG) + checksums.txt
hudtest_payload: $(BUILD)/hudsigntest
	@mkdir -p installer_hudtest/app
	cp $(BUILD)/hudsigntest installer_hudtest/app/hudsigntest
	@f=installer_hudtest/app/hudsigntest; \
	 if command -v md5sum >/dev/null 2>&1; then m=$$(md5sum $$f | cut -d' ' -f1); else m=$$(md5 -q $$f); fi; \
	 echo "$$m $$(wc -c < $$f | tr -d ' ') hudsigntest" > installer_hudtest/app/checksums.txt
	@cat installer_hudtest/app/checksums.txt

# ---------------------------------------------------------------- host (native, để test)
host: $(BUILD)/splimd_host

$(BUILD)/splimd_host: tools/splimd_host.c $(wildcard core/*.c) $(wildcard core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Icore -o $@ tools/splimd_host.c $(wildcard core/*.c) -lm

# ---------------------------------------------------------------- lane_test (native, regression)
lane_test: $(BUILD)/lane_poly_test $(BUILD)/lane_lookup_test
	$(BUILD)/lane_poly_test
	$(BUILD)/lane_lookup_test

$(BUILD)/lane_poly_test: tools/lane_poly_test.c core/lane_index.c core/lane_index.h core/splim_util.c core/splim_util.h
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Icore -o $@ tools/lane_poly_test.c core/lane_index.c core/splim_util.c -lm

$(BUILD)/lane_lookup_test: tools/lane_lookup_test.c core/lane_index.c core/lane_index.h core/splim_util.c core/splim_util.h
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Icore -o $@ tools/lane_lookup_test.c core/lane_index.c core/splim_util.c -lm

# ---------------------------------------------------------------- match_test (splim_index: open/match/way_forward/way_chain)
match_test: $(BUILD)/splim_match_test
	$(BUILD)/splim_match_test

$(BUILD)/splim_match_test: tools/splim_match_test.c core/splim_index.c core/splim_index.h core/splim_types.h
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Icore -o $@ tools/splim_match_test.c core/splim_index.c -lm

# ---------------------------------------------------------------- core_test (nmea, lds_gps, dbus_wire, config, util, vbs_bcm, lane_log, autostreet)
CORE_TEST_SRCS := $(addprefix core/,nmea.c lds_gps.c dbus_wire.c splim_config.c splim_util.c vbs_bcm.c lane_log.c autostreet.c gps_filter.c lane_loss.c)

core_test: $(BUILD)/core_test
	$(BUILD)/core_test

$(BUILD)/core_test: tools/core_test.c $(CORE_TEST_SRCS) $(wildcard core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Icore -o $@ tools/core_test.c $(CORE_TEST_SRCS) -lm

# ---------------------------------------------------------------- hud_logic_test / splim_logic_test (logic thuần C++)
# Nguồn C biên dịch thành object C riêng rồi link bằng c++.
HOSTOBJ := $(BUILD)/hostobj
CXX_HOST := c++ -std=c++11 -O2 -Wall -Wextra

$(HOSTOBJ)/%.o: core/%.c $(wildcard core/*.h)
	@mkdir -p $(HOSTOBJ)
	cc -std=gnu99 -O2 -Wall -Wextra -Icore -c $< -o $@

hud_logic_test: $(BUILD)/hud_logic_test
	$(BUILD)/hud_logic_test

$(BUILD)/hud_logic_test: tools/hud_logic_test.cpp cphud/hud/hud_logic.cpp cphud/hud/hud_logic.h \
    $(HOSTOBJ)/lane_index.o $(HOSTOBJ)/splim_util.o $(wildcard cphud/*.h core/*.h)
	@mkdir -p $(BUILD)
	$(CXX_HOST) -Icore -Icphud -o $@ tools/hud_logic_test.cpp cphud/hud/hud_logic.cpp $(HOSTOBJ)/lane_index.o $(HOSTOBJ)/splim_util.o -lm

splim_logic_test: $(BUILD)/splim_logic_test
	$(BUILD)/splim_logic_test

$(BUILD)/splim_logic_test: tools/splim_logic_test.cpp $(wildcard cphud/splim/*.h) \
    cphud/splim/vmhud_logic.cpp cphud/splim/splim_engine_logic.cpp cphud/splim/hudnav_logic.cpp \
    $(HOSTOBJ)/autostreet.o $(HOSTOBJ)/splim_config.o $(wildcard cphud/*.h core/*.h)
	@mkdir -p $(BUILD)
	$(CXX_HOST) -Icore -Icphud -Icphud/splim -o $@ tools/splim_logic_test.cpp \
	  cphud/splim/vmhud_logic.cpp cphud/splim/splim_engine_logic.cpp cphud/splim/hudnav_logic.cpp \
	  $(HOSTOBJ)/autostreet.o $(HOSTOBJ)/splim_config.o -lm

# ---------------------------------------------------------------- script_test (build_index, settings-row, installer sandbox)
script_test:
	sh tests/run_all.sh

# ---------------------------------------------------------------- test: gom toan bo test host
test: core_test lane_test match_test hud_logic_test splim_logic_test usercfg_test usercfg_smoke script_test host
	$(BUILD)/splimd_host --marks-selftest
	sh tools/lane_regression.sh
	@$(MAKE) --no-print-directory btle_test

# ---------------------------------------------------------------- payload cho bộ cài USB
# Chép sản phẩm build vào installer/app/ rồi tạo lại checksums.txt (md5 size tên) cho các
# file CÓ MẶT. Index (vn_speed_waze.idx) do scripts/build_index.py sinh (cả tốc độ + làn), đặt thủ công vào installer/app/.
CKSUM_FILES := libpatch-blmjcicarplay.so libbtle_shim.so usercfg settings-row.sh vn_speed_waze.idx vn_lanes_waze.idx vn_speed_hkt.idx vn_lanes_hkt.idx

payload: so btle_shim usercfg
	@mkdir -p $(APP)
	cp $(SODIR)/libpatch-blmjcicarplay.so $(APP)/libpatch-blmjcicarplay.so
	cp $(BTLE_OBJ)/libbtle_shim.so $(APP)/libbtle_shim.so
	cp $(BUILD)/usercfg $(APP)/usercfg
	chmod 755 $(APP)/usercfg
	cp scripts/settings-row.sh $(APP)/settings-row.sh
	chmod 755 $(APP)/settings-row.sh
	@md5() { if command -v md5sum >/dev/null 2>&1; then md5sum "$$1" | cut -d' ' -f1; else md5 -q "$$1"; fi; }; \
	 CK=$(APP)/checksums.txt; \
	 printf '' > $$CK; \
	 for f in $(CKSUM_FILES); do \
	   [ -f "$(APP)/$$f" ] || continue; \
	   echo "$$(md5 "$(APP)/$$f") $$(wc -c < "$(APP)/$$f" | tr -d ' ') $$f" >> $$CK; \
	 done
	@cat $(APP)/checksums.txt

# ---------------------------------------------------------------- btle_shim (LD_PRELOAD vào bds)
# C99 thuần + pthread/dl, không -lrt (đồng hồ bằng syscall). Nguồn: tools/btle_shim/.
BTLE_OBJ  := $(BUILD)/so_btle
BTLE_SRCS := tools/btle_shim/shim.c tools/btle_shim/btle_core.c tools/btle_shim/le_gatt.c tools/btle_shim/vmhud_proto.c tools/btle_shim/aes128.c
CFLAGS_BTLE := -std=gnu99 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -fPIC -fvisibility=hidden -O2 -DNDEBUG
LDFLAGS_BTLE := --sysroot=$(SYSROOT) -shared -Wl,--no-undefined -lpthread -ldl -Wl,-s -Wl,-soname,libbtle_shim.so

btle_shim:
	$(DRUN) $(TC_IMAGE) make -f Makefile _btle_shim
	@echo "built -> $(BTLE_OBJ)/libbtle_shim.so"

_btle_shim:
	@mkdir -p $(BTLE_OBJ)
	$(CC_ARM) $(CFLAGS_BTLE) $(BTLE_SRCS) $(LDFLAGS_BTLE) -o $(BTLE_OBJ)/libbtle_shim.so

# Test host (native): ASan + UBSan, fuzz với seed cố định.
# Bộ cài USB riêng cho shim: installer_btle/app/{libbtle_shim.so,checksums.txt} (md5 size tên)
btle_payload: btle_shim
	@mkdir -p installer_btle/app
	cp $(BTLE_OBJ)/libbtle_shim.so installer_btle/app/libbtle_shim.so
	@f=installer_btle/app/libbtle_shim.so; \
	 if command -v md5sum >/dev/null 2>&1; then m=$$(md5sum $$f | cut -d' ' -f1); else m=$$(md5 -q $$f); fi; \
	 echo "$$m $$(wc -c < $$f | tr -d ' ') libbtle_shim.so" > installer_btle/app/checksums.txt
	@cat installer_btle/app/checksums.txt

btle_test: $(BUILD)/btle_test
	$(BUILD)/btle_test

$(BUILD)/btle_test: tools/btle_shim/btle_test.c tools/btle_shim/btle_core.c tools/btle_shim/le_gatt.c tools/btle_shim/vmhud_proto.c tools/btle_shim/aes128.c $(wildcard tools/btle_shim/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -Itools/btle_shim -o $@ \
	  tools/btle_shim/btle_test.c tools/btle_shim/btle_core.c tools/btle_shim/le_gatt.c tools/btle_shim/vmhud_proto.c tools/btle_shim/aes128.c

# ---------------------------------------------------------------- vmprobe (USB doc lap, khong dung HUD mod)
# libvmprobe.so = tools/vmprobe/vmprobe.cpp doc lap (inject vao carplayd); bo USB build/usb_vmprobe/.
VMP_OBJ   := $(BUILD)/so_vmprobe
VMP_USB   := $(BUILD)/usb_vmprobe

_vmprobe:
	@mkdir -p $(VMP_OBJ)
	$(CXX) $(CXXFLAGS_SO) -fno-exceptions -fno-rtti -Wall -Wextra -c tools/vmprobe/vmprobe.cpp -o $(VMP_OBJ)/vmprobe.o
	$(CXX) -Wl,--as-needed $(VMP_OBJ)/vmprobe.o $(subst libpatch-blmjcicarplay.so,libvmprobe.so,$(LDFLAGS_SO)) -Wl,--as-needed -o $(VMP_OBJ)/libvmprobe.so
	$(CXX) $(CXXFLAGS_SO) -DVMPROBE_DIAG -fno-exceptions -fno-rtti -Wall -Wextra -c tools/vmprobe/vmprobe.cpp -o $(VMP_OBJ)/vmprobe_diag.o
	$(CXX) -Wl,--as-needed $(VMP_OBJ)/vmprobe_diag.o $(subst libpatch-blmjcicarplay.so,libvmprobe_diag.so,$(LDFLAGS_SO)) -Wl,--as-needed -o $(VMP_OBJ)/libvmprobe_diag.so

.PHONY: vmprobe
vmprobe:
	$(DRUN) $(TC_IMAGE) make -f Makefile _vmprobe
	mkdir -p $(VMP_USB)/app
	rm -f $(VMP_USB)/*.up $(VMP_USB)/jci-autoupdate $(VMP_USB)/run.sh "$(VMP_USB)/Huong dan.txt"
	cp tools/vmprobe/usb/*.up tools/vmprobe/usb/jci-autoupdate tools/vmprobe/usb/run.sh "tools/vmprobe/usb/Huong dan.txt" $(VMP_USB)/
	cp $(VMP_OBJ)/libvmprobe.so $(VMP_OBJ)/libvmprobe_diag.so $(VMP_USB)/app/
	@md5() { if command -v md5sum >/dev/null 2>&1; then md5sum "$$1" | cut -d' ' -f1; else md5 -q "$$1"; fi; }; \
	 for f in libvmprobe.so libvmprobe_diag.so; do echo "$$(md5 $(VMP_USB)/app/$$f) $$(wc -c < $(VMP_USB)/app/$$f | tr -d ' ') $$f"; done > $(VMP_USB)/app/checksums.txt
	@cat $(VMP_USB)/app/checksums.txt
	@echo "vmprobe USB -> $(VMP_USB)/ (chep toan bo ra USB)"

clean:
	rm -rf $(BUILD)
