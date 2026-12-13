// See phone.h. Windows takes a phone's sound (Bluetooth A2DP) while a program keeps an AudioPlaybackConnection open; it
// then plays it, and is said to have it as a recording device too ("... A2DP SNK"), which is what is read here.
// This PC's music: Windows gives what one program plays (process loopback).
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <endpointvolume.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Media.Audio.h>
#include <winrt/Windows.Media.Control.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "phone.h"
#include "phone_rules.h"

#pragma comment(lib, "mmdevapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "runtimeobject.lib")

namespace phone {
namespace {

using winrt::com_ptr;
using namespace winrt::Windows::Media::Audio;
using namespace winrt::Windows::Media::Control;
using winrt::Windows::Devices::Enumeration::DeviceInformation;
using Frame = std::function<void(const int16_t*, uint64_t)>;

constexpr int kRate = 48000, kFrame = 960;
const PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

std::shared_ptr<std::atomic<bool>> g_run;  // the thread's that runs now; an older one may still be ending
enum class Playback { OnFoot, Radio, Playing };
std::atomic<Playback> g_playback{Playback::OnFoot};
std::atomic<uint64_t> g_alive{0};
constexpr uint64_t kAliveMs = 10000;
bool there() { return g_alive.load() + kAliveMs > GetTickCount64(); }
std::atomic<int> g_state{OFF};
std::mutex g_one;  // one thread at a time has the phone

// Only the currently captured program accepts commands. Never carry a skip
// into the next program, a new source or a different playback mode.
std::mutex g_controls;
std::deque<Command> g_requests;
std::string g_notice;
bool g_accepting = false;

void clearControls() {
    g_accepting = false;
    g_requests.clear();
    g_notice.clear();
}

std::string utf8(const wchar_t* w) {
    int n = w ? WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr) : 0;
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}
std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

// The recording device whose name has `part` in it. `all`: every one there is, for the log.
com_ptr<IMMDevice> recording(const std::string& part, std::string& name, std::string& all) {
    com_ptr<IMMDeviceEnumerator> en;
    winrt::check_hresult(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(en.put())));
    com_ptr<IMMDeviceCollection> list;
    winrt::check_hresult(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, list.put()));
    UINT n = 0;
    list->GetCount(&n);
    com_ptr<IMMDevice> found;
    for (UINT i = 0; i < n; ++i) {
        com_ptr<IMMDevice> d;
        com_ptr<IPropertyStore> ps;
        if (FAILED(list->Item(i, d.put())) || FAILED(d->OpenPropertyStore(STGM_READ, ps.put()))) continue;
        PROPVARIANT v;
        PropVariantInit(&v);
        std::string is;
        if (SUCCEEDED(ps->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR) is = utf8(v.pwszVal);
        PropVariantClear(&v);
        all += (all.empty() ? "\"" : ", \"") + is + "\"";
        if (!found && lower(is).find(part) != std::string::npos) found = d, name = is;
    }
    return found;
}

// ---- this PC's music -------------------------------------------------------------------------------------------------
std::string exeOf(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return "";
    wchar_t path[1024];
    DWORD n = 1024;
    bool ok = QueryFullProcessImageNameW(h, 0, path, &n) != 0;
    CloseHandle(h);
    if (!ok) return "";
    std::string s = lower(utf8(path));
    s = s.substr(s.find_last_of('\\') + 1);
    return s.size() > 4 && s.ends_with(".exe") ? s.substr(0, s.size() - 4) : s;
}
struct Playing {
    DWORD pid = 0;
    std::string exe, media;
    com_ptr<IAudioSessionControl2> audio;
};
// The music program that makes sound now: `keep` if it still does, else the one first by phonerules::rank. `which`: only that one.
Playing playing(const std::string& which, bool browsers, DWORD keep, bool* browserPlaying = nullptr) {
    com_ptr<IMMDeviceEnumerator> en;
    winrt::check_hresult(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(en.put())));
    com_ptr<IMMDeviceCollection> list;
    winrt::check_hresult(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, list.put()));
    UINT n = 0;
    list->GetCount(&n);
    Playing best;
    int bestAt = phonerules::kNever;
    for (UINT i = 0; i < n; ++i) {
        com_ptr<IMMDevice> d;
        com_ptr<IAudioSessionManager2> man;
        com_ptr<IAudioSessionEnumerator> all;
        if (FAILED(list->Item(i, d.put())) || FAILED(d->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, man.put_void())) ||
            FAILED(man->GetSessionEnumerator(all.put()))) continue;
        int k = 0;
        all->GetCount(&k);
        for (int j = 0; j < k; ++j) {
            com_ptr<IAudioSessionControl> c;
            AudioSessionState st = AudioSessionStateInactive;
            DWORD pid = 0;
            if (FAILED(all->GetSession(j, c.put())) || FAILED(c->GetState(&st)) || st != AudioSessionStateActive) continue;
            auto c2 = c.try_as<IAudioSessionControl2>();
            if (!c2 || FAILED(c2->GetProcessId(&pid)) || !pid || pid == GetCurrentProcessId()) continue;
            std::string exe = exeOf(pid);
            if (browserPlaying && phonerules::rank(exe, "", true) < phonerules::kNever &&
                phonerules::rank(exe, "", false) == phonerules::kNever) *browserPlaying = true;
            int at = phonerules::rank(exe, which, browsers);
            if (at < phonerules::kNever && pid == keep) at = -1;
            if (at < bestAt) {
                bestAt = at;
                best = {pid, exe, phonerules::mediaOf(exe), c2};
            }
        }
    }
    return best;
}

