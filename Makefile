# posture-coach build (Linux / Raspberry Pi OS).
#
#   make                 build build/supervisor, build/hub, build/cam_proc and build/imu_proc
#   make test            build and run host unit tests
#   make asan            rebuild everything with ASan+UBSan and run the tests
#   make memcheck        run the unit tests under valgrind
#   make memcheck-cam    run cam_proc under valgrind for MEMCHECK_SECS (Pi, live camera;
#                        start build/hub first or its events only go to stderr)
#   make camdebug        build build/cam_debug, the live marker debug viewer (Pi desktop, SDL2)
#   make replay          build build/filter_replay and build/fusion_replay (posture workbench; also on WSL)
#   make boundarycheck   grep src/ for network, model and image-writing APIs
#   make jitterbench     mechanism C experiment on the Pi (service stopped; BENCH_SECS=60 for a quick check)
#   make killtrials      mechanism E kill trials on the Pi (service running; KILL_TRIALS=1 for a quick check)
#   make overnight       unattended kill trials + jitter benchmark + resources (Pi, ~6 h)
#   make soak            48-hour soak on live sensors, detached (Pi; tools/soak.sh)
#   make soakcheck       20-minute rehearsal of the soak, foreground (Pi; not soak evidence)
#   make deploy PI=pi@<host>
#   sudo make install    copy built binaries to $(LIBDIR) and install the systemd unit (Pi)
#   sudo make uninstall  stop/disable the service, remove unit and binaries (keeps logs)

CC       ?= cc
CSTD     := -std=c17
WARN     := -Wall -Wextra -Werror -Wvla
CPPFLAGS := -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -Isrc/common -Isrc/cam_proc -Isrc/imu_proc \
            -Isrc/hub -Isrc/supervisor
CFLAGS   ?= -O2 -g
SAN      := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all

BUILD    ?= build
MEMCHECK_SECS ?= 60
VALGRIND := valgrind --leak-check=full --show-leak-kinds=definite,indirect --track-fds=yes --error-exitcode=1

COMMON_SRC := src/common/applog.c
IPC_SRC    := src/common/msg.c src/common/ipc_client.c
HB_SRC     := src/common/heartbeat.c
CAM_SRC    := src/cam_proc/main.c src/cam_proc/v4l2_cap.c src/cam_proc/frame_stats.c \
              src/cam_proc/markers.c src/cam_proc/posture_detect.c
IMU_SRC    := src/imu_proc/main.c src/imu_proc/mpu6050.c src/imu_proc/sampler.c \
              src/imu_proc/rt_stats.c src/imu_proc/imu_filter.c src/common/posture_params.c
REPLAY_SRC := tools/filter_replay.c src/imu_proc/imu_replay.c src/imu_proc/imu_filter.c \
              src/imu_proc/mpu6050.c src/common/posture_params.c
HUB_SRC    := src/hub/main.c src/hub/hub_state.c src/hub/hub_checks.c src/common/posture_params.c \
              src/hub/fusion.c src/hub/cam_gate.c src/hub/hub_trace.c src/common/msg.c
FUSION_REPLAY_SRC := tools/fusion_replay.c src/hub/fusion.c src/common/posture_params.c \
              src/hub/hub_state.c src/hub/cam_gate.c
SUP_SRC    := src/supervisor/main.c src/supervisor/sup_policy.c
TESTS      := $(BUILD)/test_applog $(BUILD)/test_frame_stats $(BUILD)/test_posture_detect \
              $(BUILD)/test_mpu6050 $(BUILD)/test_msg $(BUILD)/test_hub_state $(BUILD)/test_ipc \
              $(BUILD)/test_sup_policy $(BUILD)/test_heartbeat \
              $(BUILD)/test_purple_pair $(BUILD)/test_posture_selftest \
              $(BUILD)/test_imu_ring $(BUILD)/test_rt_stats $(BUILD)/test_hub_checks \
              $(BUILD)/test_imu_replay $(BUILD)/test_posture_params $(BUILD)/test_imu_filter \
              $(BUILD)/test_fusion $(BUILD)/test_cam_gate $(BUILD)/test_hub_trace

LIBDIR       ?= /usr/local/lib/posture-coach
UNIT_DIR     ?= /etc/systemd/system
CONF_DIR     ?= /etc/posture
UNIT         := posture-supervisor.service
SERVICE_USER ?= $(SUDO_USER)
BINS         := supervisor hub imu_proc cam_proc

obj = $(patsubst %.c,$(BUILD)/%.o,$(1))

.PHONY: all test test-signed-lean asan memcheck memcheck-cam camdebug boundarycheck deploy soak soakcheck jitterbench clean \
        install uninstall killtrials overnight replay

