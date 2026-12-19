// Shredline on Android: the same app on SDL3 and OpenGL ES 3, filling the
// screen. Its look on a phone (the compact toolbar, touch, pinch) is the
// app's own, shared with the browser build.
//
// Files: tabs and recordings chosen with Android's picker (or opened from
// another app) are copied into the app's own storage, tabs/ and
// recordings/, so they're in the library next time. Settings live there
// too. The fonts, soundfont, codebooks and demo song come in the APK's
// assets and are copied out the first time (ImGui reads fonts from files).
// Downloads (soundfonts, lyrics) go through ShredlineActivity's Java.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <GLES3/gl3.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"
#include "present_gl.h"
#include "sync.h"

namespace fs = std::filesystem;

namespace {

SDL_Window* window = nullptr;
std::unique_ptr<fw::App> app;
fw::Present present;
bool running = true;
bool background = false;  // the app's off screen: nothing's drawn

std::string base() {
    static const std::string b = [] {
        const char* p = SDL_GetAndroidInternalStoragePath();
        return std::string(p ? p : ".");
    }();
    return b;
}
std::string tabsDir() { return base() + "/tabs"; }
std::string recordingsDir() { return base() + "/recordings"; }

// asset is a file from the APK's assets, copied out to the app's storage
// the first time (or when the APK's copy has a different size), and its
// path there; empty if there's no such asset.
std::string asset(const std::string& name) {
    const std::string to = base() + "/assets/" + name;
    size_t size = 0;
    void* data = SDL_LoadFile(name.c_str(), &size);
    if (!data) return {};
    std::error_code ec;
    if (!fs::exists(to, ec) || fs::file_size(to, ec) != size) {
        fs::create_directories(fs::path(to).parent_path(), ec);
        std::ofstream out(to, std::ios::binary);
        out.write(static_cast<const char*>(data), std::streamsize(size));
    }
    SDL_free(data);
    return to;
}

std::vector<uint8_t> assetBytes(const std::string& name) {
    size_t size = 0;
    void* data = SDL_LoadFile(name.c_str(), &size);
    if (!data) return {};
    std::vector<uint8_t> out(static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
    SDL_free(data);
    return out;
}

// --- Java ---

// java calls a static method of ShredlineActivity, on this thread (SDL
// attaches it to the JVM).
template <class F>
auto java(F f) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    jclass cls = env->GetObjectClass(activity);
    auto r = f(env, cls);
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return r;
}

std::string str(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    env->ReleaseStringUTFChars(s, c);
    env->DeleteLocalRef(s);
    return out;
}

// displayName is what Android calls a content:// file, for the copy's name.
std::string displayName(const std::string& uri) {
    return java([&](JNIEnv* env, jclass cls) {
        jmethodID m = env->GetStaticMethodID(cls, "displayName", "(Ljava/lang/String;)Ljava/lang/String;");
        jstring u = env->NewStringUTF(uri.c_str());
        std::string name = str(env, static_cast<jstring>(env->CallStaticObjectMethod(cls, m, u)));
        env->DeleteLocalRef(u);
        return name;
    });
}

// takeOpened is a file another app asked us to open, if one's waiting.
std::string takeOpened() {
    return java([&](JNIEnv* env, jclass cls) {
        jmethodID m = env->GetStaticMethodID(cls, "takeOpened", "()Ljava/lang/String;");
        return str(env, static_cast<jstring>(env->CallStaticObjectMethod(cls, m)));
    });
}

// Downloads in progress, by number, told how far they've got by Java.
std::mutex progressMu;
std::map<long, std::function<void(double)>> progressOf;
std::atomic<long> nextFetch{1};

// fetch fetches a URL into a file with Java's HTTP, on this thread: the
// status (0 if it couldn't connect).
int fetch(const std::string& url, const std::string& path, long id) {
    return java([&](JNIEnv* env, jclass cls) {
        jmethodID m = env->GetStaticMethodID(cls, "fetch", "(Ljava/lang/String;Ljava/lang/String;J)I");
        jstring u = env->NewStringUTF(url.c_str()), p = env->NewStringUTF(path.c_str());
        int status = env->CallStaticIntMethod(cls, m, u, p, jlong(id));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            status = 0;
        }
        env->DeleteLocalRef(u);
        env->DeleteLocalRef(p);
        return status;
    });
}