struct Ready : winrt::implements<Ready, IActivateAudioInterfaceCompletionHandler> {
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Ready() { CloseHandle(done); }
    HRESULT __stdcall ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) noexcept override {
        SetEvent(done);
        return S_OK;
    }
};
// What process `pid` and those it started play.
com_ptr<IAudioClient> soundOf(DWORD pid) {
    AUDIOCLIENT_ACTIVATION_PARAMS a{};
    a.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    a.ProcessLoopbackParams.TargetProcessId = pid;
    a.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    PROPVARIANT v{};
    v.vt = VT_BLOB;
    v.blob.cbSize = sizeof a;
    v.blob.pBlobData = reinterpret_cast<BYTE*>(&a);
    auto ready = winrt::make_self<Ready>();
    com_ptr<IActivateAudioInterfaceAsyncOperation> op;
    winrt::check_hresult(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &v, ready.get(), op.put()));
    if (WaitForSingleObject(ready->done, 5000) != WAIT_OBJECT_0) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    HRESULT hr = E_FAIL;
    com_ptr<::IUnknown> got;
    winrt::check_hresult(op->GetActivateResult(&hr, got.put()));
    winrt::check_hresult(hr);
    return got.as<IAudioClient>();
}
using Session = GlobalSystemMediaTransportControlsSession;
using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;

// Never fall back to Windows' current session. A different app might have
// taken focus. Prefer a unique playing tab to paused tabs of the same app.
Session sessionFor(const std::string& media) {
    Session active{nullptr}, paused{nullptr};
    int pausedCount = 0;
    for (auto const& s : GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get().GetSessions()) {
        if (!phonerules::matchesApp(lower(winrt::to_string(s.SourceAppUserModelId())), media)) continue;
        auto status = s.GetPlaybackInfo().PlaybackStatus();
        if (status == Status::Playing) {
            if (active) return nullptr;
            active = s;
        } else if (status == Status::Paused) {
            paused = s;
            ++pausedCount;
        }
    }
    if (active) return active;
    return pausedCount == 1 ? paused : Session{nullptr};
}

phonerules::Told control(const std::string& media, bool play) {
    using phonerules::Told;
    try {
        auto s = sessionFor(media);
        if (!s) return Told::FAILED;
        auto status = s.GetPlaybackInfo().PlaybackStatus();
        if (status == Status::Changing || status == Status::Opened) return Told::FAILED;
        if (status != (play ? Status::Paused : Status::Playing)) return Told::NOTHING;
        return (play ? s.TryPlayAsync() : s.TryPauseAsync()).get() ? Told::DONE : Told::FAILED;
    } catch (winrt::hresult_error const&) {
        return Told::FAILED;
    }
}

std::string commandResult(const Session& s, Command command) {
    using namespace phonerules;
    Song song = Song::None;
    if (s) {
        auto status = s.GetPlaybackInfo().PlaybackStatus();
        if (status == Status::Playing) song = Song::Playing;
        if (status == Status::Paused) song = Song::Paused;
    }
    switch (action(command, song, g_playback.load() == Playback::Playing)) {
    case Action::Play: return s.TryPlayAsync().get() ? "Playing" : "Play unavailable";
    case Action::Pause: return s.TryPauseAsync().get() ? "Paused" : "Pause unavailable";
    case Action::Next: return s.TrySkipNextAsync().get() ? "Next song" : "Next unavailable";
    case Action::Previous: return s.TrySkipPreviousAsync().get() ? "Previous song" : "Previous unavailable";
    default: return "No controllable song";
    }
}

