// Shredline in a browser: the same app built with Emscripten, an SDL3
// canvas filling the page, drawn with WebGL 2.
//
// Files: tabs you open (the Open button's Browse, or dropped on the page)
// are copied to /data/tabs, and settings live in /data; /data is kept in
// the browser's IndexedDB, so both are there next visit. Saving writes the
// .gp there too and downloads it. The demo song (the start screen's "Try
// the demo"), the soundfont and the fonts come in index.data.
// index.html?open=URL opens a tab from the same site.
#include <SDL3/SDL.h>
#include <GLES3/gl3.h>
#include <emscripten.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "app.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"
#include "present_gl.h"

namespace fs = std::filesystem;

namespace {

SDL_Window* window = nullptr;

// pixelDensity is the canvas's pixels per CSS pixel.
float pixelDensity() {
    int w = 0, h = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(window, &w, &h);
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    return w > 0 && pw > 0 ? float(pw) / float(w) : 1.0f;
}
fw::Present present;  // the 10-bit frame, dithered to the window
std::unique_ptr<fw::App> app;

// pinch follows the fingers on the canvas: two of them moving apart or
// together zoom, about the point between them.
void pinch(const SDL_Event& e) {
    struct Finger {
        SDL_FingerID id;
        float x, y;
    };
    static std::vector<Finger> down;
    static float lastGap = 0;
    auto at = std::find_if(down.begin(), down.end(), [&](const Finger& f) { return f.id == e.tfinger.fingerID; });
    if (e.type == SDL_EVENT_FINGER_DOWN) {
        if (at == down.end()) down.push_back({e.tfinger.fingerID, e.tfinger.x, e.tfinger.y});
    } else if (e.type == SDL_EVENT_FINGER_MOTION) {
        if (at != down.end()) at->x = e.tfinger.x, at->y = e.tfinger.y;
    } else if (at != down.end()) {
        down.erase(at);
    }
    if (!app) return;
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    if (down.size() < 2) {
        if (lastGap > 0) app->Pinch(1, ImVec2(0, 0), false);
        lastGap = 0;
        return;
    }
    const float dx = (down[0].x - down[1].x) * float(pw), dy = (down[0].y - down[1].y) * float(ph);
    const float gap = std::sqrt(dx * dx + dy * dy);
    const ImVec2 mid((down[0].x + down[1].x) / 2 * float(pw), (down[0].y + down[1].y) / 2 * float(ph));
    if (lastGap > 0 && gap > 0) app->Pinch(gap / lastGap, mid, true);
    else app->Pinch(1, mid, true);
    lastGap = gap;
}
bool ready = false;      // /data has been read back from IndexedDB
double lastPersist = 0;  // when settings were last written out

const char* kTabs = "/data/tabs";
const char* kRecordings = "/data/recordings";  // recordings to play along with, kept like the tabs

// persist writes the settings and copies /data to IndexedDB.
void persist() {
    if (!ready || !app) return;
    app->SaveSettings();
    EM_ASM({
        if (Module.fwSyncing) return;
        Module.fwSyncing = true;
        FS.syncfs(false, function(err) {
            Module.fwSyncing = false;
            if (err) console.warn("shredline: couldn't keep settings", err);
        });
    });
}

std::string demoSong();
fw::StartAt demoStart();

// fetchFileJs fetches a URL into a file in the page's file system,
// telling fw_fetchprogress how far it's got and fw_fetched when it's done.
EM_JS(void, fetchFileJs, (int id, const char* urlPtr, const char* pathPtr), {
    const url = UTF8ToString(urlPtr), path = UTF8ToString(pathPtr);
    const answer = (status) => Module.ccall("fw_fetched", null, ["number", "number", "string"], [id, status, ""]);
    (async () => {
        const r = await fetch(url);
        if (!r.ok) return answer(r.status);
        const total = +r.headers.get("Content-Length") || 0;
        const reader = r.body.getReader();
        const parts = [];
        let got = 0;
        for (;;) {
            const step = await reader.read();
            if (step.done) break;
            parts.push(step.value);
            got += step.value.length;
            if (total) Module.ccall("fw_fetchprogress", null, ["number", "number"], [id, got / total]);
        }
        const all = new Uint8Array(got);
        let at = 0;
        for (const part of parts) {
            all.set(part, at);
            at += part.length;
        }
        FS.writeFile(path, all);
        answer(200);
    })().catch(() => answer(0));
});

// Fetches waiting for the page's answer, by number.
std::map<int, std::function<void(int, std::string)>> fetches;
std::map<int, std::function<void(double)>> fetchProgress;
int nextFetch = 1;

class WebPlatform : public fw::Platform {
public:
    std::string ConfigDir() override { return "/data"; }
    std::vector<std::string> LibraryDirs() override { return {kTabs}; }
    std::string FontFile(bool bold) override { return bold ? "/fonts/DejaVuSans-Bold.ttf" : "/fonts/DejaVuSans.ttf"; }
    const std::vector<uint8_t>& HighwayFont() override {
        if (hf_.empty()) {
            std::ifstream in("/fonts/ChakraPetch-Bold.ttf", std::ios::binary);
            hf_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        return hf_;
    }
    const std::vector<uint8_t>& WemCodebooks() override {
        if (wb_.empty()) {
            std::ifstream in("/res/packed_codebooks_aoTuV_603.bin", std::ios::binary);
            wb_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        return wb_;
    }
    const std::vector<uint8_t>& SoundFont() override {
        if (sf_.empty()) {
            std::ifstream in("/res/sonivox.sf2", std::ios::binary);
            sf_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        return sf_;
    }
    void Minimise() override {}
    void ToggleMaximise() override {}
    bool Maximised() override { return true; }
    void Quit() override {}
    void SetTitle(const std::string& t) override {
        EM_ASM({ document.title = UTF8ToString($0); }, t.c_str());
    }
    bool PickFile(std::string&) override {
        EM_ASM({ document.getElementById("pick").click(); });
        return false;  // the page calls fw_import when a file is chosen
    }
    bool PicksLater() override { return true; }
    bool CanPickAudio() override { return true; }
    bool PickAudio(std::string&) override {
        EM_ASM({ document.getElementById("pickaudio").click(); });
        return false;  // the page calls fw_import, and the file comes through Drop
    }
    bool WindowButtons() override { return false; }
    bool Folders() override { return false; }
    // Full screen is the page's (the canvas fills the page already), by
    // the browser's Fullscreen API. A browser only allows it soon after a
    // key or a click, which is when the app asks; Esc leaves it, the
    // browser's doing.
    void SetFullScreen(bool on) override {
        EM_ASM({
            const d = document;
            const e = d.documentElement;
            if ($0) {
                const ask = e.requestFullscreen || e.webkitRequestFullscreen;
                const p = ask ? ask.call(e) : null;
                if (p && p.catch) p.catch(err => console.warn("shredline: no full screen", err));
            } else if (d.fullscreenElement || d.webkitFullscreenElement) {
                (d.exitFullscreen || d.webkitExitFullscreen).call(d);
            }
        }, on ? 1 : 0);
    }
    bool FullScreen() override {
        return EM_ASM_INT({ return document.fullscreenElement || document.webkitFullscreenElement ? 1 : 0; }) != 0;
    }
    std::string Download() override { return download; }
    std::string Demo() override { return demoSong(); }
    bool Threads() override { return false; }
    // FetchFile fetches with the page, reading as it comes for how far
    // it's got, then writes the file.
    void FetchFile(const std::string& url, const std::string& path, std::function<void(double)> progress, std::function<void(bool)> done) override {
        const int id = nextFetch++;
        fetchProgress[id] = std::move(progress);
        fetches[id] = [done, path](int status, std::string) {
            done(status == 200);
        };
        fetchFileJs(id, url.c_str(), path.c_str());
    }
    // The page's own site serves the lyrics search.
    std::string Services() override { return ""; }
    void Fetch(const std::string& url, std::function<void(int, std::string)> done) override {
        const int id = nextFetch++;
        fetches[id] = std::move(done);
        EM_ASM(
            {
                const id = $0;
                const answer = (status, text) => Module.ccall("fw_fetched", null, ["number", "number", "string"], [id, status, text]);
                fetch(UTF8ToString($1)).then(r => r.text().then(t => answer(r.status, t))).catch(() => answer(0, ""));
            },
            id, url.c_str());
    }
    fw::StartAt DemoStart() override { return demoStart(); }
    void StartDownload() override {
        // Following the link starts the download and leaves the page be:
        // GitHub serves the file as an attachment.
        EM_ASM({ if (Module.fwDownload) location.href = Module.fwDownload; });
    }
    std::string download;  // set by fw_download
    void Saved(const std::string& path, const std::vector<uint8_t>& data) override {
        std::string name = fs::path(path).filename().string();
        EM_ASM({
            const bytes = HEAPU8.slice($0, $0 + $1);
            const a = document.createElement("a");
            a.href = URL.createObjectURL(new Blob([bytes], {type: "application/octet-stream"}));
            a.download = UTF8ToString($2);
            document.body.appendChild(a);
            a.click();
            setTimeout(() => { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
        }, data.data(), data.size(), name.c_str());
        persist();
    }

private:
    std::vector<uint8_t> hf_;
    std::vector<uint8_t> wb_;
    std::vector<uint8_t> sf_;
};

WebPlatform platform;

// importFile copies a file the page was given into /data/tabs, so it's in
// the library next time, and opens it.
void importFile(const std::string& from) {
    std::error_code ec;
    const bool audio = fw::IsAudioFile(from);
    fs::create_directories(audio ? kRecordings : kTabs, ec);
    fs::path to = fs::path(audio ? kRecordings : kTabs) / fs::path(from).filename();
    if (fs::path(from) != to) fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    fs::remove(from, ec);
    if (ec) {
        app->Drop({from});
        return;
    }
    if (!audio) app->Rescan();
    app->Drop({to.string()});
    persist();
}

// demoSong is the demo the page came with (whatever file is in /demo), if
// any: the start screen offers it.
std::string demoSong() {
    static const std::string found = [] {
        std::error_code ec;
        for (const auto& e : fs::directory_iterator("/demo", ec))
            if (e.is_regular_file(ec)) return e.path().string();
        return std::string();
    }();
    return found;
}

// demoStart is where the demo opens the first time, from
// /res/demo-open.txt: "track=N highway=lanes|fretboard|scroll".
fw::StartAt demoStart() {
    fw::StartAt at;
    std::ifstream f("/res/demo-open.txt");
    for (std::string w; f >> w;) {
        const size_t eq = w.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = w.substr(0, eq), val = w.substr(eq + 1);
        if (key == "track") at.track = std::atoi(val.c_str());
        else if (key == "bar") at.bar = std::atoi(val.c_str());
        else if (key == "highway") at.highway = val == "lanes" ? 0 : val == "fretboard" ? 1 : val == "scroll" ? 2 : -1;
    }
    return at;
}

void frame() {
    if (!ready) return;
    SDL_Event e;
    bool any = false;
    // ImGui works in the canvas's own pixels, as on the desktop (where
    // the app scales itself by the screen's density): the mouse comes in
    // CSS pixels, so it's scaled up to match.
    const float density = pixelDensity();
    // A finger's taps come with made-up mouse events: while the last press
    // was a finger, they're all the finger's.
    const bool finger = EM_ASM_INT({ return Module.fwTouch | 0; }) != 0;
    while (SDL_PollEvent(&e)) {
        any = true;
        if (e.type == SDL_EVENT_MOUSE_MOTION) e.motion.x *= density, e.motion.y *= density;
        if (finger) {
            if (e.type == SDL_EVENT_MOUSE_MOTION) e.motion.which = SDL_TOUCH_MOUSEID;
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) e.button.which = SDL_TOUCH_MOUSEID;
            if (e.type == SDL_EVENT_MOUSE_WHEEL) e.wheel.which = SDL_TOUCH_MOUSEID;
        }
        if (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION || e.type == SDL_EVENT_FINGER_UP ||
            e.type == SDL_EVENT_FINGER_CANCELED)
            pinch(e);
        ImGui_ImplSDL3_ProcessEvent(&e);
        if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) importFile(e.drop.data);
    }
    // When nothing moves and nothing happened, the last frame stays on the
    // canvas and this one isn't drawn: as the desktop versions wait for
    // input. A few frames after any input (ImGui settles over two or
    // three), and four a second anyway, for anything that changes on its
    // own (a download link found, a file opened from the page).
    static int settle = 3;
    static double lastDrawn = 0;
    const double t0 = emscripten_get_now() / 1000;
    const float dpr = float(emscripten_get_device_pixel_ratio());
    if (any || app->Animating() || app->FontsDirty() || (dpr > 0 && std::abs(dpr - app->Scale()) > 0.01f)) settle = 3;
    if (settle > 0) settle--;
    else if (t0 - lastDrawn < 0.25) {
        if (t0 - lastPersist > 10) {
            lastPersist = t0;
            persist();
        }
        return;
    }
    lastDrawn = t0;
    static Uint64 last = SDL_GetTicksNS();
    Uint64 now = SDL_GetTicksNS();
    double dt = double(now - last) / 1e9;
    last = now;
    app->Advance(dt);
    float scale = float(emscripten_get_device_pixel_ratio());
    if (scale > 0 && std::abs(scale - app->Scale()) > 0.01f) app->SetScale(scale);
    if (app->FontsDirty()) {
        app->ReloadFonts();
        ImGui_ImplOpenGL3_DestroyFontsTexture();
        ImGui_ImplOpenGL3_CreateFontsTexture();
    }
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(pw), float(ph));
        io.DisplayFramebufferScale = ImVec2(1, 1);
    }
    ImGui::NewFrame();
    app->Frame();
    {
        // Typing over (the box lost focus): the phone's keyboard goes.
        static bool wanted = false;
        const bool want = ImGui::GetIO().WantTextInput;
        if (wanted && !want) EM_ASM({ const k = document.getElementById("kbd"); if (k && document.activeElement === k) k.blur(); });
        // Typing wanted after a touch (a search box opening): Android
        // brings its keyboard up for this; iOS waits for a tap on the box.
        if (!wanted && want)
            EM_ASM({ const k = Module.fwKbd && Module.fwKbd(); if (k && Module.fwTouch && document.activeElement !== k) { k.value = "\u00a0\u00a0"; k.focus({ preventScroll: true }); } });
        wanted = want;
    }
    ImGui::Render();
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    const ImVec4& bg = app->Background();
    glViewport(0, 0, pw, ph);
    present.Begin(pw, ph);
    glClearColor(bg.x, bg.y, bg.z, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    present.End();
    double t = emscripten_get_now() / 1000;
    if (t - lastPersist > 10) {
        lastPersist = t;
        persist();
    }
}

}  // namespace

extern "C" {

// fw_ready is called once /data is back from IndexedDB: the app starts,
// with the file named in ?open=, if any.
// fw_download is called once the page knows the desktop app to offer:
// what for ("Windows" or "Linux", then its version if known).
EMSCRIPTEN_KEEPALIVE void fw_download(const char* what) { platform.download = what ? what : ""; }

// fw_text, fw_key and fw_want_text are a phone's keyboard (see the
// page): what's typed, a key (0 Backspace, 1 Enter, 2 Escape, 3 Tab, 4 and
// 5 left and right) down or up, and whether the app wants typing.
EMSCRIPTEN_KEEPALIVE void fw_text(const char* text) {
    if (app && text) ImGui::GetIO().AddInputCharactersUTF8(text);
}

EMSCRIPTEN_KEEPALIVE void fw_key(int which, int down) {
    static const ImGuiKey keys[] = {ImGuiKey_Backspace, ImGuiKey_Enter, ImGuiKey_Escape, ImGuiKey_Tab, ImGuiKey_LeftArrow, ImGuiKey_RightArrow};
    if (app && which >= 0 && which < int(std::size(keys))) ImGui::GetIO().AddKeyEvent(keys[which], down != 0);
}

EMSCRIPTEN_KEEPALIVE int fw_want_text() { return app && ImGui::GetIO().WantTextInput ? 1 : 0; }

EMSCRIPTEN_KEEPALIVE void fw_ready(const char* open) {
    app = std::make_unique<fw::App>(&platform);
    float scale = float(emscripten_get_device_pixel_ratio());
    app->SetScale(scale > 0 ? scale : 1);
    ready = true;
    std::string file = open ? open : "";
    std::error_code ec;
    if (!file.empty()) importFile(file);
    lastPersist = emscripten_get_now() / 1000;
}

// fw_import opens a file the page has written into the filesystem.
EMSCRIPTEN_KEEPALIVE void fw_import(const char* path) {
    if (ready && path) importFile(path);
}

// fw_fetchprogress is how far a FetchFile has got.
EMSCRIPTEN_KEEPALIVE void fw_fetchprogress(int id, double done) {
    auto it = fetchProgress.find(id);
    if (it != fetchProgress.end()) it->second(done);
}

// fw_fetched is the page's answer to a Fetch.
EMSCRIPTEN_KEEPALIVE void fw_fetched(int id, int status, const char* body) {
    fetchProgress.erase(id);
    auto it = fetches.find(id);
    if (it == fetches.end()) return;
    auto done = std::move(it->second);
    fetches.erase(it);
    done(status, body ? body : "");
}

// fw_persist keeps settings now, as the page is hidden or closed.
EMSCRIPTEN_KEEPALIVE void fw_persist() { persist(); }

}

int main() {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#window");  // keys work wherever focus is
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    window = SDL_CreateWindow("Shredline", 1280, 800,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_FILL_DOCUMENT);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GLContext gl = SDL_GL_CreateContext(window);
    SDL_GL_MakeCurrent(window, gl);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui_ImplSDL3_InitForOpenGL(window, gl);
    ImGui_ImplOpenGL3_Init("#version 300 es");
    present.Load(nullptr);

    // /data comes back from IndexedDB before the app reads its settings.
    EM_ASM({
        FS.mkdir("/data");
        FS.mount(IDBFS, {}, "/data");
        FS.syncfs(true, function(err) {
            if (err) console.warn("shredline: no saved settings", err);
            const open = new URLSearchParams(location.search).get("open");
            if (!open) { Module.ccall("fw_ready", null, ["string"], [null]); return; }
            fetch(open).then(r => { if (!r.ok) throw new Error(r.status); return r.arrayBuffer(); }).then(buf => {
                try { FS.mkdir("/tmp/open"); } catch (e) {}
                const name = "/tmp/open/" + decodeURIComponent(open.split("/").pop().split("?")[0]);
                FS.writeFile(name, new Uint8Array(buf));
                Module.ccall("fw_ready", null, ["string"], [name]);
            }).catch(e => {
                console.warn("shredline: couldn't open", open, e);
                Module.ccall("fw_ready", null, ["string"], [null]);
            });
        });
    });
    // The desktop app for this computer, if there's one: the installer for
    // Windows, the x86-64 tarball for Linux, from the latest release.
    // Nothing for phones, Macs, or ARM Linux. If GitHub's API can't be
    // reached, the button goes to the release's page instead.
    EM_ASM({
        const ua = navigator.userAgent || "";
        const plat = (navigator.userAgentData && navigator.userAgentData.platform) || navigator.platform || "";
        let os = null;
        if (/Win/i.test(plat) || /Windows NT/.test(ua)) os = "Windows";
        else if (/Linux/i.test(plat + " " + ua) && !/Android|CrOS|aarch64|arm/i.test(plat + " " + ua)) os = "Linux";
        if (!os) return;
        const ending = os == "Windows" ? "-setup.exe" : "-linux-x86_64.tar.gz";
        const page = "https://github.com/seventy-two/shredline/releases/latest";
        const offer = (url, version) => {
            Module.fwDownload = url;
            Module.ccall("fw_download", null, ["string"], [version ? os + " " + version : os]);
        };
        fetch("https://api.github.com/repos/seventy-two/shredline/releases/latest", {headers: {Accept: "application/vnd.github+json"}})
            .then(r => { if (!r.ok) throw new Error(r.status); return r.json(); })
            .then(rel => {
                const asset = (rel.assets || []).find(a => a.name.endsWith(ending));
                offer(asset ? asset.browser_download_url : page, asset ? String(rel.tag_name || "").replace(/^v/, "") : "");
            })
            .catch(e => { console.warn("shredline: no release found", e); offer(page, ""); });
    });
    emscripten_set_main_loop(frame, 0, false);
    return 0;
}
