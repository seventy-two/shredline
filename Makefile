# Linux build: the app (SDL3 + OpenGL, for testing under Xvfb), the tests
# and the tools. Windows builds with build.bat. Run with nice and -j4.
CXX ?= g++
CC ?= gcc
OUT := build/linux
CXXFLAGS ?= -O2
CXXFLAGS += -std=c++17 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -MMD -MP \
	-DIMGUI_USER_CONFIG=\"imconfig_fw.h\" -Isrc -Ithird_party -Ithird_party/imgui -Ithird_party/imgui/backends_linux
CFLAGS ?= -O2
LDLIBS := -lpthread -ldl -lm

CORE := src/model.cpp src/gp.cpp src/gp345.cpp src/gpif.cpp src/gpwrite.cpp src/drumkit_data.cpp src/notation.cpp \
	src/playorder.cpp src/loops.cpp src/sequence.cpp src/player.cpp src/backing.cpp src/edit.cpp src/layout.cpp src/highway.cpp src/piano.cpp src/sing.cpp src/drums.cpp src/psarc.cpp src/rocksmith.cpp src/sng.cpp src/wem.cpp src/midi.cpp src/fingering.cpp src/sync.cpp
CORE_C := third_party/miniz/miniz.c src/miniaudio.c src/stb_vorbis.c
CORE_X := third_party/pugixml/pugixml.cpp
IMGUI := third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp third_party/imgui/imgui_tables.cpp \
	third_party/imgui/imgui_widgets.cpp
# The app's own files: a new one goes here (the browser build takes this
# list too) and in build.bat's APP.
APP := src/app.cpp src/app_chrome.cpp src/app_dialogs.cpp src/app_highway.cpp src/app_keys.cpp src/app_lyrics.cpp src/app_sound.cpp src/app_recording.cpp src/app_mixer.cpp src/app_play.cpp \
	src/app_score.cpp src/app_settings.cpp src/app_widgets.cpp src/scoreview.cpp src/highwayview.cpp src/pianoview.cpp src/singview.cpp src/drumview.cpp src/theme.cpp \
	src/library.cpp src/state.cpp src/bravura_data.cpp linux/main_linux.cpp \
	third_party/imgui/backends_linux/imgui_impl_sdl3.cpp third_party/imgui/backends_linux/imgui_impl_opengl3.cpp

obj = $(patsubst %.c,$(OUT)/%.o,$(patsubst %.cpp,$(OUT)/%.o,$(1)))
CORE_O := $(call obj,$(CORE) $(CORE_X) $(CORE_C))

all: build/shredline build/tests tools build/fonts/ChakraPetch-Bold.ttf build/wwise/packed_codebooks_aoTuV_603.bin

build/shredline: $(CORE_O) $(call obj,$(IMGUI) $(APP))
	$(CXX) $(LDFLAGS) -o $@ $^ $(shell pkg-config --libs sdl3) $(LDLIBS)

build/tests: $(CORE_O) $(call obj,tests/tests.cpp tests/edit_tests.cpp tests/writer_tests.cpp tests/rocksmith_tests.cpp tests/wem_tests.cpp tests/midi_tests.cpp tests/drum_tests.cpp tests/state_tests.cpp tests/loop_tests.cpp tests/sync_tests.cpp src/scoreview.cpp src/state.cpp src/theme.cpp $(IMGUI))
	$(CXX) -o $@ $^ $(LDLIBS)

test: build/tests
	./build/tests

tools: build/dump build/resave build/render build/demo build/wem2wav build/midicheck

build/dump: $(CORE_O) $(call obj,tools/dump.cpp)
	$(CXX) -o $@ $^ $(LDLIBS)
build/demo: $(CORE_O) $(call obj,tools/demo.cpp)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

build/resave: $(CORE_O) $(call obj,tools/resave.cpp)
	$(CXX) -o $@ $^ $(LDLIBS)
build/render: $(CORE_O) $(call obj,tools/render.cpp)
	$(CXX) -o $@ $^ $(LDLIBS)
build/midicheck: $(CORE_O) $(call obj,tools/midicheck.cpp)
	$(CXX) -o $@ $^ $(LDLIBS)
build/wem2wav: $(call obj,tools/wem2wav.cpp src/wem.cpp src/stb_vorbis.c)
	$(CXX) -o $@ $^ -lm

$(OUT)/linux/%.o: linux/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags sdl3) -c $< -o $@
$(OUT)/third_party/imgui/backends_linux/%.o: third_party/imgui/backends_linux/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags sdl3) -c $< -o $@
$(OUT)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OUT)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Ithird_party -c $< -o $@