// Files picked or opened, for the main thread (pickers answer on others).
std::mutex pickedMu;
struct Picked {
    std::string uri;
    bool audio;
};
std::vector<Picked> picked;

void pick(bool audio) {
    SDL_ShowOpenFileDialog(
        [](void* audio, const char* const* files, int) {
            if (!files || !files[0]) return;  // cancelled, or no picker
            std::lock_guard<std::mutex> lock(pickedMu);
            picked.push_back({files[0], audio != nullptr});
        },
        audio ? reinterpret_cast<void*>(1) : nullptr, window, nullptr, 0, nullptr, false);
}

// importUri copies a picked or opened file into the app's storage and
// opens it (a recording goes to the song that's open).
void importUri(const std::string& uri, bool audio) {
    size_t size = 0;
    void* data = SDL_LoadFile(uri.c_str(), &size);
    if (!data) {
        app->Say("Couldn't read that file", true);
        return;
    }
    std::string name = uri.rfind("content://", 0) == 0 ? displayName(uri) : fs::path(uri).filename().string();
    if (name.empty()) name = audio ? "recording.mp3" : "tab.gp";
    for (char& c : name)
        if (c == '/' || c == '\\') c = '_';
    audio = audio || fw::IsAudioFile(name);
    const std::string dir = audio ? recordingsDir() : tabsDir();
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string to = dir + "/" + name;
    {
        std::ofstream out(to, std::ios::binary);
        out.write(static_cast<const char*>(data), std::streamsize(size));
    }
    SDL_free(data);
    if (!audio) app->Rescan();
    app->Drop({to});
}

// --- the platform ---

