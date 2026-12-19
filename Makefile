# Makefile — hud_osm: libpatch-blmjcicarplay.so (CHỈ CarPlay HUD client) + 4 dịch vụ riêng (usercfg, navigation_hud_svc, drive_assist_svc, btle_svc) + công cụ.
#
#   make so        # build .so ARMv7 glibc trong Docker (image hud_osm-m3-builder) -> build/so/
#   make lanetest  # build tools/lanetest TĨNH musl armv7 qua Docker              -> build/lanetest
#   make host      # build native tools/splimd_host (test trên máy dev)           -> build/splimd_host
#   make btle_shim # build libbtle_shim.so (LD_PRELOAD vào bds) trong Docker      -> build/so_btle/
#   make btle_test # test host native (ASan+UBSan) cho src/btle_shim/btle_core
#   make drive_assist # build drive_assist_svc (glibc 2.11, Docker) -> build/drive_assist_svc + kiểm objdump -T
#   make btle_svc  # build btle_svc (Vietmap BLE, glibc 2.11, Docker) -> build/btle_svc + kiểm objdump -T
#   make test      # gom: btle_smoke vmhud_logic_test cp_logic_test core_test lane_test match_test hud_logic_test vm_logic_test splim_logic_test da_smoke
#                  #       script_test (tests/run_all.sh) + host --marks-selftest + lane_regression.sh + btle_test
#   make core_test / hud_logic_test / vm_logic_test / / splim_logic_test / script_test  # từng suite riêng
#   make payload   # chép .so + libbtle_shim.so + scripts/settings-row.sh vào installer/packages/nav/app/ (+ installer/ui/)
#                  # và tạo lại các checksums.txt (nav/app, ui, lib, nav/lib, từng package)
#   make clean
#
# Layout: src/cphud/ (C++ .so, AGPL) · src/jcidbus/ (binding libjcidbus dùng chung .so + navigation_hud_svc) · src/navigation_hud_svc/ (gửi HUD) · src/drive_assist_svc/ (tốc độ + làn) · src/core/ (C99 libc+libm, dùng chung .so và tools/) ·
#         tools/ (lanetest, splimd_host) · scripts/ (build_index*.py, settings-row.sh).
#
# Toolchain .so: m3-toolchain (gcc 4.9.1, glibc 2.11) nằm trong image tại /opt/m3-toolchain.

DOCKER      ?= docker
TC_IMAGE    ?= hud_osm-m3-builder
TC_DIR      ?= /opt/m3-toolchain
TRIPLE      := arm-cortexa9_neon-linux-gnueabi
MUSL_IMAGE  ?= muslcc/x86_64:armv7l-linux-musleabihf

BUILD   := build
NAV     := installer/packages/nav
APP     := $(NAV)/app
UIP     := installer/ui
DRUN    := $(DOCKER) run --rm --platform linux/amd64 -v "$(CURDIR)":/work -w /work

.PHONY: checksums all so lanetest host lane_test match_test core_test hud_logic_test splim_logic_test script_test test payload clean _so vmprobe _vmprobe btle_shim _btle_shim btle_test usercfg usercfg_host usercfg_test usercfg_smoke navhud _navhud navhud_host navhud_test navhud_smoke drive_assist _drive_assist drive_assist_host da_smoke vm_logic_test vmhud_logic_test cp_logic_test cp_health_test symcheck btle_svc _btle_svc btle_svc_host btle_smoke health_svc health_svc_host health_logic_test health_smoke apps_test installer_ui installer_ui_host installer_ui_test hudlog_test
all: so lanetest host

# ---------------------------------------------------------------- .so (chạy trong container)
so:
	$(DRUN) $(TC_IMAGE) make -f Makefile _so symcheck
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
# SPLIM_SYSCALL_CLOCK: src/core/ đọc đồng hồ bằng syscall -> không cần -lrt (không thêm NEEDED).
CXXFLAGS_SO := -std=c++11 --sysroot=$(SYSROOT) $(ARCH) -fPIC -fvisibility=hidden \
               -D_GLIBCXX_USE_CXX11_ABI=0 -Isrc/core -Isrc/usercfg -Isrc/navigation_hud_svc \
               -O3 -DNDEBUG -ffunction-sections -fdata-sections -flto $(EXTRA_DEFS)
CFLAGS_SO   := -std=c99 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -fPIC -fvisibility=hidden \
               -Isrc/core -Isrc/usercfg -Isrc/navigation_hud_svc -DSPLIM_SYSCALL_CLOCK -O2 -DNDEBUG -ffunction-sections -fdata-sections -flto $(EXTRA_DEFS)
LDFLAGS_SO  := --sysroot=$(SYSROOT) -shared -Wl,--no-undefined -lpthread -ldl -lm \
               -O3 -flto -Wl,--gc-sections -Wl,-s -Wl,-soname,libpatch-blmjcicarplay.so

CPP_SRCS := $(shell find src/cphud -name '*.cpp' -type f) src/jcidbus/libjcidbus.cpp src/navigation_hud_svc/client/nh_source.cpp
# .so chỉ còn CarPlay: client navigation_hud_svc (nh_http); KHÔNG còn src/usercfg/Vietmap (đã sang btle_svc).
C_SRCS   := src/core/splim_util.c src/core/hudlog.c src/navigation_hud_svc/nh_http.c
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

# ---------------------------------------------------------------- usercfg (chương trình riêng, musl tĩnh ARMv7; nguồn trong src/usercfg/)
USERCFG_SRCS := src/usercfg/main.c src/usercfg/usercfg_logic.c src/usercfg/usercfg_net.c src/core/splim_config.c src/core/dbus_wire.c src/core/splim_util.c src/core/hudlog.c
usercfg: $(BUILD)/usercfg