# The highway's fret numbers: Chakra Petch Bold (SIL OFL 1.1, licence in
# res/chakrapetch-OFL.txt), fetched rather than kept in the repo, from a
# fixed Google Fonts commit and checked.
HWFONT := build/fonts/ChakraPetch-Bold.ttf
HWFONT_URL := https://raw.githubusercontent.com/google/fonts/ff5f6bca9517e1875f133deba6cc680c1212a936/ofl/chakrapetch/ChakraPetch-Bold.ttf
HWFONT_SHA256 := 65fbf76d95651697275e19db4d717c0e95a789ddd3476478b05292104db278a0
$(HWFONT):
	@mkdir -p $(dir $@)
	curl -sfL -o $@.part $(HWFONT_URL)
	echo "$(HWFONT_SHA256)  $@.part" | sha256sum -c --quiet
	mv $@.part $@
fonts: $(HWFONT)

# The codebooks Wwise Vorbis audio (a Rocksmith song's recording) leaves
# out of its files: ww2ogg's copy of the library (BSD 3-clause, licence in
# res/ww2ogg-COPYING), fetched from a fixed commit and checked like the font.
WEMBOOKS := build/wwise/packed_codebooks_aoTuV_603.bin
WEMBOOKS_URL := https://raw.githubusercontent.com/hcs64/ww2ogg/14ed9b0dd62e815a38702b5f03c57006cbe2501b/packed_codebooks_aoTuV_603.bin
WEMBOOKS_SHA256 := 00a93eab267d281401b1efd54e888a2e183299b9e6c446c48d09f701a89d9d27
$(WEMBOOKS):
	@mkdir -p $(dir $@)
	curl -sfL -o $@.part $(WEMBOOKS_URL)
	echo "$(WEMBOOKS_SHA256)  $@.part" | sha256sum -c --quiet
	mv $@.part $@
wembooks: $(WEMBOOKS)

# The browser build (Emscripten: source emsdk_env.sh first): build/web holds
# index.html, shredline.js, .wasm and .data (soundfont, fonts, Wwise
# codebooks, demo song), ready to serve as they are. The fonts come from
# the system, not the repo. WEB_DEMO is the song the start screen's Try
# the demo opens (any tab; the made-up demo by default), served as
# WEB_DEMO_AS; WEB_DEMO_OPEN is where it opens the first time, as
# "track=N highway=lanes|fretboard|scroll bar=N" (any of them, or nothing).
EMXX ?= em++
EMCC ?= emcc
WEB_OUT := build/webobj
FONTS ?= /usr/share/fonts/truetype/dejavu
WEB_DEMO ?= build/demo.gp
WEB_DEMO_AS ?= Shredline Demo.gp
WEB_DEMO_OPEN ?=
EMFLAGS := -O2 -fwasm-exceptions -sUSE_SDL=3
WEB_CXXFLAGS := $(EMFLAGS) -std=c++17 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -MMD -MP \
	-DIMGUI_USER_CONFIG=\"imconfig_fw.h\" -Isrc -Ithird_party -Ithird_party/imgui -Ithird_party/imgui/backends_linux
WEB_SRC := $(CORE) $(CORE_X) $(IMGUI) $(filter-out linux/main_linux.cpp,$(APP)) web/main_web.cpp
webobj = $(patsubst %.c,$(WEB_OUT)/%.o,$(patsubst %.cpp,$(WEB_OUT)/%.o,$(1)))
WEB_LDFLAGS := $(EMFLAGS) -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB \
	-lidbfs.js -sEXPORTED_FUNCTIONS=_main,_fw_ready,_fw_import,_fw_persist,_fw_download,_fw_fetched,_fw_fetchprogress,_fw_text,_fw_key,_fw_want_text \
	-sEXPORTED_RUNTIME_METHODS=ccall,FS,UTF8ToString,HEAPU8 --shell-file web/shell.html \
	--preload-file res/sonivox.sf2@/res/sonivox.sf2 \
	--preload-file $(FONTS)/DejaVuSans.ttf@/fonts/DejaVuSans.ttf \
	--preload-file $(FONTS)/DejaVuSans-Bold.ttf@/fonts/DejaVuSans-Bold.ttf \
	--preload-file $(HWFONT)@/fonts/ChakraPetch-Bold.ttf \
	--preload-file $(WEMBOOKS)@/res/packed_codebooks_aoTuV_603.bin \
	--preload-file "$(WEB_DEMO)@/demo/$(WEB_DEMO_AS)" \
	--preload-file build/webdemo-open.txt@/res/demo-open.txt