struct PlayerControls {
    const Playing& app;
    const std::atomic<bool>& run;
    uint64_t checkAt = 0;
    std::string lastSong;

    ~PlayerControls() {
        std::lock_guard<std::mutex> lock(g_controls);
        clearControls();
    }

    void step() {
        if (g_playback.load() != Playback::Playing) return;
        std::optional<Command> command;
        uint64_t now = GetTickCount64();
        {
            std::lock_guard<std::mutex> lock(g_controls);
            if (!run.load()) return;
            g_accepting = true;
            if (!g_requests.empty()) {
                command = g_requests.front();
                g_requests.pop_front();
            } else if (now < checkAt) return;
        }
        checkAt = now + (command ? 400 : 1500);
        std::string notice;
        try {
            auto s = sessionFor(app.media);
            if (!run.load() || g_playback.load() != Playback::Playing || exeOf(app.pid) != app.exe) return;
            if (command) {
                notice = commandResult(s, *command);
            } else if (s && s.GetPlaybackInfo().PlaybackStatus() == Status::Playing) {
                auto props = s.TryGetMediaPropertiesAsync().get();
                auto title = winrt::to_string(props.Title());
                auto artist = winrt::to_string(props.Artist());
                if (title.empty()) return;
                std::string song = artist.empty() ? title : title + " - " + artist;
                if (song == lastSong) return;
                lastSong = song;
                notice = song;
            }
        } catch (winrt::hresult_error const&) {
            if (command) notice = "Media controls unavailable";
        }
        if (notice.empty()) return;
        std::lock_guard<std::mutex> lock(g_controls);
        if (run.load() && g_playback.load() == Playback::Playing) g_notice = std::move(notice);
    }
};

// Limit a fallback mute to the program's own audio session. Phone capture
// uses its recording endpoint. Both remember only mutes made by this mod.
template <typename Volume>
phonerules::Device muteDevice(const std::string& name, com_ptr<Volume> vol) {
    if (name.empty()) vol = nullptr;  // not to be known again: never muted
    return {name,
            [vol](bool& is) {
                BOOL m = FALSE;
                bool ok = vol && SUCCEEDED(vol->GetMute(&m));
                is = m != FALSE;
                return ok;
            },
            [vol](bool on) { return vol && SUCCEEDED(vol->SetMute(on, nullptr)); }};
}

phonerules::Device endpoint(const com_ptr<IMMDevice>& d) {
    com_ptr<IAudioEndpointVolume> vol;
    if (FAILED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, vol.put_void()))) vol = nullptr;
    wchar_t* id = nullptr;
    std::string name;
    if (SUCCEEDED(d->GetId(&id))) name = utf8(id);
    CoTaskMemFree(id);
    return muteDevice(name, vol);
}

phonerules::Device appVolume(const Playing& app) {
    wchar_t* id = nullptr;
    std::string name;
    if (SUCCEEDED(app.audio->GetSessionIdentifier(&id)) && id && *id) name = "app:" + utf8(id);
    CoTaskMemFree(id);
    return muteDevice(name, app.audio.try_as<ISimpleAudioVolume>());
}

struct ReleaseMute {
    phonerules::Mute& mute;
    void (*log)(const char*);
    ~ReleaseMute() {
        if (!mute.release([] { Sleep(500); })) log("music: Windows refused unmute, will retry on next use");
    }
};