$(BUILD)/usercfg: $(USERCFG_SRCS) $(wildcard src/usercfg/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	$(DRUN) $(MUSL_IMAGE) sh -c 'cc -std=gnu99 -O2 -Wall -Wextra -march=armv7-a -mtune=cortex-a9 -mfpu=neon -static \
	  -Isrc/core -Isrc/usercfg -o $(BUILD)/usercfg $(USERCFG_SRCS) -lpthread && cp $(BUILD)/usercfg $(BUILD)/usercfg.debug && strip $(BUILD)/usercfg'
	@file $(BUILD)/usercfg

# host: bản có D-Bus GIẢ (UC_HOST_STUB, độ trễ $$UC_STUB_DELAY_MS) cho smoke test
usercfg_host: $(BUILD)/usercfg_host
$(BUILD)/usercfg_host: $(USERCFG_SRCS) $(wildcard src/usercfg/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -DUC_HOST_STUB -Isrc/core -Isrc/usercfg -o $@ $(USERCFG_SRCS) -lpthread

usercfg_test: $(BUILD)/usercfg_test
	$(BUILD)/usercfg_test
$(BUILD)/usercfg_test: src/usercfg/test/usercfg_logic_test.c src/usercfg/usercfg_logic.c src/core/splim_config.c src/core/splim_util.c $(wildcard src/usercfg/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -Isrc/usercfg -o $@ src/usercfg/test/usercfg_logic_test.c src/usercfg/usercfg_logic.c src/core/splim_config.c src/core/splim_util.c

usercfg_smoke: $(BUILD)/usercfg_host
	sh src/usercfg/test/smoke.sh $(BUILD)/usercfg_host

# ---------------------------------------------------------------- navigation_hud_svc (dich vu rieng gui HUD; glibc 2.11 m3 toolchain, nguon src/navigation_hud_svc/)
# KHONG bien dich file nao cua src/cphud/. Ban ARM them jci_vbs_navi_client + src/jcidbus/libjcidbus (-DNH_JCI); ban host (-DNH_HOST_STUB) bo qua.
NH_DIR     := src/navigation_hud_svc
NH_OBJ     := $(BUILD)/navhud_obj
NH_CPP     := $(NH_DIR)/main.cpp $(NH_DIR)/nh_merge.cpp $(NH_DIR)/nh_sender.cpp $(NH_DIR)/hud_logic.cpp
NH_CPP_ARM := $(NH_CPP) $(NH_DIR)/jci_vbs_navi_client.cpp src/jcidbus/libjcidbus.cpp
NH_C       := $(NH_DIR)/nh_http.c src/core/lane_index.c src/core/splim_util.c src/core/dbus_wire.c src/core/hudlog.c
NH_INC     := -Isrc/core -I$(NH_DIR)

navhud:
	$(DRUN) $(TC_IMAGE) make -f Makefile _navhud symcheck
	@echo "built -> $(BUILD)/navigation_hud_svc"

_navhud:
	@rm -rf $(NH_OBJ); mkdir -p $(NH_OBJ)
	for f in $(NH_C); do $(CC_ARM) -std=gnu99 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -O2 -DNDEBUG -DSPLIM_SYSCALL_CLOCK $(NH_INC) -c $$f -o $(NH_OBJ)/$$(echo $$f | tr / _).o || exit 1; done
	for f in $(NH_CPP_ARM); do $(CXX) -std=c++11 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -O2 -DNDEBUG -D_GLIBCXX_USE_CXX11_ABI=0 -DSPLIM_SYSCALL_CLOCK -DNH_JCI $(NH_INC) -c $$f -o $(NH_OBJ)/$$(echo $$f | tr / _).o || exit 1; done
	$(CXX) --sysroot=$(SYSROOT) $(NH_OBJ)/*.o -lpthread -ldl -lm -Wl,-s -o $(BUILD)/navigation_hud_svc

navhud_host: $(BUILD)/navhud_host
$(BUILD)/navhud_host: $(NH_CPP) $(NH_C) $(wildcard $(NH_DIR)/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -I$(NH_DIR) -c $(NH_DIR)/nh_http.c -o $(BUILD)/nh_http_h.o
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -c src/core/lane_index.c -o $(BUILD)/nh_li_h.o
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -c src/core/splim_util.c -o $(BUILD)/nh_su_h.o
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -c src/core/hudlog.c -o $(BUILD)/nh_hl_h.o
	c++ -std=c++11 -O2 -Wall -Wextra -DNH_HOST_STUB $(NH_INC) -o $@ $(NH_CPP) $(BUILD)/nh_http_h.o $(BUILD)/nh_li_h.o $(BUILD)/nh_su_h.o $(BUILD)/nh_hl_h.o -lpthread -lm

navhud_test: $(BUILD)/navhud_test
	$(BUILD)/navhud_test
$(BUILD)/navhud_test: $(NH_DIR)/test/navhud_logic_test.cpp $(NH_DIR)/nh_merge.cpp $(NH_DIR)/nh_sender.cpp $(NH_DIR)/hud_logic.cpp $(NH_DIR)/nh_http.c $(wildcard $(NH_DIR)/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -c src/core/lane_index.c -o $(BUILD)/nht_li.o
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -c src/core/splim_util.c -o $(BUILD)/nht_su.o
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -I$(NH_DIR) -c $(NH_DIR)/nh_http.c -o $(BUILD)/nht_http.o
	c++ -std=c++11 -O2 -Wall -Wextra $(NH_INC) -o $@ $(NH_DIR)/test/navhud_logic_test.cpp $(NH_DIR)/nh_merge.cpp $(NH_DIR)/nh_sender.cpp $(NH_DIR)/hud_logic.cpp $(BUILD)/nht_http.o $(BUILD)/nht_li.o $(BUILD)/nht_su.o -lm

nh_source_test: $(BUILD)/nh_source_test
	$(BUILD)/nh_source_test
$(BUILD)/nh_source_test: $(NH_DIR)/test/nh_source_test.cpp $(NH_DIR)/client/nh_source.cpp $(NH_DIR)/client/nh_source.h $(NH_DIR)/nh_http.c $(wildcard $(NH_DIR)/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -I$(NH_DIR) -c $(NH_DIR)/nh_http.c -o $(BUILD)/nhs_http.o
	c++ -std=c++11 -O2 -Wall -Wextra $(NH_INC) -o $@ $(NH_DIR)/test/nh_source_test.cpp $(NH_DIR)/client/nh_source.cpp $(BUILD)/nhs_http.o

navhud_smoke: $(BUILD)/navhud_host
	sh $(NH_DIR)/test/smoke.sh $(BUILD)/navhud_host

# ---------------------------------------------------------------- drive_assist_svc (dich vu rieng: engine toc do + lan; glibc 2.11 m3 toolchain, can dlopen)
DA_DIR     := src/drive_assist_svc
DA_OBJ     := $(BUILD)/da_obj
DA_CPP     := $(addprefix $(DA_DIR)/,main.cpp da_client.cpp da_engine.cpp hudnav_logic.cpp hudnav_switch.cpp splim_engine_logic.cpp) \
              src/usercfg/uc_client.cpp $(NH_DIR)/hud_logic.cpp $(NH_DIR)/client/nh_source.cpp
DA_C       := $(wildcard src/core/*.c) src/usercfg/usercfg_logic.c src/usercfg/usercfg_net.c $(NH_DIR)/nh_http.c
DA_INC     := -Isrc/core -Isrc/usercfg -I$(NH_DIR) -I$(DA_DIR)
DA_HOSTDEF := -DDA_HOST_STUB -DNH_PORT=47694 -DUC_PORT=47695 -DDA_CB_PORT=47696 -DSPLIM_DIR='"/tmp/da_smoke"' -DDA_HUDLOG_DIR='"/tmp/da_smoke"' -DSPLIM_LDS_SOCK='"/tmp/da_smoke/lds.sock"'

drive_assist:
	$(DRUN) $(TC_IMAGE) make -f Makefile _drive_assist symcheck
	@echo "built -> $(BUILD)/drive_assist_svc"

_drive_assist:
	@rm -rf $(DA_OBJ); mkdir -p $(DA_OBJ)
	for f in $(DA_C); do $(CC_ARM) -std=gnu99 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -O2 -DNDEBUG -DSPLIM_SYSCALL_CLOCK $(DA_INC) -c $$f -o $(DA_OBJ)/$$(echo $$f | tr / _).o || exit 1; done
	for f in $(DA_CPP); do $(CXX) -std=c++11 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -O2 -DNDEBUG -D_GLIBCXX_USE_CXX11_ABI=0 -DSPLIM_SYSCALL_CLOCK $(DA_INC) -c $$f -o $(DA_OBJ)/$$(echo $$f | tr / _).o || exit 1; done
	$(CXX) --sysroot=$(SYSROOT) $(DA_OBJ)/*.o -lpthread -ldl -lm -Wl,-s -o $(BUILD)/drive_assist_svc

# Kiem symbol version (chay trong container): khong co GLIBC > 2.4 / GLIBCXX > 3.4.11
symcheck:
	@for f in $(SODIR)/libpatch-blmjcicarplay.so $(BUILD)/navigation_hud_svc $(BUILD)/drive_assist_svc $(BUILD)/btle_svc; do \
	  [ -f $$f ] || continue; \
	  bad=$$($(TC_DIR)/bin/$(TRIPLE)-objdump -T $$f | grep -oE 'GLIBC(XX)?_[0-9.]+' | sort -u | \
	    awk -F_ '{ n=split($$2,a,"."); v=a[1]*10000+a[2]*100+a[3]; if (($$1=="GLIBC" && v>20400) || ($$1=="GLIBCXX" && v>30411)) print }'); \
	  if [ -n "$$bad" ]; then echo "symcheck FAIL $$f: $$bad"; exit 1; else echo "symcheck ok $$f"; fi; \
	done

# host: engine that doc toa do tu SPLIM_DIR/stub_fix.txt thay LDS D-Bus; cong NH/usercfg/cb khac ban that
drive_assist_host: $(BUILD)/drive_assist_host
$(BUILD)/drive_assist_host: $(DA_CPP) $(DA_C) $(wildcard $(DA_DIR)/*.h $(NH_DIR)/*.h src/usercfg/*.h src/core/*.h)
	@mkdir -p $(BUILD)/da_host_obj
	for f in $(DA_C); do cc -std=gnu99 -O2 -Wall -Wextra $(DA_HOSTDEF) $(DA_INC) -c $$f -o $(BUILD)/da_host_obj/$$(echo $$f | tr / _).o || exit 1; done
	c++ -std=c++11 -O2 -Wall -Wextra $(DA_HOSTDEF) $(DA_INC) -o $@ $(DA_CPP) $(BUILD)/da_host_obj/*.o -lpthread -lm

da_smoke: $(BUILD)/drive_assist_host $(BUILD)/navhud_host $(BUILD)/usercfg_host
	sh $(DA_DIR)/test/smoke.sh $(BUILD)/drive_assist_host $(BUILD)/navhud_host $(BUILD)/usercfg_host

# ---------------------------------------------------------------- btle_svc (dich vu rieng: Vietmap BLE -> source `vietmap` cua navigation_hud_svc; glibc 2.11 m3 toolchain)
# Tai dung src/usercfg/uc_client + usercfg_net + nh_http (khong nhan ban). Nhan UDP 47654 tu libbtle_shim.so (trong bds).
BT_DIR     := src/btle_svc
BT_OBJ     := $(BUILD)/bt_obj
BT_CPP     := $(addprefix $(BT_DIR)/,main.cpp bt_client.cpp bt_settings.cpp vmhud_rx.cpp vmhud_logic.cpp vm_logic.cpp) src/usercfg/uc_client.cpp $(NH_DIR)/hud_logic.cpp $(NH_DIR)/client/nh_source.cpp
BT_C       := src/core/hudlog.c src/core/splim_util.c src/core/splim_config.c src/core/lane_index.c src/usercfg/usercfg_logic.c src/usercfg/usercfg_net.c $(NH_DIR)/nh_http.c
BT_INC     := -Isrc/core -Isrc/usercfg -I$(NH_DIR) -I$(BT_DIR)
BT_HOSTDEF := -DBT_HOST_STUB -DNH_PORT=47697 -DUC_PORT=47698 -DBT_CB_PORT=47701 -DBT_UDP_PORT=47702

btle_svc:
	$(DRUN) $(TC_IMAGE) make -f Makefile _btle_svc symcheck
	@echo "built -> $(BUILD)/btle_svc"

_btle_svc:
	@rm -rf $(BT_OBJ); mkdir -p $(BT_OBJ)
	for f in $(BT_C); do $(CC_ARM) -std=gnu99 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -O2 -DNDEBUG -DSPLIM_SYSCALL_CLOCK $(BT_INC) -c $$f -o $(BT_OBJ)/$$(echo $$f | tr / _).o || exit 1; done
	for f in $(BT_CPP); do $(CXX) -std=c++11 -Wall -Wextra --sysroot=$(SYSROOT) $(ARCH) -O2 -DNDEBUG -D_GLIBCXX_USE_CXX11_ABI=0 -DSPLIM_SYSCALL_CLOCK $(BT_INC) -c $$f -o $(BT_OBJ)/$$(echo $$f | tr / _).o || exit 1; done
	$(CXX) --sysroot=$(SYSROOT) $(BT_OBJ)/*.o -lpthread -lm -Wl,-s -o $(BUILD)/btle_svc

# host: cong NH/usercfg/cb/UDP khac ban that (smoke)
btle_svc_host: $(BUILD)/btle_svc_host
$(BUILD)/btle_svc_host: $(BT_CPP) $(BT_C) $(wildcard $(BT_DIR)/*.h $(NH_DIR)/*.h src/usercfg/*.h src/core/*.h)
	@mkdir -p $(BUILD)/bt_host_obj
	for f in $(BT_C); do cc -std=gnu99 -O2 -Wall -Wextra $(BT_HOSTDEF) $(BT_INC) -c $$f -o $(BUILD)/bt_host_obj/$$(echo $$f | tr / _).o || exit 1; done
	c++ -std=c++11 -O2 -Wall -Wextra $(BT_HOSTDEF) $(BT_INC) -o $@ $(BT_CPP) $(BUILD)/bt_host_obj/*.o -lpthread -lm

btle_smoke: $(BUILD)/btle_svc_host $(BUILD)/navhud_host $(BUILD)/usercfg_host
	sh $(BT_DIR)/test/smoke.sh $(BUILD)/btle_svc_host $(BUILD)/navhud_host $(BUILD)/usercfg_host

# ---------------------------------------------------------------- lanetest (musl tĩnh ARMv7)
lanetest: $(BUILD)/lanetest

$(BUILD)/lanetest: tools/lanetest.c src/core/dbus_wire.c src/core/dbus_wire.h src/core/splim_types.h
	@mkdir -p $(BUILD)
	$(DRUN) $(MUSL_IMAGE) sh -c 'cc -O2 -Wall -march=armv7-a -mtune=cortex-a9 -mfpu=neon -static \
	  -Isrc/core -o $(BUILD)/lanetest tools/lanetest.c src/core/dbus_wire.c && strip $(BUILD)/lanetest'
	@file $(BUILD)/lanetest


# ---------------------------------------------------------------- host (native, để test)
host: $(BUILD)/splimd_host

$(BUILD)/splimd_host: tools/splimd_host.c $(wildcard src/core/*.c) $(wildcard src/core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -o $@ tools/splimd_host.c $(wildcard src/core/*.c) -lm -lpthread

# ---------------------------------------------------------------- lane_test (native, regression)
lane_test: $(BUILD)/lane_poly_test $(BUILD)/lane_lookup_test
	$(BUILD)/lane_poly_test
	$(BUILD)/lane_lookup_test

$(BUILD)/lane_poly_test: tools/lane_poly_test.c src/core/lane_index.c src/core/lane_index.h src/core/splim_util.c src/core/splim_util.h
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -o $@ tools/lane_poly_test.c src/core/lane_index.c src/core/splim_util.c -lm

$(BUILD)/lane_lookup_test: tools/lane_lookup_test.c src/core/lane_index.c src/core/lane_index.h src/core/splim_util.c src/core/splim_util.h
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -o $@ tools/lane_lookup_test.c src/core/lane_index.c src/core/splim_util.c -lm

# ---------------------------------------------------------------- match_test (splim_index: open/match/way_forward/way_chain)
match_test: $(BUILD)/splim_match_test
	$(BUILD)/splim_match_test

$(BUILD)/splim_match_test: tools/splim_match_test.c src/core/splim_index.c src/core/splim_index.h src/core/splim_types.h
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -o $@ tools/splim_match_test.c src/core/splim_index.c -lm

# ---------------------------------------------------------------- core_test (nmea, lds_gps, dbus_wire, config, util, vbs_bcm, lane_log, autostreet)
CORE_TEST_SRCS := $(addprefix src/core/,nmea.c lds_gps.c dbus_wire.c splim_config.c splim_util.c vbs_bcm.c lane_log.c autostreet.c gps_filter.c lane_loss.c hudlog.c)

hudlog_test: tools/hudlog_test.c src/core/hudlog.c src/core/hudlog.h src/core/log_time.h
	mkdir -p $(BUILD)
	cc -std=gnu99 -O0 -g -fsanitize=address,undefined -Wall -Wextra -Isrc/core -o $(BUILD)/hudlog_test tools/hudlog_test.c src/core/hudlog.c -lpthread
	$(BUILD)/hudlog_test

core_test: $(BUILD)/core_test $(BUILD)/crash_log_test
	$(BUILD)/core_test
	$(BUILD)/crash_log_test

$(BUILD)/crash_log_test: tools/crash_log_test.c src/core/crash_log.h
	@mkdir -p $(BUILD)
	cc -std=gnu99 -D_GNU_SOURCE -O0 -g -Wall -Wextra -Isrc/core -o $@ tools/crash_log_test.c -lpthread

$(BUILD)/core_test: tools/core_test.c $(CORE_TEST_SRCS) $(wildcard src/core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -o $@ tools/core_test.c $(CORE_TEST_SRCS) -lm -lpthread

# ---------------------------------------------------------------- hud_logic_test / splim_logic_test (logic thuần C++)
# Nguồn C biên dịch thành object C riêng rồi link bằng c++.
HOSTOBJ := $(BUILD)/hostobj
CXX_HOST := c++ -std=c++11 -O2 -Wall -Wextra

$(HOSTOBJ)/%.o: src/core/%.c $(wildcard src/core/*.h)
	@mkdir -p $(HOSTOBJ)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -c $< -o $@

# hud_logic_test: logic day HUD cua navigation_hud_svc
hud_logic_test: $(BUILD)/hud_logic_test
	$(BUILD)/hud_logic_test

$(BUILD)/hud_logic_test: $(NH_DIR)/test/hud_logic_test.cpp $(NH_DIR)/hud_logic.cpp $(NH_DIR)/hud_logic.h \
    $(HOSTOBJ)/lane_index.o $(HOSTOBJ)/splim_util.o $(wildcard src/core/*.h)
	@mkdir -p $(BUILD)
	$(CXX_HOST) -Isrc/core -I$(NH_DIR) -o $@ $(NH_DIR)/test/hud_logic_test.cpp $(NH_DIR)/hud_logic.cpp $(HOSTOBJ)/lane_index.o $(HOSTOBJ)/splim_util.o -lm

# vm_logic_test: Vietmap BLE -> NaviSnapshot (src/btle_svc/vm_logic)
vm_logic_test: $(BUILD)/vm_logic_test
	$(BUILD)/vm_logic_test

$(BUILD)/vm_logic_test: src/btle_svc/test/vm_logic_test.cpp src/btle_svc/vm_logic.cpp src/btle_svc/vm_logic.h $(NH_DIR)/hud_logic.cpp \
    $(HOSTOBJ)/lane_index.o $(HOSTOBJ)/splim_util.o $(wildcard src/btle_svc/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	$(CXX_HOST) -Isrc/core -Isrc/btle_svc -I$(NH_DIR) -o $@ src/btle_svc/test/vm_logic_test.cpp src/btle_svc/vm_logic.cpp $(NH_DIR)/hud_logic.cpp $(HOSTOBJ)/lane_index.o $(HOSTOBJ)/splim_util.o -lm

# vmhud_logic_test: parser datagram VMHUD1 (src/btle_svc/vmhud_logic)
vmhud_logic_test: $(BUILD)/vmhud_logic_test
	$(BUILD)/vmhud_logic_test

$(BUILD)/vmhud_logic_test: src/btle_svc/test/vmhud_logic_test.cpp src/btle_svc/vmhud_logic.cpp $(wildcard src/btle_svc/*.h)
	@mkdir -p $(BUILD)
	$(CXX_HOST) -Isrc/btle_svc -o $@ src/btle_svc/test/vmhud_logic_test.cpp src/btle_svc/vmhud_logic.cpp

# cp_logic_test: map don vi khoang cach CarPlay (src/cphud/hud/cp_logic, o lai trong .so)
cp_logic_test: $(BUILD)/cp_logic_test
	$(BUILD)/cp_logic_test

$(BUILD)/cp_logic_test: tools/cp_logic_test.cpp src/cphud/hud/cp_logic.cpp src/cphud/hud/cp_logic.h
	@mkdir -p $(BUILD)
	$(CXX_HOST) -Isrc/cphud -o $@ tools/cp_logic_test.cpp src/cphud/hud/cp_logic.cpp

# cp_health_test: GET /health of the .so (src/cphud/hud/cp_health_logic: format + routing)
cp_health_test: $(BUILD)/cp_health_test
	$(BUILD)/cp_health_test

$(BUILD)/cp_health_test: tools/cp_health_test.cpp src/cphud/hud/cp_health_logic.cpp src/cphud/hud/cp_health_logic.h
	@mkdir -p $(BUILD)
	$(CXX_HOST) -Isrc/cphud/hud -o $@ tools/cp_health_test.cpp src/cphud/hud/cp_health_logic.cpp

splim_logic_test: $(BUILD)/splim_logic_test
	$(BUILD)/splim_logic_test

$(BUILD)/splim_logic_test: tools/splim_logic_test.cpp $(wildcard $(DA_DIR)/*.h) \
    $(DA_DIR)/splim_engine_logic.cpp $(DA_DIR)/hudnav_logic.cpp \
    $(HOSTOBJ)/autostreet.o $(HOSTOBJ)/splim_config.o $(wildcard src/cphud/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	$(CXX_HOST) -Isrc/core -I$(DA_DIR) -o $@ tools/splim_logic_test.cpp \
	  $(DA_DIR)/splim_engine_logic.cpp $(DA_DIR)/hudnav_logic.cpp \
	  $(HOSTOBJ)/autostreet.o $(HOSTOBJ)/splim_config.o -lm

# ---------------------------------------------------------------- health_svc (backend of the System Health app; musl static ARMv7, source src/health_svc/)
HEALTH_SRCS := src/core/hudlog.c src/health_svc/main.c src/health_svc/health_logic.c src/usercfg/usercfg_net.c src/usercfg/usercfg_logic.c src/core/splim_config.c src/core/splim_util.c
.PHONY: favorite_mmui _favorite_mmui
favorite_mmui:
	$(DRUN) $(TC_IMAGE) make -f Makefile _favorite_mmui

_favorite_mmui: $(BUILD)/libsyshealth_favorite.so
$(BUILD)/libsyshealth_favorite.so: src/health_svc/favorite_mmui.c src/health_svc/favorite_signal.h
	@mkdir -p $(@D)
	$(CC_ARM) $(CFLAGS_SO) -shared -Wl,--no-undefined,-s -o $@ $< -ldl -lrt
health_svc: $(BUILD)/health_svc

$(BUILD)/health_svc: $(HEALTH_SRCS) $(wildcard src/health_svc/*.h src/usercfg/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	$(DRUN) $(MUSL_IMAGE) sh -c 'cc -std=gnu99 -O2 -Wall -Wextra -march=armv7-a -mtune=cortex-a9 -mfpu=neon -static \
	  -Isrc/core -Isrc/usercfg -Isrc/health_svc -o $(BUILD)/health_svc $(HEALTH_SRCS) -lpthread && strip $(BUILD)/health_svc'
	@file $(BUILD)/health_svc
	@file $(BUILD)/health_svc | grep -q -E 'statically linked|static-pie' || { echo "health_svc is not static"; exit 1; }

health_svc_host: $(BUILD)/health_host
$(BUILD)/health_host: $(HEALTH_SRCS) $(wildcard src/health_svc/*.h src/usercfg/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O2 -Wall -Wextra -Isrc/core -Isrc/usercfg -Isrc/health_svc -o $@ $(HEALTH_SRCS) -lpthread

health_logic_test: $(BUILD)/health_logic_test
	$(BUILD)/health_logic_test
$(BUILD)/health_logic_test: src/health_svc/test/health_logic_test.c src/health_svc/health_logic.c $(wildcard src/health_svc/*.h src/core/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Isrc/core -Isrc/health_svc -o $@ src/health_svc/test/health_logic_test.c src/health_svc/health_logic.c

health_smoke: $(BUILD)/health_host $(BUILD)/usercfg_host $(BUILD)/navhud_host
	HS_DUMP=$(BUILD)/hs_services.json sh src/health_svc/test/smoke.sh $(BUILD)/health_host $(BUILD)/usercfg_host $(BUILD)/navhud_host
	HS_SERVICES=$(BUILD)/hs_services.json node tests/syshealth_ui_test.js

# ---------------------------------------------------------------- installer_ui (loopback bridge for the full-screen USB installer page; musl static ARMv7, source src/installer_ui/)
installer_ui: $(BUILD)/installer_ui

$(BUILD)/installer_ui: src/installer_ui/main.c
	@mkdir -p $(BUILD)
	$(DRUN) $(MUSL_IMAGE) sh -c 'cc -std=gnu99 -O2 -Wall -Wextra -march=armv7-a -mtune=cortex-a9 -mfpu=neon -static \
	  -o $(BUILD)/installer_ui src/installer_ui/main.c && strip $(BUILD)/installer_ui'
	@file $(BUILD)/installer_ui
	@file $(BUILD)/installer_ui | grep -q -E 'statically linked|static-pie' || { echo "installer_ui is not static"; exit 1; }

installer_ui_host: $(BUILD)/installer_ui_host
$(BUILD)/installer_ui_host: src/installer_ui/main.c
	@mkdir -p $(BUILD)
	cc -std=gnu99 -O1 -g -Wall -Wextra -o $@ src/installer_ui/main.c

installer_ui_test: $(BUILD)/installer_ui_host
	sh src/installer_ui/test/smoke.sh $(BUILD)/installer_ui_host
	node tests/installer_ui_layout_test.js
	node tests/installer_ui_buttons_test.js
	node tests/installer_ui_flow_test.js
	cc -std=gnu99 -Wall -Wextra -o $(BUILD)/evdev_test src/installer_ui/test/evdev_test.c && $(BUILD)/evdev_test

# ---------------------------------------------------------------- System Health GUI + apps-menu patcher tests
apps_test:
	sh tests/test_apps_menu.sh

# ---------------------------------------------------------------- script_test (build_index, settings-row, installer sandbox)
script_test:
	sh tests/run_all.sh

# ---------------------------------------------------------------- test: gom toan bo test host
test: apps_test installer_ui_test hudlog_test core_test lane_test match_test hud_logic_test vm_logic_test vmhud_logic_test cp_logic_test cp_health_test splim_logic_test btle_smoke usercfg_test usercfg_smoke navhud_test nh_source_test navhud_smoke da_smoke health_logic_test health_smoke script_test host
	$(BUILD)/splimd_host --marks-selftest
	sh tools/lane_regression.sh
	@$(MAKE) --no-print-directory btle_test

# ---------------------------------------------------------------- payload cho bộ cài USB
# Chép sản phẩm build vào installer/packages/nav/app/ (payload gói nav) và installer/ui/ (trang toàn màn hình, thuộc framework)
# rồi tạo lại checksums.txt (md5 size tên) cho các file CÓ MẶT. Index (vn_speed_waze.idx) do scripts/build_index.py sinh
# (cả tốc độ + làn), đặt thủ công vào installer/packages/nav/app/data/.
CKSUM_FILES := bin/libpatch-blmjcicarplay.so bin/libbtle_shim.so bin/usercfg bin/navigation_hud_svc bin/drive_assist_svc bin/btle_svc bin/health_svc bin/libsyshealth_favorite.so scripts/settings-row.sh scripts/apps-menu.sh syshealth/syshealth.tar data/vn_speed_waze.idx data/vn_lanes_waze.idx data/vn_speed_hkt.idx data/vn_lanes_hkt.idx
# Trang UI (installer/ui/, framework): checksum riêng installer/ui/checksums.txt.
UI_FILES := installer_ui ui_index.html ui.css ui.js
# Module framework installer/lib/*.sh nằm trên USB cạnh run.sh; checksum riêng installer/lib/checksums.txt.
LIB_FILES := $(notdir $(wildcard installer/lib/*.sh))
# Module riêng của gói nav (installer/packages/nav/lib/*.sh): checksum riêng nav/lib/checksums.txt, xác minh khi mở gói.
NAVLIB_FILES := $(notdir $(wildcard $(NAV)/lib/*.sh))

.PHONY: radio_hook
radio_hook:
	DOCKER="$(DOCKER)" TC_IMAGE="$(TC_IMAGE)" sh tools/radio_patch/build_hook.sh

# Kiểm bản vá RAM (Unicorn) + hook trong chroot firmware thật. Cần clang ARM, python unicorn, image cmu_emu_armv7.
# make radio_verify RADIO_ROOTFS=/duong/dan/tuyet/doi/rootfs
.PHONY: radio_verify
radio_verify: radio_hook
	@[ -n "$(RADIO_ROOTFS)" ] || { echo "usage: make radio_verify RADIO_ROOTFS=/abs/path/to/extracted/rootfs" >&2; exit 2; }
	sh tools/radio_patch/verify_patch.sh "$(RADIO_ROOTFS)"
	TC_IMAGE="$(TC_IMAGE)" sh tools/radio_patch/verify_hook.sh "$(RADIO_ROOTFS)"

CP_TIME_APP := installer/packages/cptime/app
.PHONY: cptime _cptime_frame
cptime: $(BUILD)/cptime-observer
	$(DRUN) $(TC_IMAGE) make -f Makefile _cptime_frame
	@mkdir -p $(CP_TIME_APP)/bin $(CP_TIME_APP)/lib
	cp $(BUILD)/cptime-observer $(CP_TIME_APP)/bin/
	cp $(BUILD)/libcptime-frame.so $(CP_TIME_APP)/lib/

$(BUILD)/cptime-observer: src/cptime/boot_timing.c
	@mkdir -p $(@D)
	$(DRUN) $(MUSL_IMAGE) sh -c 'cc -std=c99 -O2 -Wall -Wextra -Werror -march=armv7-a -mtune=cortex-a9 -mfpu=neon -static -s -o $@ $<'

_cptime_frame: $(BUILD)/libcptime-frame.so
$(BUILD)/libcptime-frame.so: src/cptime/first_frame.c
	@mkdir -p $(@D)
	$(CC_ARM) $(CFLAGS_SO) -shared -Wl,--no-undefined,-s -o $@ $< -ldl

payload: so btle_shim usercfg navhud drive_assist btle_svc health_svc favorite_mmui installer_ui radio_hook cptime
	@mkdir -p $(APP)/bin $(APP)/scripts $(APP)/data $(APP)/syshealth $(UIP)
	cp $(SODIR)/libpatch-blmjcicarplay.so $(APP)/bin/libpatch-blmjcicarplay.so
	cp $(BTLE_OBJ)/libbtle_shim.so $(APP)/bin/libbtle_shim.so
	cp $(BUILD)/usercfg $(APP)/bin/usercfg
	cp $(BUILD)/navigation_hud_svc $(APP)/bin/navigation_hud_svc
	cp $(BUILD)/drive_assist_svc $(APP)/bin/drive_assist_svc
	cp $(BUILD)/btle_svc $(APP)/bin/btle_svc
	cp $(BUILD)/health_svc $(APP)/bin/health_svc
	cp $(BUILD)/libsyshealth_favorite.so $(APP)/bin/libsyshealth_favorite.so
	chmod 755 $(APP)/bin/*
	cp $(BUILD)/installer_ui $(UIP)/installer_ui
	chmod 755 $(UIP)/installer_ui
	cp src/installer_ui/www/index.html $(UIP)/ui_index.html
	cp src/installer_ui/www/ui.css src/installer_ui/www/ui.js $(UIP)/
	cp scripts/apps-menu.sh $(APP)/scripts/apps-menu.sh
	cp scripts/settings-row.sh $(APP)/scripts/settings-row.sh
	chmod 755 $(APP)/scripts/*.sh
	@# System Health GUI ships ONLY as one archive (no loose files): one copy+extract on the car instead of ~250 slow per-file copies
	rm -rf $(APP)/syshealth && mkdir -p $(APP)/syshealth
	cd src/apps/syshealth && { COPYFILE_DISABLE=1 tar --format ustar --uid 0 --gid 0 -cf $(abspath $(APP))/syshealth/syshealth.tar syshealth.js syshealth.css syshealth.html img/sign_*.png 2>/dev/null || COPYFILE_DISABLE=1 tar --format=ustar --owner=0 --group=0 -cf $(abspath $(APP))/syshealth/syshealth.tar syshealth.js syshealth.css syshealth.html img/sign_*.png; }
	@$(MAKE) --no-print-directory checksums
	@cat $(APP)/checksums.txt

# Chỉ tạo lại checksums (nav/app, ui, lib, nav/lib, từng package) từ file hiện có, không build.
checksums:
	@md5() { if command -v md5sum >/dev/null 2>&1; then md5sum "$$1" | cut -d' ' -f1; else md5 -q "$$1"; fi; }; \
	 sums() { d=$$1; shift; K=$$d/checksums.txt; : > $$K; for f in "$$@"; do [ -f "$$d/$$f" ] || continue; echo "$$(md5 "$$d/$$f") $$(wc -c < "$$d/$$f" | tr -d ' ') $$f" >> $$K; done; }; \
	 sums $(APP) $(CKSUM_FILES); \
	 sums installer/packages/radio/app lib/libno_radio_autoplay.so; \
	 sums $(CP_TIME_APP) bin/cptime-observer lib/libcptime-frame.so; \
	 sums $(UIP) $(UI_FILES); \
	 sums installer/lib $(LIB_FILES); \
	 sums $(NAV)/lib $(NAVLIB_FILES); \
	 CK=$(APP)/checksums.txt; \
	 V=$$(awk '$$3=="bin/libpatch-blmjcicarplay.so" {print "build " substr($$1,1,8); exit}' $$CK); \
	 if [ -n "$$V" ] && [ -f $(NAV)/package.conf ]; then \
	   sed "s/^version=.*/version=$$V/" $(NAV)/package.conf > $(NAV)/package.conf.tmp && mv $(NAV)/package.conf.tmp $(NAV)/package.conf; \
	 fi; \
	 for d in installer/packages/*/; do \
	   d=$${d%/}; PK=$$d/checksums.txt; : > $$PK; \
	   for f in $$(cd $$d && find . -maxdepth 1 -type f ! -name checksums.txt | sed 's#^\./##' | sort); do \
	     echo "$$(md5 "$$d/$$f") $$(wc -c < "$$d/$$f" | tr -d ' ') $$f" >> $$PK; \
	   done; \
	 done


# ---------------------------------------------------------------- btle_shim (LD_PRELOAD vào bds)
# C99 thuần + pthread/dl, không -lrt (đồng hồ bằng syscall). Nguồn: src/btle_shim/.
BTLE_OBJ  := $(BUILD)/so_btle
BTLE_SRCS := src/core/hudlog.c src/btle_shim/shim.c src/btle_shim/btle_core.c src/btle_shim/le_gatt.c src/btle_shim/vmhud_proto.c src/btle_shim/aes128.c
CFLAGS_BTLE := -std=gnu99 -Wall -Wextra -Isrc/core -Isrc/btle_shim --sysroot=$(SYSROOT) $(ARCH) -fPIC -fvisibility=hidden -O2 -DNDEBUG
LDFLAGS_BTLE := --sysroot=$(SYSROOT) -shared -Wl,--no-undefined -lpthread -ldl -Wl,-s -Wl,-soname,libbtle_shim.so

btle_shim:
	$(DRUN) $(TC_IMAGE) make -f Makefile _btle_shim
	@echo "built -> $(BTLE_OBJ)/libbtle_shim.so"

_btle_shim:
	@mkdir -p $(BTLE_OBJ)
	$(CC_ARM) $(CFLAGS_BTLE) $(BTLE_SRCS) $(LDFLAGS_BTLE) -o $(BTLE_OBJ)/libbtle_shim.so

# Test host (native): ASan + UBSan, fuzz với seed cố định.

btle_test: $(BUILD)/btle_test
	$(BUILD)/btle_test

$(BUILD)/btle_test: src/btle_shim/btle_test.c src/btle_shim/btle_core.c src/btle_shim/le_gatt.c src/btle_shim/vmhud_proto.c src/btle_shim/aes128.c $(wildcard src/btle_shim/*.h)
	@mkdir -p $(BUILD)
	cc -std=gnu99 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -Isrc/btle_shim -Isrc/core -o $@ \
	  src/btle_shim/btle_test.c src/btle_shim/btle_core.c src/btle_shim/le_gatt.c src/btle_shim/vmhud_proto.c src/btle_shim/aes128.c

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