web: build/web/index.html
build/web/index.html: $(call webobj,$(WEB_SRC) $(CORE_C)) web/shell.html $(WEB_DEMO) build/webdemo.txt build/webdemo-open.txt $(HWFONT) $(WEMBOOKS)
	@mkdir -p build/web
	$(EMXX) $(call webobj,$(WEB_SRC) $(CORE_C)) $(WEB_LDFLAGS) -o $@
# build/webdemo.txt changes when WEB_DEMO does, so index.data is remade;
# build/webdemo-open.txt holds WEB_DEMO_OPEN, read by the page.
build/webdemo.txt: FORCE
	@mkdir -p build
	@echo '$(WEB_DEMO)@$(WEB_DEMO_AS)' | cmp -s - $@ || echo '$(WEB_DEMO)@$(WEB_DEMO_AS)' > $@
build/webdemo-open.txt: FORCE
	@mkdir -p build
	@echo '$(WEB_DEMO_OPEN)' | cmp -s - $@ || echo '$(WEB_DEMO_OPEN)' > $@
FORCE:
build/demo.gp: build/demo
	build/demo $@
$(WEB_OUT)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(EMXX) $(WEB_CXXFLAGS) -c $< -o $@
$(WEB_OUT)/%.o: %.c
	@mkdir -p $(dir $@)
	$(EMCC) $(EMFLAGS) -Ithird_party -c $< -o $@

clean:
	rm -rf $(OUT) $(WEB_OUT) build/web build/shredline build/tests build/dump build/resave build/render build/demo build/wem2wav build/midicheck build/demo.gp

# The Android app (an APK in android/app/build/outputs/apk): SDL3 fetched
# at a fixed release and checked, the assets gathered (the demo song as
# for the browser: WEB_DEMO, WEB_DEMO_AS, WEB_DEMO_OPEN), then Gradle, from
# the Gradle the wrapper last unpacked. ANDROID_BUILD=assembleRelease for
# a signed release (with the key ~/.gradle/gradle.properties names).
ANDROID_HOME ?= $(HOME)/android-sdk
ANDROID_BUILD ?= assembleDebug
GRADLE ?= $(lastword $(sort $(wildcard $(HOME)/.gradle/wrapper/dists/gradle-*/*/gradle-*/bin/gradle)))
SDL_VERSION := 3.4.2
SDL_URL := https://github.com/libsdl-org/SDL/releases/download/release-$(SDL_VERSION)/SDL3-$(SDL_VERSION).tar.gz
SDL_SHA256 := ef39a2e3f9a8a78296c40da701967dd1b0d0d6e267e483863ce70f8a03b4050c
SDLSRC := build/android/SDL3-$(SDL_VERSION)
ANDROID_ASSETS := build/android/assets
$(SDLSRC)/CMakeLists.txt:
	@mkdir -p build/android
	curl -sfL -o build/android/sdl.tar.gz.part $(SDL_URL)
	echo "$(SDL_SHA256)  build/android/sdl.tar.gz.part" | sha256sum -c --quiet
	tar -xzf build/android/sdl.tar.gz.part -C build/android
	rm build/android/sdl.tar.gz.part
	touch $@
android-assets: $(HWFONT) $(WEMBOOKS) $(WEB_DEMO) build/webdemo.txt build/webdemo-open.txt
	@rm -rf $(ANDROID_ASSETS) && mkdir -p $(ANDROID_ASSETS)/fonts $(ANDROID_ASSETS)/res $(ANDROID_ASSETS)/demo
	cp res/sonivox.sf2 $(WEMBOOKS) $(ANDROID_ASSETS)/res/
	cp $(FONTS)/DejaVuSans.ttf $(FONTS)/DejaVuSans-Bold.ttf $(HWFONT) $(ANDROID_ASSETS)/fonts/
	cp "$(WEB_DEMO)" "$(ANDROID_ASSETS)/demo/$(WEB_DEMO_AS)"
	echo '$(WEB_DEMO_AS)' > $(ANDROID_ASSETS)/res/demo-name.txt
	cp build/webdemo-open.txt $(ANDROID_ASSETS)/res/demo-open.txt
android: $(SDLSRC)/CMakeLists.txt android-assets
	cd android && ANDROID_HOME=$(ANDROID_HOME) nice -n 19 $(GRADLE) --console=plain -q $(ANDROID_BUILD) \
		-Psdl=$(abspath $(SDLSRC)) -Passets=$(abspath $(ANDROID_ASSETS))

.PHONY: all test tools clean web fonts wembooks android android-assets
-include $(shell find $(OUT) $(WEB_OUT) -name '*.d' 2>/dev/null)