// ---- both ------------------------------------------------------------------------------------------------------------
// Reads `client` until `on` says no more or it goes away. `silenced`: told when that begins and ends,
// again each second while it answers false.
void read(const com_ptr<IAudioClient>& client, DWORD flags, const Frame& frame, const std::function<bool()>& on,
          const std::function<bool(bool)>& silenced) {
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 2;
    f.nSamplesPerSec = kRate;
    f.wBitsPerSample = 16;
    f.nBlockAlign = 4;
    f.nAvgBytesPerSec = kRate * 4;
    flags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    winrt::check_hresult(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 2000000, 0, &f, nullptr));  // 200 ms
    com_ptr<IAudioCaptureClient> cap;
    winrt::check_hresult(client->GetService(IID_PPV_ARGS(cap.put())));
    // However this ends, the music is left to be heard.
    struct Loud {
        const std::function<bool(bool)>& f;
        ~Loud() { f(false); }
    } loud{silenced};
    winrt::check_hresult(client->Start());
    std::vector<int16_t> have;
    phonerules::Carry carry;
    // A PC app started on foot stays under the player's control until it
    // plays in the car or the car radio takes priority. Phones always mute.
    bool managePlayback = !(flags & AUDCLNT_STREAMFLAGS_LOOPBACK);
    while (on()) {
        Playback playback = g_playback.load();
        bool want = playback != Playback::Playing;
        if (playback != Playback::OnFoot) managePlayback = true;
        carry.step(want && managePlayback, GetTickCount64(), silenced);
        Sleep(8);
        for (;;) {
            UINT32 n = 0;
            winrt::check_hresult(cap->GetNextPacketSize(&n));
            if (!n) break;
            BYTE* data = nullptr;
            DWORD is = 0;
            winrt::check_hresult(cap->GetBuffer(&data, &n, &is, nullptr, nullptr));
            size_t at = have.size();
            have.resize(at + 2 * static_cast<size_t>(n));
            if (n && !(is & AUDCLNT_BUFFERFLAGS_SILENT)) std::memcpy(&have[at], data, 4 * static_cast<size_t>(n));
            winrt::check_hresult(cap->ReleaseBuffer(n));
        }
        size_t used = 0;
        for (; have.size() - used >= 2 * kFrame; used += 2 * kFrame)
            if (!want) frame(&have[used], GetTickCount64());
        have.erase(have.begin(), have.begin() + static_cast<ptrdiff_t>(used));
    }
    client->Stop();
}

struct Com {
    Com() { winrt::init_apartment(); }
    ~Com() {
        winrt::clear_factory_cache();
        winrt::uninit_apartment();
    }
};

void loop(std::shared_ptr<std::atomic<bool>> run, Source from, const Frame& give, void (*log)(const char*), std::string which) {
    Com com;
    const Frame frame = [&](const int16_t* s, uint64_t t) {
        if (run->load()) give(s, t);
    };
    which = lower(which);
    if (from != PHONE && which.ends_with(".exe")) which.resize(which.size() - 4);
    auto pause = [&](int ms) {
        for (int i = 0; i < ms && run->load(); i += 50) Sleep(50);
    };
    std::string last;
    auto say = [&](const std::string& s) {
        if (s != last) log(((from == PHONE ? "phone: " : "pc music: ") + s).c_str());  // once, not at every try
        last = s;
    };
    while (run->load()) {
        g_state = LOOKING;
        if (!there()) {
            pause(500);
            continue;
        }
        try {
            if (from != PHONE) {
                bool browserPlaying = false;
                Playing now = playing(which, from == PC_BROWSER, 0, &browserPlaying);
                if (!now.pid) {
                    say(from == PC_BROWSER ? "no music program or browser plays anything" : "no music program plays anything (a browser is not one)");
                    g_state = from == PC && browserPlaying ? BROWSER_ONLY : NOTHING;
                    pause(1000);
                    continue;
                }
                auto client = soundOf(now.pid);
                say("\"" + now.exe + "\" plays: that is what the car hears");
                g_state = READY;
                uint64_t look = GetTickCount64() + 2000;
                phonerules::Pause held;
                phonerules::Mute fallback(appVolume(now), std::filesystem::temp_directory_path());
                ReleaseMute release{fallback, log};
                PlayerControls controls{now, *run};
                read(client, AUDCLNT_STREAMFLAGS_LOOPBACK, frame,
                     [&] {
                         if (!run->load() || !there()) return false;
                         controls.step();
                         if (GetTickCount64() < look) return true;
                         look = GetTickCount64() + 2000;
                         if (exeOf(now.pid) != now.exe) return false;  // closed (its number may be another's by now)
                         if (g_playback.load() != Playback::Playing) return true;
                         Playing p = playing(which, from == PC_BROWSER, now.pid);
                         return !p.pid || p.pid == now.pid;            // another one plays, and this one does not
                     },
                     [&](bool silent) {
                         bool was = held.ours();
                         bool ok = held.set(silent, [&](bool play) { return control(now.media, play); });
                         if (!silent && !fallback.set(false)) return false;
                         if (!ok) {
                             if (silent && fallback.set(true)) {
                                 say("muted " + now.exe + " while waiting for pause");
                                 return false;
                             }
                             say(std::string(silent ? "cannot pause " : "cannot resume ") + now.exe + ", retrying");
                             return false;
                         }
                         if (was != held.ours()) say(std::string(silent ? "paused " : "resumed ") + now.exe);
                         return true;
                     });
                continue;
            }
            AudioPlaybackConnection conn{nullptr};
            std::string who = which, part = which;
            if (which.empty()) {
                // The first paired phone that lets us in.
                auto found = DeviceInformation::FindAllAsync(AudioPlaybackConnection::GetDeviceSelector()).get();
                bool any = false;
                for (auto const& d : found) {
                    std::string n = winrt::to_string(d.Name());
                    any = true;
                    auto c = AudioPlaybackConnection::TryCreateFromId(d.Id());
                    if (!c) continue;
                    c.Start();
                    auto r = c.Open();
                    if (r.Status() == AudioPlaybackConnectionOpenResultStatus::Success) {
                        conn = c, who = n;
                        break;
                    }
                    say(n + " did not connect (status " + std::to_string(static_cast<int>(r.Status())) + ")");
                    c.Close();
                }
                if (!conn) {
                    if (!any) say("no phone is paired with this PC (Windows Settings, Bluetooth)");
                    g_state = NOTHING;
                    pause(5000);
                    continue;
                }
                part = "a2dp";
            }
            com_ptr<IMMDevice> d;
            std::string name, all;
            for (int i = 0; i < 10 && !d && run->load(); ++i) {  // it comes a moment after the phone
                if (i) pause(500);
                all.clear();
                d = recording(part, name, all);
            }
            if (!d) {
                say(who + " is connected, but Windows has no recording device for it. There are: " + (all.empty() ? "none" : all));
                g_state = NO_SOUND;
                pause(15000);
                if (conn) conn.Close();
                continue;
            }
            say(who + " is connected, read from \"" + name + "\"");
            g_state = READY;
            com_ptr<IAudioClient> client;
            winrt::check_hresult(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.put_void()));
            phonerules::Mute mute(endpoint(d), std::filesystem::temp_directory_path());
            if (mute.theirs()) say("\"" + name + "\" is muted in Windows' sound settings: nothing is heard until that is undone");
            // However the reading ends, and while the phone is still there.
            {
                ReleaseMute release{mute, log};
                read(client, 0, frame,
                     [&] { return run->load() && there() && (!conn || conn.State() == AudioPlaybackConnectionState::Opened); },
                     [&](bool silent) {
                         bool ok = mute.set(silent);
                         if (mute.unsaved()) say("not muted out of the car: the temp folder cannot be written, and a crash would leave it muted");
                         return ok;
                     });
            }
            if (conn) conn.Close();
            say(who + " is gone");
        } catch (winrt::hresult_error const& e) {
            char code[32];
            snprintf(code, sizeof code, " (0x%08X)", static_cast<unsigned>(e.code().value));
            say("failed: " + winrt::to_string(e.message()) + code);
            g_state = NO_SOUND;
        } catch (std::exception const& e) {
            say(std::string("failed: ") + e.what());
            g_state = NO_SOUND;
        }
        pause(3000);
    }
}