class AndroidPlatform : public fw::Platform {
public:
    std::string ConfigDir() override { return base(); }
    // The app's own tabs, and its folder on shared storage
    // (Android/data/<app>/files/tabs), where tabs can be copied in from a
    // computer.
    std::vector<std::string> LibraryDirs() override {
        std::vector<std::string> dirs = {tabsDir()};
        if (const char* ext = SDL_GetAndroidExternalStoragePath()) {
            const std::string d = std::string(ext) + "/tabs";
            std::error_code ec;
            fs::create_directories(d, ec);
            dirs.push_back(d);
        }
        return dirs;
    }
    std::string FontFile(bool bold) override { return asset(bold ? "fonts/DejaVuSans-Bold.ttf" : "fonts/DejaVuSans.ttf"); }
    const std::vector<uint8_t>& HighwayFont() override {
        if (hf_.empty()) hf_ = assetBytes("fonts/ChakraPetch-Bold.ttf");
        return hf_;
    }
    const std::vector<uint8_t>& WemCodebooks() override {
        if (wb_.empty()) wb_ = assetBytes("res/packed_codebooks_aoTuV_603.bin");
        return wb_;
    }
    const std::vector<uint8_t>& SoundFont() override {
        if (sf_.empty()) sf_ = assetBytes("res/sonivox.sf2");
        return sf_;
    }
    void Minimise() override {}
    void ToggleMaximise() override {}
    bool Maximised() override { return true; }
    void Quit() override { running = false; }
    void SetTitle(const std::string&) override {}
    bool PickFile(std::string&) override {
        pick(false);
        return false;  // it comes back through the main loop
    }
    bool PicksLater() override { return true; }
    bool TouchFirst() override { return true; }
    bool CanPickAudio() override { return true; }
    bool PickAudio(std::string&) override {
        pick(true);
        return false;
    }
    bool WindowButtons() override { return false; }
    bool Folders() override { return false; }
    bool FullScreen() override { return true; }
    // Saving keeps the .gp in the app's storage, then asks where else to
    // put a copy (Android's save picker), since the app's own storage
    // can't be seen from outside it.
    void Saved(const std::string& path, const std::vector<uint8_t>& data) override {
        auto* copy = new std::vector<uint8_t>(data);
        SDL_ShowSaveFileDialog(
            [](void* p, const char* const* files, int) {
                std::unique_ptr<std::vector<uint8_t>> bytes(static_cast<std::vector<uint8_t>*>(p));
                if (!files || !files[0]) return;
                if (SDL_IOStream* io = SDL_IOFromFile(files[0], "wb")) {
                    SDL_WriteIO(io, bytes->data(), bytes->size());
                    SDL_CloseIO(io);
                }
            },
            copy, window, nullptr, 0, fs::path(path).filename().string().c_str());
    }
    void Fetch(const std::string& url, std::function<void(int, std::string)> done) override {
        std::thread([url, done] {
            const long id = nextFetch++;
            const std::string tmp = base() + "/fetch-" + std::to_string(id);
            const int status = fetch(url, tmp, id);
            std::string body;
            {
                std::ifstream in(tmp, std::ios::binary);
                body.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
            std::error_code ec;
            fs::remove(tmp, ec);
            done(status, std::move(body));
        }).detach();
    }
    void FetchFile(const std::string& url, const std::string& path, std::function<void(double)> progress, std::function<void(bool)> done) override {
        std::thread([url, path, progress, done] {
            const long id = nextFetch++;
            {
                std::lock_guard<std::mutex> lock(progressMu);
                progressOf[id] = progress;
            }
            const std::string part = path + ".part";
            const int status = fetch(url, part, id);
            {
                std::lock_guard<std::mutex> lock(progressMu);
                progressOf.erase(id);
            }
            std::error_code ec;
            if (status == 200) fs::rename(part, path, ec);
            else fs::remove(part, ec);
            done(status == 200 && !ec);
        }).detach();
    }
    std::string Demo() override {
        static const std::string d = asset("demo/" + demoName());
        return d;
    }
    fw::StartAt DemoStart() override {
        fw::StartAt at;
        const std::vector<uint8_t> bytes = assetBytes("res/demo-open.txt");
        std::string text(bytes.begin(), bytes.end());
        size_t at0 = 0;
        while (at0 < text.size()) {
            size_t end = text.find_first_of(" \n", at0);
            if (end == std::string::npos) end = text.size();
            const std::string w = text.substr(at0, end - at0);
            at0 = end + 1;
            const size_t eq = w.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = w.substr(0, eq), val = w.substr(eq + 1);
            if (key == "track") at.track = std::atoi(val.c_str());
            else if (key == "bar") at.bar = std::atoi(val.c_str());
            else if (key == "highway") at.highway = val == "lanes" ? 0 : val == "fretboard" ? 1 : val == "scroll" ? 2 : -1;
        }
        return at;
    }

private:
    // demoName is the demo song's file name, from the assets.
    static std::string demoName() {
        const std::vector<uint8_t> b = assetBytes("res/demo-name.txt");
        std::string s(b.begin(), b.end());
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        return s;
    }
    std::vector<uint8_t> hf_, wb_, sf_;
};

AndroidPlatform platform;

// pinch follows the fingers on the screen: two of them moving apart or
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
    app->Pinch(lastGap > 0 && gap > 0 ? gap / lastGap : 1, mid, true);
    lastGap = gap;
}

float pixelDensity() {
    int w = 0, h = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(window, &w, &h);
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    return w > 0 && pw > 0 ? float(pw) / float(w) : 1.0f;
}

}  // namespace

extern "C" JNIEXPORT void JNICALL Java_io_github_seventytwo_shredline_ShredlineActivity_nativeProgress(JNIEnv*, jclass, jlong id, jdouble done) {
    std::function<void(double)> f;
    {
        std::lock_guard<std::mutex> lock(progressMu);
        auto it = progressOf.find(long(id));
        if (it == progressOf.end()) return;
        f = it->second;
    }
    if (f) f(double(done));
}

