# ChargeSentry build
#
#   make                         host build (Linux/macOS) - dev + tests
#   make test                    unit tests
#   make acceptance              multi-process acceptance tests with simulators
#   make TARGET=qnx-x86_64       QNX SDP 8.0 VirtualBox target  (source qnxsdp-env.sh first)
#   make TARGET=qnx-aarch64le    QNX SDP 8.0 Raspberry Pi 4B target
#
# On Windows without a Unix shell use build_qnx.bat instead.

TARGET ?= host
BUILD  := build/$(TARGET)

ifeq ($(TARGET),qnx-x86_64)
  CXX      := q++
  CXXARCH  := -Vgcc_ntox86_64 -D_QNX_SOURCE
  LDLIBS   := -lsocket -lm
else ifeq ($(TARGET),qnx-aarch64le)
  CXX      := q++
  CXXARCH  := -Vgcc_ntoaarch64le -D_QNX_SOURCE
  LDLIBS   := -lsocket -lm
else
  CXX      ?= g++
  CXXARCH  :=
  LDLIBS   := -pthread -lm
endif

# No -static: QNX SDP 8.0 known issue 2937343 (C++ cannot link -static).
CXXFLAGS ?= -O2 -g
CXXFLAGS += $(CXXARCH) -std=c++17 -Wall -Wextra -Wno-missing-field-initializers \
            -Iinclude -Ifirmware/uno_watchdog
LDFLAGS  += $(CXXARCH)

COMMON := src/common/bay_logic.cpp src/common/ipc.cpp src/common/serial_link.cpp src/common/event_log.cpp
COMMON_OBJ := $(COMMON:%.cpp=$(BUILD)/%.o)

BINS := cs_isolator cs_bay1_net cs_bay2_sim cs_ctl cs_supervisor cs_uno_sim \
        cs_fake_esp32 cs_cpuload cs_report chargesentry
TESTS := test_bay_logic test_uno_core test_frames

SCRIPTS := $(wildcard scripts/*.sh)

all: $(addprefix $(BUILD)/,$(BINS)) $(SCRIPTS:scripts/%=$(BUILD)/%)
tests: $(addprefix $(BUILD)/,$(TESTS))

$(BUILD)/%.sh: scripts/%.sh
	@mkdir -p $(BUILD)
	cp $< $@ && chmod +x $@

$(BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/cs_isolator:   $(BUILD)/src/isolator/main.o   $(COMMON_OBJ)
$(BUILD)/cs_bay1_net:   $(BUILD)/src/bay1_net/main.o   $(COMMON_OBJ)
$(BUILD)/cs_bay2_sim:   $(BUILD)/src/bay2_sim/main.o   $(COMMON_OBJ)
$(BUILD)/cs_ctl:        $(BUILD)/src/ctl/main.o        $(COMMON_OBJ)
$(BUILD)/cs_supervisor: $(BUILD)/src/supervisor/main.o $(COMMON_OBJ)
$(BUILD)/cs_uno_sim:    $(BUILD)/src/uno_sim/main.o    $(COMMON_OBJ)
$(BUILD)/cs_fake_esp32: $(BUILD)/src/tools/fake_esp32.o
$(BUILD)/cs_cpuload:    $(BUILD)/src/tools/cpuload.o
$(BUILD)/cs_report:     $(BUILD)/src/tools/report.o
$(BUILD)/chargesentry:  $(BUILD)/starter/chargesentry_starter.o
$(BUILD)/test_bay_logic: $(BUILD)/tests/test_bay_logic.o $(BUILD)/src/common/bay_logic.o
$(BUILD)/test_uno_core:  $(BUILD)/tests/test_uno_core.o
$(BUILD)/test_frames:    $(BUILD)/tests/test_frames.o

$(addprefix $(BUILD)/,$(BINS) $(TESTS)):
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

test: tests
	@for t in $(TESTS); do echo "== $$t"; ./$(BUILD)/$$t || exit 1; done

acceptance: all
	./tests/acceptance_test.sh $(BUILD)

clean:
	rm -rf build

.PHONY: all tests test acceptance clean