// The thread. Nothing it meets may take the game down.
void run(std::shared_ptr<std::atomic<bool>> on, Source from, Frame frame, void (*log)(const char*), std::string which) {
    std::lock_guard<std::mutex> one(g_one);
    try {
        loop(on, from, frame, log, which);
    } catch (winrt::hresult_error const& e) {
        char line[64];
        snprintf(line, sizeof line, "phone: Windows would not start it (0x%08X)", static_cast<unsigned>(e.code().value));
        log(line);
    } catch (...) {
        log("phone: it ended by an error");
    }
    g_state = OFF;
}

}  // namespace

void start(Source from, Frame frame, void (*log)(const char*), const std::string& which) {
    if (g_run || from == NONE) return;
    // The thread runs this module's code: from here the module stays until the program ends, whoever lets go of it.
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&start), &self))
        return log("phone: not started: the module would not stay loaded");
    alive();
    g_run = std::make_shared<std::atomic<bool>>(true);
    g_state = LOOKING;
    std::thread(run, g_run, from, std::move(frame), log, which).detach();
}
void stop() {
    if (!g_run) return;
    *g_run = false;
    g_run = nullptr;
    std::lock_guard<std::mutex> lock(g_controls);
    clearControls();
}
void alive() { g_alive = GetTickCount64(); }
void silence(bool on, bool radio) {
    g_playback = radio ? Playback::Radio : on ? Playback::OnFoot : Playback::Playing;
    if (on || radio) {
        std::lock_guard<std::mutex> lock(g_controls);
        clearControls();
    }
}
bool request(Command command) {
    std::lock_guard<std::mutex> lock(g_controls);
    if (!g_accepting || g_playback.load() != Playback::Playing || g_requests.size() >= 8) return false;
    g_requests.push_back(command);
    return true;
}
std::string takeNotice() {
    std::lock_guard<std::mutex> lock(g_controls);
    return std::exchange(g_notice, {});
}
State state() { return static_cast<State>(g_state.load()); }

}  // namespace phone