all: $(BUILD)/supervisor $(BUILD)/hub $(BUILD)/cam_proc $(BUILD)/imu_proc $(BUILD)/filter_replay \
     $(BUILD)/fusion_replay

# Posture workbench (also builds on WSL; no hardware):
#   build/filter_replay [--config C.conf] REC.csv [OUT.csv]
#                                           runs imu_filter.c over an imu_proc --record recording
#   build/fusion_replay --config C.conf [--set name=value] [--calib-label "GOOD upright"] FILTERED.csv [OUT.csv]
#                                           runs fusion.c over filter_replay's output at 1 Hz
replay: $(BUILD)/filter_replay $(BUILD)/fusion_replay

$(BUILD)/filter_replay: $(call obj,$(REPLAY_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/fusion_replay: $(call obj,$(FUSION_REPLAY_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/test_posture_params: $(call obj,tests/test_posture_params.c src/common/posture_params.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/test_imu_filter: $(call obj,tests/test_imu_filter.c src/imu_proc/imu_filter.c src/imu_proc/imu_replay.c \
                         src/imu_proc/mpu6050.c src/common/posture_params.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/test_fusion: $(call obj,tests/test_fusion.c src/hub/fusion.c src/hub/hub_state.c \
                     src/common/posture_params.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/test_cam_gate: $(call obj,tests/test_cam_gate.c src/hub/cam_gate.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/test_hub_trace: $(call obj,tests/test_hub_trace.c src/hub/hub_trace.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/test_imu_replay: $(call obj,tests/test_imu_replay.c src/imu_proc/imu_replay.c src/imu_proc/mpu6050.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CSTD) $(WARN) $(CPPFLAGS) $(CFLAGS) $(EXTRA_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/supervisor: $(call obj,$(SUP_SRC) $(IPC_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/test_sup_policy: $(call obj,tests/test_sup_policy.c src/supervisor/sup_policy.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/test_heartbeat: $(call obj,tests/test_heartbeat.c $(HB_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/hub: $(call obj,$(HUB_SRC) $(COMMON_SRC) $(HB_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/cam_proc: $(call obj,$(CAM_SRC) $(IPC_SRC) $(HB_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/imu_proc: $(call obj,$(IMU_SRC) $(IPC_SRC) $(HB_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -pthread -lm -o $@

$(BUILD)/test_imu_ring: $(call obj,tests/test_imu_ring.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -pthread -o $@

$(BUILD)/test_rt_stats: $(call obj,tests/test_rt_stats.c src/imu_proc/rt_stats.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/test_msg: $(call obj,tests/test_msg.c src/common/msg.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

$(BUILD)/test_hub_checks: $(call obj,tests/test_hub_checks.c src/hub/hub_checks.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/test_hub_state: $(call obj,tests/test_hub_state.c src/hub/hub_state.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/test_ipc: $(call obj,tests/test_ipc.c $(IPC_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

# Live on-screen marker debug viewer (Pi desktop + libsdl2-dev). Not part of
# `all`, `test` or `asan`. tools/cam_debug.c #includes posture_detect.c.
camdebug:
	@pkg-config --exists sdl2 || { echo "camdebug: SDL2 not found; run: sudo apt install -y pkg-config libsdl2-dev"; exit 1; }
	$(MAKE) $(BUILD)/cam_debug

$(BUILD)/tools/cam_debug.o: CPPFLAGS += $(shell pkg-config --cflags sdl2 2>/dev/null)
$(BUILD)/cam_debug: $(call obj,tools/cam_debug.c src/cam_proc/v4l2_cap.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) $(shell pkg-config --libs sdl2 2>/dev/null) -lm -o $@

$(BUILD)/test_mpu6050: $(call obj,tests/test_mpu6050.c src/imu_proc/mpu6050.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/test_applog: $(call obj,tests/test_applog.c $(COMMON_SRC))
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/test_frame_stats: $(call obj,tests/test_frame_stats.c src/cam_proc/frame_stats.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -o $@

$(BUILD)/test_posture_detect: $(call obj,tests/test_posture_detect.c src/cam_proc/markers.c src/cam_proc/posture_detect.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

test: $(TESTS)
	@set -e; for t in $(TESTS); do echo "== $$t"; ./$$t; done
	@echo "== tools/jitter_stats.py --self-test"; python3 tools/jitter_stats.py --self-test
	@echo "== tools/kill_analyze.py --self-test"; python3 tools/kill_analyze.py --self-test
	@echo "== tools/resmon.py --self-test"; python3 tools/resmon.py --self-test
	@echo "== tools/posture_eval.py --self-test"; python3 tools/posture_eval.py --self-test
	@echo "== tools/imu_segments.py --self-test"; python3 tools/imu_segments.py --self-test
	@echo "== tools/posture_watch.py --self-test"; python3 tools/posture_watch.py --self-test
	@echo "== tools/posture_cue.py --self-test"; python3 tools/posture_cue.py --self-test
	@echo "== tools/soak_report.py --self-test"; python3 tools/soak_report.py --self-test
	@echo "== tools/alert_latency.py --self-test"; python3 tools/alert_latency.py --self-test

# Specification tests for the purple-only (two purple tags, connected clusters)
# detector, written before the implementation (tests/test_purple_pair.c).
$(BUILD)/test_purple_pair: $(call obj,tests/test_purple_pair.c src/cam_proc/posture_detect.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

# Specification tests for the proposed signed lean measure (lean_deg), written
# before the implementation, so expected to FAIL until it exists; kept out of
# `test` so the normal checks stay green. Once they pass, add
# $(BUILD)/test_signed_lean to TESTS and remove this comment and target.
$(BUILD)/test_signed_lean: $(call obj,tests/test_signed_lean.c src/cam_proc/posture_detect.c)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $^ $(LDFLAGS) -lm -o $@

test-signed-lean: $(BUILD)/test_signed_lean
	./$(BUILD)/test_signed_lean

# The detector's own built-in self-test (the -DPOSTURE_TEST block at the end of
# src/cam_proc/posture_detect.c), built from that one file.
$(BUILD)/test_posture_selftest: src/cam_proc/posture_detect.c src/cam_proc/posture_detect.h
	@mkdir -p $(dir $@)
	$(CC) $(CSTD) $(WARN) $(CPPFLAGS) -DPOSTURE_TEST $(CFLAGS) $(EXTRA_CFLAGS) $< $(LDFLAGS) -lm -o $@

asan:
	$(MAKE) BUILD=build-asan EXTRA_CFLAGS="$(SAN)" all test

memcheck: $(TESTS)
	@set -e; for t in $(TESTS); do echo "== valgrind $$t"; $(VALGRIND) ./$$t; done

# Live run: needs the webcam. SIGINT after MEMCHECK_SECS triggers clean shutdown.
memcheck-cam: $(BUILD)/cam_proc
	timeout --preserve-status -s INT $(MEMCHECK_SECS) $(VALGRIND) ./$(BUILD)/cam_proc

# Repository safeguard only; it does not replace manual review.
BOUNDARY_PATTERN := AF_INET|getaddrinfo|gethostbyname|curl|https?://|mediapipe|movenet|tflite|tensorflow|onnx|cv::dnn|imwrite|stbi_write|\.(jpe?g|png|ppm|pgm|bmp|yuv)\b
boundarycheck:
	@if grep -rnEi '$(BOUNDARY_PATTERN)' src/; then \
		echo "boundarycheck: FAILED (matches above)"; exit 1; \
	else \
		echo "boundarycheck: OK (no matches in src/)"; \
	fi

deploy:
ifndef PI
	$(error usage: make deploy PI=pi@<host>)
endif
	rsync -az --delete --exclude .git --exclude 'build*' --exclude 'posture.log*' --exclude 'imu.log*' ./ $(PI):posture-coach/

# Installs what `make` already built; it never builds as root (that would
# leave root-owned files in build/). The service runs as SERVICE_USER: the
# user who ran sudo, unless set explicitly.
install:
	@test "$$(id -u)" -eq 0 || { echo "install: run as root: sudo make install"; exit 1; }
	@test -n "$(SERVICE_USER)" && test "$(SERVICE_USER)" != root || \
		{ echo "install: set SERVICE_USER=<pi user> (not root)"; exit 1; }
	@for b in $(BINS); do test -x $(BUILD)/$$b || \
		{ echo "install: $(BUILD)/$$b missing; run make (not as root) first"; exit 1; }; done
	install -d -m 755 $(LIBDIR)
	install -m 755 $(addprefix $(BUILD)/,$(BINS)) $(LIBDIR)/
	sed -e 's|@USER@|$(SERVICE_USER)|g' -e 's|@LIBDIR@|$(LIBDIR)|g' \
		deploy/$(UNIT).in > $(UNIT_DIR)/$(UNIT)
	chmod 644 $(UNIT_DIR)/$(UNIT)
	install -d -m 755 $(CONF_DIR)
	@if [ -e $(CONF_DIR)/posture.conf ]; then \
		echo "install: keeping existing $(CONF_DIR)/posture.conf (shipped defaults: deploy/posture.conf)"; \
	else \
		install -m 644 deploy/posture.conf $(CONF_DIR)/posture.conf && \
		echo "install: wrote $(CONF_DIR)/posture.conf"; \
	fi
	systemctl daemon-reload
	@echo "installed for user $(SERVICE_USER)."
	@echo "posture settings: sudo nano $(CONF_DIR)/posture.conf (hub reloads it when saved)"
	@echo "start now and at boot: sudo systemctl enable --now posture-supervisor"
	@echo "after an update:       sudo systemctl restart posture-supervisor"

# Leaves /var/lib/posture (the log) in place.
uninstall:
	@test "$$(id -u)" -eq 0 || { echo "uninstall: run as root: sudo make uninstall"; exit 1; }
	-systemctl disable --now $(UNIT)
	rm -f $(UNIT_DIR)/$(UNIT)
	rm -rf $(LIBDIR)
	systemctl daemon-reload

# Mechanism C experiment (Pi, service stopped): default scheduler vs
# SCHED_FIFO 80, idle and under stress-ng, BENCH_SECS each (default 30 min,
# so about 2 hours). Quick check: make jitterbench BENCH_SECS=60
BENCH_SECS ?= 1800
jitterbench: $(BUILD)/imu_proc
	sudo SECS=$(BENCH_SECS) BIN=./$(BUILD)/imu_proc bash tools/jitterbench.sh

# Mechanism E kill trials (Pi, service running, as the service user):
# KILL_TRIALS kills each of imu_proc, cam_proc and hub at random times, 65-95 s
# apart (about 40 min for 10 each), then the analysis of posture.log.
# Quick check: make killtrials KILL_TRIALS=1
KILL_TRIALS ?= 10
POSTURE_LOG ?= /var/lib/posture/posture.log
killtrials:
	@out=bench/kills-$$(date +%Y%m%d-%H%M%S); \
	python3 tools/kill_trials.py --trials $(KILL_TRIALS) --out $$out.csv && \
	python3 tools/kill_analyze.py $$out.csv $(POSTURE_LOG) | tee $$out.txt

# Unattended evaluation run (Pi, about 6 hours): setup, kill trials, jitter
# benchmark, resource monitoring, then bench/overnight-<date>/overnight-summary.md.
# Runs as root under systemd-run, so it survives logout. Follow it with
# journalctl -u posture-overnight -f; stop it with
# sudo systemctl stop posture-overnight (the service is started again).
RES_MIN ?= 180
overnight:
	sudo systemd-run --unit=posture-overnight --collect \
		--setenv=REPO=$(CURDIR) --setenv=RUN_USER=$$(id -un) \
		--setenv=KILL_TRIALS=$(KILL_TRIALS) --setenv=BENCH_SECS=$(BENCH_SECS) \
		--setenv=RES_MIN=$(RES_MIN) /bin/bash $(CURDIR)/tools/overnight.sh
	@echo "overnight: started as unit posture-overnight; follow with: journalctl -u posture-overnight -f"
	@echo "overnight: results will be in $(CURDIR)/bench/overnight-<date>/overnight-summary.md"

# 48-hour soak on live sensors (tools/soak.sh): setup, live-sensor check,
# resources every minute, kill -9 rounds at FAULT_MIN minutes, then
# bench/soak-<date>/soak-summary.md. Detached like `overnight`. Unplug each
# sensor for 10 min during it and mark the moments with
#   python3 tools/soak_report.py --mark "imu unplug"   (imu replug, cam unplug, cam replug)
SOAK_MIN  ?= 2880
FAULT_MIN ?= 120 1440 2400
soak:
	sudo systemd-run --unit=posture-soak --collect \
		--setenv=REPO=$(CURDIR) --setenv=RUN_USER=$$(id -un) --setenv=MODE=soak \
		--setenv=SOAK_MIN=$(SOAK_MIN) "--setenv=FAULT_MIN=$(FAULT_MIN)" \
		/bin/bash $(CURDIR)/tools/soak.sh
	@echo "soak: started as unit posture-soak; follow with: journalctl -u posture-soak -f"
	@echo "soak: stop early with: sudo systemctl stop posture-soak (the report is still written)"
	@echo "soak: results will be in $(CURDIR)/bench/soak-<date>/soak-summary.md"

# Short rehearsal of the soak (about 20 min, foreground): the same steps with
# one kill round at minute 2 and no unplug requirement. Exit status 0 when every
# check is met. A rehearsal only, never evidence for the 48-hour soak.
soakcheck:
	sudo env REPO=$(CURDIR) RUN_USER=$$(id -un) MODE=check SOAK_MIN=20 FAULT_MIN=2 \
		/bin/bash $(CURDIR)/tools/soak.sh

clean:
	rm -rf build build-asan

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