int main(int, char**) {
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");  // Back is Escape, not quit
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight Portrait");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init: %s", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    window = SDL_CreateWindow("Shredline", 0, 0, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        SDL_Log("SDL_CreateWindow: %s", SDL_GetError());
        return 1;
    }
    SDL_GLContext gl = SDL_GL_CreateContext(window);
    SDL_GL_MakeCurrent(window, gl);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui_ImplSDL3_InitForOpenGL(window, gl);
    ImGui_ImplOpenGL3_Init("#version 300 es");
    present.Load(nullptr);

    std::error_code ec;
    fs::create_directories(tabsDir(), ec);
    app = std::make_unique<fw::App>(&platform);
    const float density = SDL_GetWindowDisplayScale(window);
    app->SetScale(density > 0 ? density : 1);
    if (const std::string opened = takeOpened(); !opened.empty()) importUri(opened, false);

    Uint64 last = SDL_GetTicksNS();
    double lastPoll = 0;
    while (running) {
        SDL_Event e;
        bool any = false;
        const float d = pixelDensity();
        while (SDL_PollEvent(&e)) {
            any = true;
            // ImGui works in pixels, as on the desktop (the app scales by
            // the screen's density): the mouse comes in points.
            if (e.type == SDL_EVENT_MOUSE_MOTION) e.motion.x *= d, e.motion.y *= d;
            if (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION || e.type == SDL_EVENT_FINGER_UP ||
                e.type == SDL_EVENT_FINGER_CANCELED)
                pinch(e);
            // Back is Escape: it closes what's open.
            if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && e.key.scancode == SDL_SCANCODE_AC_BACK) {
                io.AddKeyEvent(ImGuiKey_Escape, e.type == SDL_EVENT_KEY_DOWN);
                continue;
            }
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT) running = false;
            if (e.type == SDL_EVENT_WILL_ENTER_BACKGROUND || e.type == SDL_EVENT_DID_ENTER_BACKGROUND) {
                background = true;
                if (app) app->SaveSettings();
            }
            if (e.type == SDL_EVENT_DID_ENTER_FOREGROUND) background = false;
            if (e.type == SDL_EVENT_TERMINATING && app) app->SaveSettings();
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) importUri(e.drop.data, false);
        }
        {
            std::vector<Picked> got;
            {
                std::lock_guard<std::mutex> lock(pickedMu);
                got.swap(picked);
            }
            for (const Picked& p : got) importUri(p.uri, p.audio);
            if (!got.empty()) any = true;
        }
        const double now = double(SDL_GetTicksNS()) / 1e9;
        if (now - lastPoll > 0.5) {
            // Opened from another app while running.
            lastPoll = now;
            if (const std::string opened = takeOpened(); !opened.empty()) {
                importUri(opened, false);
                any = true;
            }
        }
        if (background) {
            SDL_WaitEventTimeout(nullptr, 250);
            continue;
        }
        if (!any && !app->Animating()) SDL_WaitEventTimeout(nullptr, 250);
        Uint64 t = SDL_GetTicksNS();
        app->Advance(double(t - last) / 1e9);
        last = t;
        const float scale = SDL_GetWindowDisplayScale(window);
        if (scale > 0 && std::abs(scale - app->Scale()) > 0.01f) app->SetScale(scale);
        if (app->FontsDirty()) {
            app->ReloadFonts();
            ImGui_ImplOpenGL3_DestroyFontsTexture();
            ImGui_ImplOpenGL3_CreateFontsTexture();
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        io.DisplaySize = ImVec2(float(pw), float(ph));
        io.DisplayFramebufferScale = ImVec2(1, 1);
        ImGui::NewFrame();
        app->Frame();
        ImGui::Render();
        const ImVec4& bg = app->Background();
        glViewport(0, 0, pw, ph);
        present.Begin(pw, ph);
        glClearColor(bg.x, bg.y, bg.z, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        present.End();
        SDL_GL_SwapWindow(window);
    }
    if (app) app->SaveSettings();
    app.reset();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
