# Host-side tests. Run from the project root: make -C tests -j4 check
ROOT := ..
OUT := $(ROOT)/build/$(shell uname -s)
CXX ?= c++
CXXFLAGS := -std=c++17 -g -O1 -Wall -Wextra -MMD -MP -fsanitize=address,undefined -isystem $(ROOT)/third_party -isystem $(ROOT)/third_party/imgui
# The Mac has no libjpeg, so there stb_image decodes everything.
ifeq ($(shell uname -s),Linux)
CXXFLAGS += -DNXFLIX_LIBJPEG
JPEG := -ljpeg
endif
CORE := $(patsubst $(ROOT)/src/core/%.cpp,$(OUT)/core_%.o,$(wildcard $(ROOT)/src/core/*.cpp))
UNIT := test_config_url test_provider test_session test_backend_provider test_images test_history test_update test_hls test_touch

.PHONY: check shots unit mock integration playback bench
.SECONDARY:
check: unit mock integration
unit: $(UNIT:%=run_%)

run_%: $(OUT)/%
	cd $(ROOT) && $(OUT:$(ROOT)/%=%)/$*

mock:
	cd $(ROOT) && python3 tests/test_mock_server.py
	cd $(ROOT) && python3 tests/test_media_backend_mock.py

# Real libcurl against the mock server.
integration: $(OUT)/test_integration $(OUT)/test_backend_http
	cd $(ROOT) && python3 tests/run_integration.py $(OUT:$(ROOT)/%=%)/test_integration
	cd $(ROOT) && python3 tests/run_integration.py --backend $(OUT:$(ROOT)/%=%)/test_backend_http

# Linux only: needs GNU ld, libmpv and generated media. See README.md.
LINUX := $(addprefix $(OUT)/,mpv_player.o network_guard.o curl_http_client.o crash_report.o) $(CORE)
IMGUI := $(patsubst $(ROOT)/third_party/imgui/%.cpp,$(OUT)/%.o,$(wildcard $(ROOT)/third_party/imgui/*.cpp))
UI := $(addprefix $(OUT)/,app.o app_view.o ui_draw.o image_cache.o touch.o)
LINUX_LINK = $(CXX) $(CXXFLAGS) $^ -Wl,--wrap=connect,--wrap=getaddrinfo,--wrap=sendto -lmpv -lcurl $(JPEG) -pthread -o $@
# Pictures of the UI on a backend server that is running:
#   make -C tests shots SERVER=http://192.168.1.20:8091 SHOTS=/some/directory
shots: $(OUT)/ui_shots
	cd $(ROOT) && $(OUT:$(ROOT)/%=%)/ui_shots $(SERVER) $(SHOTS)
playback: play_test_player play_test_ui play_backend play_backend_ui play_requests play_long_segments play_playback_ui play_many play_series_ui play_touch_ui
play_backend: $(OUT)/test_backend_player
	cd $(ROOT) && python3 tests/run_integration.py --backend $(OUT:$(ROOT)/%=%)/test_backend_player
play_backend_ui: $(OUT)/test_backend_ui
	cd $(ROOT) && python3 tests/run_integration.py --backend $(OUT:$(ROOT)/%=%)/test_backend_ui
play_many: $(OUT)/test_many_tracks
	cd $(ROOT) && python3 tests/long_segments.py $(OUT:$(ROOT)/%=%)/test_many_tracks
play_long_segments: $(OUT)/test_long_segments
	cd $(ROOT) && python3 tests/long_segments.py $(OUT:$(ROOT)/%=%)/test_long_segments
play_playback_ui: $(OUT)/test_playback_ui
	cd $(ROOT) && python3 tests/long_segments.py $(OUT:$(ROOT)/%=%)/test_playback_ui
play_series_ui: $(OUT)/test_series_ui
	cd $(ROOT) && python3 tests/long_segments.py $(OUT:$(ROOT)/%=%)/test_series_ui
play_touch_ui: $(OUT)/test_touch_ui
	cd $(ROOT) && python3 tests/long_segments.py $(OUT:$(ROOT)/%=%)/test_touch_ui
play_requests: $(OUT)/bench_backend
	cd $(ROOT) && python3 tests/bench.py $(OUT:$(ROOT)/%=%)/bench_backend 1
bench: $(OUT)/bench_backend
	cd $(ROOT) && python3 tests/bench.py $(OUT:$(ROOT)/%=%)/bench_backend
play_%: $(OUT)/%
	cd $(ROOT) && python3 tests/run_integration.py $(OUT:$(ROOT)/%=%)/$*

$(OUT)/test_player: $(OUT)/test_player.o $(LINUX)
	$(LINUX_LINK)
$(OUT)/test_ui: $(OUT)/test_ui.o $(UI) $(IMGUI) $(LINUX)
	$(LINUX_LINK)
$(OUT)/test_backend_player $(OUT)/test_long_segments $(OUT)/test_many_tracks $(OUT)/bench_backend: $(OUT)/%: $(OUT)/%.o $(OUT)/hls_proxy.o $(filter-out %network_guard.o,$(LINUX))
	$(CXX) $(CXXFLAGS) $^ -lmpv -lcurl $(JPEG) -pthread -o $@
$(OUT)/test_backend_ui $(OUT)/test_playback_ui $(OUT)/test_series_ui $(OUT)/test_touch_ui: $(OUT)/%: $(OUT)/%.o $(OUT)/hls_proxy.o $(UI) $(IMGUI) $(filter-out %network_guard.o,$(LINUX))
	$(CXX) $(CXXFLAGS) $^ -lmpv -lcurl $(JPEG) -pthread -o $@
$(OUT)/ui_shots: $(OUT)/ui_shots.o $(OUT)/hls_proxy.o $(UI) $(IMGUI) $(filter-out %network_guard.o,$(LINUX))
	$(CXX) $(CXXFLAGS) $^ -lmpv -lcurl $(JPEG) -pthread -o $@
$(OUT)/test_touch: $(OUT)/test_touch.o $(OUT)/touch.o
	$(CXX) $(CXXFLAGS) $^ -o $@
$(OUT)/test_images: $(OUT)/test_images.o $(OUT)/image_cache.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ $(JPEG) -pthread -o $@
$(OUT)/test_backend_http: $(OUT)/test_backend_http.o $(OUT)/hls_proxy.o $(OUT)/curl_http_client.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -lcurl -pthread -o $@
$(OUT)/test_integration: $(OUT)/test_integration.o $(OUT)/curl_http_client.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -lcurl -o $@
$(OUT)/test_%: $(OUT)/test_%.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -pthread -o $@
$(OUT)/core_%.o: $(ROOT)/src/core/%.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/%.o: $(ROOT)/src/platform/%.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/%.o: $(ROOT)/third_party/imgui/%.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/%.o: %.cpp | $(OUT)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT):
	mkdir -p $@
-include $(wildcard $(OUT)/*.d)
