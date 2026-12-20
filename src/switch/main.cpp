// NXCloud Gaming: Xbox Cloud Gaming for the Nintendo Switch.
//
// SDL2 frontend: splash -> device-code sign-in -> game library grid with box
// art and search -> native WebRTC streaming (see src/switch/stream/).

#include <SDL2/SDL.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <sys/stat.h>
#include <unistd.h>  // rmdir: removing an account's directory

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

#include "../../vendor/json.hpp"
#include "../core/achievements.hpp"
#include "../core/auth.hpp"
#include "../core/browse.hpp"
#include "../core/catalog.hpp"
#include "../core/data_dir.hpp"
#include "../core/i18n.hpp"
#include "../core/mouse_aim.hpp"
#include "../core/pad_map.hpp"
#include "../core/picture_look.hpp"
#include "../core/play_log.hpp"
#include "../core/update_check.hpp"
#include "../core/xcloud_protocol.hpp"
#include "captures.hpp"
#include "cloud_info.hpp"
#include "covers.hpp"
#include "gfx.hpp"
#include "loading.hpp"
#include "layer.hpp"
#include "names.hpp"
#include "play_companion.hpp"
#include "play_overlay.hpp"
#include "pointer.hpp"
#include "qr.hpp"
#include "skin.hpp"
#include "store_pages.hpp"

#ifdef GNX_NATIVE_STREAM
#include "stream/engine.hpp"
#endif

using nlohmann::json;
using namespace gnx;

namespace {

std::string data_path(const char* leaf) {
    return data_dir() + "/" + leaf;
}

// ---- Accounts -------------------------------------------------------------
// More than one person can use the same console, so each signed-in account
// owns a directory under users/ holding its tokens and its cached library:
//   sdmc:/switch/nxcloud-gaming/users/<id>/{tokens,games,consoles,favorites,history,
//                                     browse}.json
// Device-wide state (settings, box art, logs) stays at the root, so switching
// accounts keeps the console's own preferences and never re-downloads covers.
// users.json is the registry: the known accounts plus which one is active.
struct Account {
    std::string id;        // directory name ("u1", "u2", ...)
    std::string gamertag;  // label for the picker; filled in after sign-in
};

std::vector<Account> g_accounts;
std::string g_active_account = "u1";
// Non-empty while the sign-in screen is showing because we switched to an
// account that has no saved login: the account to fall back to if the user
// backs out. Empty means sign-in is the app's own entry point.
std::string g_signin_return_account;

std::string account_dir(const std::string& id) {
    return data_dir() + "/users/" + id;
}

// Path to a file owned by the active account (vs. data_path = device-wide).
std::string user_path(const char* leaf) {
    return account_dir(g_active_account) + "/" + leaf;
}

// Files that belong to an account rather than to the console.
const char* const kAccountFiles[] = {"tokens.json", "games.json",
                                     "consoles.json", "favorites.json",
                                     "history.json", "browse.json",
                                     "playtime.json", "filters.json",
                                     "news.json", "game-settings.json",
                                     "pinned.json"};

void make_account_dir(const std::string& id) {
    mkdir((data_dir() + "/users").c_str(), 0755);
    mkdir(account_dir(id).c_str(), 0755);
}

// Has this account ever completed a sign-in (i.e. is there a token store)?
bool account_has_login(const std::string& id) {
    std::ifstream token(account_dir(id) + "/tokens.json");
    return static_cast<bool>(token);
}

bool account_exists(const std::string& id) {
    for (const Account& account : g_accounts)
        if (account.id == id) return true;
    return false;
}

void save_accounts() {
    json users = json::array();
    for (const Account& account : g_accounts)
        users.push_back({{"id", account.id}, {"gamertag", account.gamertag}});
    std::ofstream out(data_path("users.json"), std::ios::trunc);
    out << json{{"active", g_active_account}, {"users", users}}.dump(2);
}

std::string next_account_id() {
    for (int n = 1;; ++n) {
        std::string id = "u" + std::to_string(n);
        bool taken = false;
        for (const Account& account : g_accounts)
            taken = taken || account.id == id;
        if (!taken) return id;
    }
}

// Load the registry. On an install from before accounts existed, adopt the
// root-level files as the first account, so an existing user keeps their
// sign-in, library and favorites without noticing the change.
void load_accounts() {
    std::ifstream in(data_path("users.json"));
    json data = json::parse(in, nullptr, false);
    if (!data.is_discarded() && data.contains("users")) {
        for (const json& entry : data["users"]) {
            Account account;
            account.id = entry.value("id", "");
            account.gamertag = entry.value("gamertag", "");
            if (!account.id.empty()) g_accounts.push_back(std::move(account));
        }
        g_active_account = data.value("active", "");
    }
    if (g_accounts.empty()) {
        g_accounts.push_back({"u1", ""});
        g_active_account = "u1";
        make_account_dir("u1");
        for (const char* leaf : kAccountFiles)
            std::rename(data_path(leaf).c_str(),
                        (account_dir("u1") + "/" + leaf).c_str());
        save_accounts();
    }
    // A registry pointing at a removed account would leave nothing loadable.
    bool active_exists = false;
    for (const Account& account : g_accounts)
        active_exists = active_exists || account.id == g_active_account;
    if (!active_exists) g_active_account = g_accounts.front().id;
    // An account added but never signed into has nothing to load, and landing
    // on the sign-in screen at startup hides the accounts that do work (the
    // picker is two menus deep from there). Start on a signed-in account if
    // the console has one.
    if (!account_has_login(g_active_account)) {
        for (const Account& account : g_accounts) {
            if (account_has_login(account.id)) {
                g_active_account = account.id;
                break;
            }
        }
    }
    make_account_dir(g_active_account);
}

// Drop an account from the console: its files, its directory and its registry
// entry. The caller decides which account becomes active afterwards.
void remove_account(const std::string& id) {
    for (const char* leaf : kAccountFiles)
        std::remove((account_dir(id) + "/" + leaf).c_str());
    rmdir(account_dir(id).c_str());  // empty now; fails harmlessly if not
    g_accounts.erase(std::remove_if(g_accounts.begin(), g_accounts.end(),
                                    [&id](const Account& account) {
                                        return account.id == id;
                                    }),
                     g_accounts.end());
    save_accounts();
}

// Remember the gamertag so the picker can label accounts by name.
void remember_gamertag(const std::string& gamertag) {
    if (gamertag.empty()) return;
    for (Account& account : g_accounts) {
        if (account.id == g_active_account && account.gamertag != gamertag) {
            account.gamertag = gamertag;
            save_accounts();
        }
    }
}

// ---- Switch joystick button indices (libnx SDL2 port) ---------------------
enum JoyButton {
    kBtnA = 0, kBtnB = 1, kBtnX = 2, kBtnY = 3,
    kBtnLStick = 4, kBtnRStick = 5,
    kBtnL = 6, kBtnR = 7, kBtnZL = 8, kBtnZR = 9,
    kBtnPlus = 10, kBtnMinus = 11,
    kBtnLeft = 12, kBtnUp = 13, kBtnRight = 14, kBtnDown = 15,
};

enum class Scene {
    Splash, SignIn, LoadingLibrary, Library, Filters, Detail, SourcePicker,
    Settings, Buttons, Accounts, Servers, Styles, Look, Stream, Fatal
};

enum class LibraryTab { All, Browse, Favorites, History, Consoles };
constexpr int kTabCount = 5;  // Consoles only shows with a linked console
constexpr int kHistoryMax = 30;  // recently-played games kept

#ifdef __SWITCH__
// HD-rumble driven straight through libnx. We can't use SDL_JoystickRumble: the
// devkitPro SDL port only initializes vibration handles for HidNpadIdType_No1
// (player 1), never HidNpadIdType_Handheld -- so in handheld mode the send goes
// to a slot with no motor and nothing happens. We instead init both targets
// (two actuators each: left + right) and send to whichever npad is active.
// Unlike SDL, libnx vibration is set-and-hold, so we stop it ourselves once the
// server report's duration elapses (tick()).
struct SwitchRumble {
    HidVibrationDeviceHandle handheld_[2] = {};
    HidVibrationDeviceHandle player1_[2] = {};
    bool ready_ = false;
    bool active_ = false;
    Uint32 expiry_ = 0;

    void init() {
        Result r1 = hidInitializeVibrationDevices(
            handheld_, 2, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld);
        Result r2 = hidInitializeVibrationDevices(
            player1_, 2, HidNpadIdType_No1, HidNpadStyleSet_NpadFullCtrl);
        ready_ = R_SUCCEEDED(r1) && R_SUCCEEDED(r2);
    }

    // Handheld mode -> built-in rails; otherwise the player-1 controller.
    const HidVibrationDeviceHandle* target() const {
        if (hidGetNpadStyleSet(HidNpadIdType_Handheld) &
            HidNpadStyleTag_NpadHandheld)
            return handheld_;
        return player1_;
    }

    void send(float low, float high) {
        auto clamp01 = [](float v) { return v < 0 ? 0.f : (v > 1 ? 1.f : v); };
        HidVibrationValue v[2];
        v[0].amp_low = clamp01(low);
        v[0].freq_low = 160.0f;     // HD-rumble low-band centre
        v[0].amp_high = clamp01(high);
        v[0].freq_high = 320.0f;    // HD-rumble high-band centre
        v[1] = v[0];                // both actuators together
        hidSendVibrationValues(target(), v, 2);
    }

    // Start a burst scaled by the user's intensity gain; auto-stops after
    // duration_ms (floored so a 0-length report is still felt, and the server
    // re-sends to sustain longer effects). The high band gets an extra trim --
    // it is inherently louder/harsher and is what you hear humming.
    void play(float low, float high, float gain, Uint32 duration_ms,
              Uint32 now) {
        if (!ready_) return;
        float lo = low * gain;
        float hi = high * gain * 0.75f;
        send(lo, hi);
        active_ = lo > 0.0f || hi > 0.0f;
        expiry_ = now + (duration_ms ? duration_ms : 150);
    }

    void tick(Uint32 now) {
        if (ready_ && active_ && static_cast<Sint32>(now - expiry_) >= 0) {
            send(0.0f, 0.0f);
            active_ = false;
        }
    }

    void stop() {
        if (ready_) send(0.0f, 0.0f);
        active_ = false;
    }
};
#endif

struct Settings {
    int quality = 2;    // 0=720p, 1=1080p, 2=1080p HQ, 3=1440p (Switch 2)
    int mapping = 0;    // 0=positional, 1=match labels
    int vibration = 2;  // rumble intensity: 0=Off, 1=Low, 2=Medium, 3=High
    int region = 0;     // region-bypass IP: 0=Off, else index into kRegion*
    int language = 0;   // index into kLanguage* (0 = English US)
    int source = 0;     // 0=ask every time, 1=xCloud, 2=your Xbox
    float volume = 1.0f;  // output gain for streamed audio (0.5-4.0); tune in settings.json
    // Smooth video pacing: steadier motion for about one source frame of
    // extra latency ("Video pacing" row / "smooth" in settings.json).
    bool smooth = false;
    int sharpness = 0;  // luma sharpening: 0=Off, 1=Low, 2=Medium, 3=High
    int upscale = 0;    // index into kUpscaleLines (Switch 2)
    int debug_hud = 0;  // 0=off, 1=on: on-screen debug overlay while streaming
    int deadzone = 0;   // stick deadzone: index into kDeadzoneLabels/Values
    int nexus = 0;      // Xbox guide button combo: index into kNexusLabels
    bool players = true;  // controllers 2 to 4 play too
    bool touch = false;   // touches reach the game
    int ui_language = -1;  // of the menus: -1 = the console's, else kUiLanguage*
    std::string buttons;   // the ones changed by hand: see button_map_text()
    int invert_left = 0, invert_right = 0;  // sticks: index into kInvertLabels
    int curve = 2;         // of the sticks: index into kCurveLabels/Values
    int gyro = 0;          // aiming by moving: index into kGyroLabels
    int gyro_speed = 2;    // index into kGyroSpeedLabels/Values
    int gyro_invert = 0;   // index into kInvertLabels
    int mouse = 0;         // the Joy-Con 2 as one in games: kMouseLabels
    int mouse_speed = 2;   // index into kGyroSpeedLabels, kMouseSpeedValues
    std::string server;    // Xbox's, by its name; "": the one it chooses
    int upscale_style = 0;  // index into kUpscaleStyleLabels (Switch 2)
    bool link_notice = true;  // say when the connection is poor
    bool pointer = true;      // the Joy-Con 2 as a mouse in the menus
    bool swap_sticks = false;  // each one does what the other would
    PictureLook look;          // the video's colours
    bool panel = false;        // the game smaller, with things around it
    // Small things over the game, each on its own
    bool show_clock = false, show_battery = false, show_time = false;
    bool show_link = false, show_data = false, show_pinned = true;
    int widget_corner = 0;     // index into kCornerLabels
    int widget_strength = 1;   // index into kStrengthLabels
    bool won_notice = true;    // say when an achievement is unlocked
    bool clips = false;        // the last half minute is kept, to be saved
    bool quick_start = true;   // offer the last game when the app opens
    bool tips = true;          // nobody has found the shortcuts yet
    // Some can be others when played on the console's own screen: the ones that
    // are, as in settings.json. Only while `split`.
    bool split = false;
    json handheld = json::object();
};

constexpr int kLanguageCount = 30;
constexpr int kVibrationLevels = 4;
constexpr int kDeadzoneLevels = 5;
constexpr int kNexusModes = 4;
constexpr int kUpscaleLevels = 4;
constexpr int kInvertModes = 4;
constexpr int kCurves = 5;
constexpr int kGyroModes = 3;
constexpr int kGyroSpeeds = 5;
constexpr int kMouseModes = 3;
constexpr int kVisions = 4;
constexpr int kCorners = 4;
constexpr int kStrengths = 3;
// Switch 1 gives 1080p at most, and its renderer does not upscale.
#if defined(__SWITCH__) && !defined(__SWITCH2__)
constexpr bool kCanUpscale = false;
#else
constexpr bool kCanUpscale = true;
#endif
constexpr int kQualityLevels = kCanUpscale ? 4 : 3;  // nor does it take 1440p
#if !defined(__SWITCH__) || defined(__SWITCH2__)
constexpr bool kHasPointer = true;  // its Joy-Con are mice
#else
constexpr bool kHasPointer = false;
#endif

Settings load_settings();
void save_settings(const Settings& settings);

// A tappable footer hint chip: its screen rect and the button key it maps to.
struct HintHit {
    SDL_Rect rect;
    std::string key;
};

// Short synthesized "tick" for menu navigation. Played through SDL's audren
// backend, which is independent of the stream's audout output, so the two never
// conflict. play() takes an amplitude multiplier (1.0 = the base tick level).
class UiSound {
public:
    bool init() {
        SDL_AudioSpec want{}, have{};
        want.freq = 48000;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 512;
        dev_ = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (!dev_) return false;
        const int n = 48000 * 16 / 1000;  // ~16 ms
        click_.resize(static_cast<size_t>(n) * 2);
        for (int i = 0; i < n; ++i) {
            float t = static_cast<float>(i) / 48000.0f;
            float s = std::sin(2.0f * 3.14159265f * 1600.0f * t) *
                      std::exp(-t * 140.0f) * 0.09f;  // quiet base level
            auto v = static_cast<int16_t>(s * 32767.0f);
            click_[i * 2] = v;
            click_[i * 2 + 1] = v;
        }
        SDL_PauseAudioDevice(dev_, 0);
        return true;
    }
    void play(float volume) {
        if (!dev_ || click_.empty()) return;
        std::vector<int16_t> buf(click_.size());
        for (size_t i = 0; i < click_.size(); ++i) {
            int v = static_cast<int>(click_[i] * volume);
            buf[i] = v > 32767 ? 32767 : (v < -32768 ? -32768
                                                     : static_cast<int16_t>(v));
        }
        SDL_ClearQueuedAudio(dev_);  // don't pile up on rapid navigation
        SDL_QueueAudio(dev_, buf.data(),
                       static_cast<Uint32>(buf.size() * sizeof(int16_t)));
    }

private:
    SDL_AudioDeviceID dev_ = 0;
    std::vector<int16_t> click_;
};

// A combination of filters the user gave a name to.
struct SavedFilters {
    std::string name;
    BrowseState state;
};

#ifndef GNX_VERSION
#define GNX_VERSION "dev"
#endif
// Where new versions come out ("owner/name"), and this app's file in them.
#ifndef GNX_REPOSITORY
#define GNX_REPOSITORY ""
#endif
#ifdef __SWITCH2__
#define GNX_ASSET "nxcloud-gaming-switch2.nro"
#else
#define GNX_ASSET "nxcloud-gaming.nro"
#endif

// What changed in the library: told once, and marked on the covers.
struct News {
    // Games there were the last time the library was looked at, by product id.
    // Empty: it never was.
    std::set<std::string> known;
    // The new ones since then, as long as the app is open. Not kept.
    std::set<std::string> fresh;
    // Favorites whose way out of Game Pass was already told, with the date.
    std::map<std::string, std::string> leaving_told;
};

// What a trip to Xbox for the library brings back.
struct LibraryData {
    std::vector<Game> games;
    std::vector<HomeConsole> consoles;
    std::int64_t fetched = 0;  // when, Unix time
    bool cached = false;       // read from the card instead
};

// The buttons and sticks set in one go: some come with the app, the others are
// the player's.
struct ControlProfile {
    std::string name;
    json set;  // as in settings.json, the ones in kProfileKeys
    bool own = false;
};
const char* const kProfileKeys[] = {
    "buttons",  "swap_sticks", "invert_left", "invert_right", "curve",
    "deadzone", "gyro",        "gyro_speed",  "gyro_invert"};

// What there is over a game: the menu, the wheel, and what is being told.
struct StreamMenu {
    bool open = false;
    int tab = 0, row = 0;
    bool latch = false;    // its combo is still held
    bool swallow = false;  // closed with a button that is still down: the game
                           // must not get it
    bool wheel = false;
    int choice = -1;
    Uint32 choice_at = 0;
    Uint32 nexus_until = 0;  // pressing the Xbox button for the player
    std::vector<OverlayHit> hits;  // as last laid out
    Uint32 laid_at = 0;
    bool changed = true;     // not to wait for the next time
    std::string note;        // what was just done
    layer::Icon note_icon = layer::Icon::None;
    Uint32 note_until = 0;
    bool toast = false;
    Achievement won;
    Uint32 toast_until = 0;
    Uint64 since = 0;        // the game is on screen
    std::int64_t played_before = 0;  // seconds, the other days
    bool following = false;  // its achievements are being watched
    float panel = 0;         // from 0, the whole screen, to 1
    Uint32 panel_at = 0;
    std::vector<int> pings;  // of the last minute
    int pings_at = 0;        // the second of the last one
    std::string xbox_id;     // the game's number, once it is known
    CodeView code;           // open over the menu
    gfx::Palette style;      // the app's, as it was before the game
};

// Something on screen a tap or the pointer reaches: a row, a card, a button.
struct RowHit {
    SDL_Rect rect;
    int index;
    int step = 0;  // -1: the ‹ of the row
};

// The game page, or what is open over it.
enum class PageView { Page, Shot, Text, Achievements, Captures, Capture };

struct App {
    gfx::Gfx gfx;
    std::vector<HintHit> hint_hits;  // footer chips recorded for touch taps
    std::vector<RowHit> row_hits;    // as last drawn
    Pointer pointer;
    UiSound ui_sound;
    std::unique_ptr<Covers> covers;
    Skin skin;                     // how the library looks (skin.hpp)
    Uint32 last_frame = 0;         // for its animations
    std::string hero_id;           // the selected game, and since when: its
    Uint32 hero_since = 0;         // wide picture waits for the cursor to rest
    Scene styles_return = Scene::Library;  // where Styles and Look go back to
    Scene look_return = Scene::Library;
    std::unique_ptr<Names> names;  // lazy name lookup for catalog search hits
    std::unique_ptr<XboxAuth> auth;

    Scene scene = Scene::Splash;
    Uint32 scene_started = 0;
    std::string status;   // progress / error line
    std::string fatal;

    // sign-in
    DeviceCode device_code;
    std::atomic<int> signin_state{0};  // 0 running, 1 ok, 2 restart, 3 error
    std::string signin_error;
    std::thread worker;
    std::atomic<bool> abort_http{false};  // exit: unblock worker HTTP calls

    // library
    std::vector<Game> games;
    std::unordered_set<std::string> shared_ids;  // title ids of several games
    std::vector<int> visible;  // indices into games for the active tab + search
    int playable_visible = 0;  // of those, how many can actually be launched
    std::string query;
    int cursor = 0;
    LibraryTab tab = LibraryTab::All;
    BrowseState browse;               // Browse tab: sort order + filter picks
    std::vector<SavedFilters> saved_filters;
    std::vector<FilterGroup> filter_groups;  // Scene::Filters: what it offers
    int filter_row = 0;      // left column: 0 = sort, then filter_groups
    int filter_option = 0;   // right column: row in the highlighted group
    int filter_scroll = 0;   // first option on screen
    bool filter_in_options = false;  // which column has the focus
    std::vector<std::string> favorites;  // title_ids, marked by the user
    std::vector<std::string> history;    // title_ids, most-recent first
    std::atomic<int> load_state{0};  // 0 running, 1 ok, 2 error
    LibraryData loaded;              // by the worker, for take_library()
    std::int64_t library_time = 0;   // how old what is listed is
    // The same trip made while the library is in use: worker's result too.
    enum { kIdle, kRunning, kDone, kFailed };
    std::atomic<int> refresh_state{kIdle};
    Uint32 refresh_not_before = 0;
    News news;
    std::unique_ptr<Updater> updates;
    Updater::State update_told = Updater::State::None;
    std::string own_nro;  // this app's file, see find_own_nro()
    std::deque<std::string> notices;  // said one after another in the library
    std::string load_error;
    std::string gamertag;
    Game launch_game;
    Settings settings;
    int settings_cursor = 0;
    int settings_first = 0;      // the first row on screen
    bool settings_handheld = false;  // shows the ones for the handheld screen
    int buttons_cursor = 0;      // Scene::Buttons
    json game_settings = json::object();  // see load_game_settings()
    std::string settings_game;  // whose settings are open; "" = the general ones
    StreamMenu menu;
    std::unique_ptr<layer::Layer> layer;  // where the menu is drawn
    std::unique_ptr<PlayCompanion> companion;
    std::unique_ptr<Capturer> capturer;
    std::vector<ControlProfile> own_profiles;
    bool profile_armed = false;  // the first A to forget one was pressed
    json pinned = json::object();  // the achievement chosen in each game, by id
    std::string resume_id;       // the game offered when the app opens
    SDL_Rect resume_box{};
    std::vector<CaptureFile> captures;  // of the game whose page is open
    int capture_cursor = 0;
    bool capture_armed = false;  // the first X to delete one was pressed
    std::deque<xcloud::TouchEvent> touches;  // to the game, not sent yet
    bool finger_in_game = false;  // the game was told of a finger still down
    Settings play_settings;     // the ones the game on screen was started with
    bool play_handheld = false;  // the screen they are for
    int accounts_cursor = 0;  // Scene::Accounts: row in the account picker
    std::unique_ptr<CloudInfo> cloud;
    std::vector<CloudInfo::Server> servers;  // Scene::Servers
    CloudInfo::State servers_state = CloudInfo::State::None;
    int servers_cursor = 0;  // 0: the automatic one
    float spin = 0;             // right stick: the selected case turned by hand
    bool remove_armed = false;  // account picker: first X arms, second removes
    Scene settings_return = Scene::Library;  // scene to go back to from Settings
    bool signout_armed = false;  // Settings sign-out row: first A arms, second confirms
    int detail_index = -1;   // games[] index shown in Scene::Detail
    int detail_cursor = 0;   // 0 = Play, 1 = favorite, 2 = Play on... (if any)
    bool page_on_shots = false;     // the cursor is on the screenshots
    int shot_cursor = 0;
    PageView page_view = PageView::Page;
    int page_scroll = 0;            // first line of the description on screen
    bool page_random = false;       // it was chosen at random
    std::string random_id;          // the last one that was
    std::unique_ptr<StorePages> store_pages;
    StorePages::State page_state = StorePages::State::None;
    int achievement_cursor = 0;
    bool page_code = false;         // its guide's code is open
    CloudInfo::State queue_state = CloudInfo::State::None;  // of the page's game
    int queue_seconds = 0;
    std::shared_ptr<const AchievementList> achievements;  // may be null
    const StorePage* page_lines_of = nullptr;  // the two below are its text
    std::vector<std::string> page_start, page_text;
    struct PageHit { SDL_Rect rect; bool shot; int index; };
    std::vector<PageHit> page_hits;  // what a tap reaches
    PlayLog play_log;
    SDL_Texture* preview[2] = {};  // the library, small, for Settings
    Uint32 preview_at = 0;         // when it was last drawn
    LoadingScreen loading;      // from Play until the picture arrives
    float frame_time = 0;       // of the frame being drawn, in seconds
    bool load_shown = false;    // ... and has not been faded out yet
    bool load_timed = false;    // the connection under way counts for...
    std::map<std::string, int> load_times;  // ... what it usually takes
    std::vector<HomeConsole> consoles;  // linked Xboxes; empty = hide feature
    bool launching_home = false;        // what the current stream targets
    int console_cursor = 0;             // selected console (list + launches)
    int pick_cursor = 0;                // SourcePicker: 0 xCloud, 1 your Xbox
    Uint32 pick_a_since = 0;            // SourcePicker: A held since (hold=default)
    bool pick_pending = false;          // SourcePicker: A press awaiting release
    std::string last_exit_step;         // previous run's last exit breadcrumb

#ifdef GNX_NATIVE_STREAM
    std::unique_ptr<stream::Engine> engine;
    Uint32 stream_hint_until = 0;
    bool hud_combo_latch = false;  // ZL+ZR+- held: toggle HUD once per press
    bool revive_combo_latch = false;  // ZL+ZR+up held: one recovery per press
    bool deko_active = false;  // deko3d owns the display (SDL suspended)
    Uint32 last_input_ms = 0;  // input pacing during deko3d streaming
#ifdef __SWITCH__
    SwitchRumble rumble;  // server vibration reports -> HD rumble
#endif
#endif
};

// Those that are on or off and nothing else, with their names in settings.json.
std::vector<std::pair<const char*, bool*>> toggles(Settings& set) {
    return {{"swap_sticks", &set.swap_sticks}, {"panel", &set.panel},
            {"show_clock", &set.show_clock},   {"show_battery", &set.show_battery},
            {"show_time", &set.show_time},     {"show_link", &set.show_link},
            {"show_data", &set.show_data},
            {"show_pinned", &set.show_pinned}, {"won_notice", &set.won_notice},
            {"clips", &set.clips},             {"quick_start", &set.quick_start},
            {"tips", &set.tips}};
}

// `settings` with whatever of it `data` has.
Settings settings_from(const json& data, Settings settings) {
    if (!data.is_object()) return settings;
    settings.quality = std::clamp(data.value("quality", settings.quality), 0,
                                  kQualityLevels - 1);
    settings.mapping = std::clamp(data.value("mapping", settings.mapping), 0, 1);
    // "vibration" was an on/off bool before intensity levels existed; migrate.
    if (data.contains("vibration") && data["vibration"].is_boolean())
        settings.vibration = data["vibration"].get<bool>() ? 2 : 0;
    else
        settings.vibration =
            std::clamp(data.value("vibration", settings.vibration), 0, kVibrationLevels - 1);
    settings.region = std::clamp(data.value("region", settings.region), 0, 5);
    settings.language =
        std::clamp(data.value("language", settings.language), 0, kLanguageCount - 1);
    settings.source = std::clamp(data.value("source", settings.source), 0, 2);
    settings.volume = std::clamp(data.value("volume", settings.volume), 0.5f, 4.0f);
    settings.smooth = data.value("smooth", settings.smooth);
    settings.sharpness = std::clamp(data.value("sharpness", settings.sharpness), 0, 3);
    settings.upscale =
        std::clamp(data.value("upscale", settings.upscale), 0, kUpscaleLevels - 1);
    settings.debug_hud = std::clamp(data.value("debug_hud", settings.debug_hud), 0, 1);
    settings.deadzone =
        std::clamp(data.value("deadzone", settings.deadzone), 0, kDeadzoneLevels - 1);
    settings.nexus = std::clamp(data.value("nexus", settings.nexus), 0, kNexusModes - 1);
    settings.players = data.value("players", settings.players);
    settings.touch = data.value("touch", settings.touch);
    settings.buttons = data.value("buttons", settings.buttons);
    auto choice = [&data](const char* key, int& value, int count) {
        value = std::clamp(data.value(key, value), 0, count - 1);
    };
    choice("invert_left", settings.invert_left, kInvertModes);
    choice("invert_right", settings.invert_right, kInvertModes);
    choice("curve", settings.curve, kCurves);
    choice("gyro", settings.gyro, kGyroModes);
    choice("gyro_speed", settings.gyro_speed, kGyroSpeeds);
    choice("gyro_invert", settings.gyro_invert, kInvertModes);
    choice("mouse", settings.mouse, kMouseModes);
    choice("mouse_speed", settings.mouse_speed, kGyroSpeeds);
    settings.server = data.value("server", settings.server);
    choice("upscale_style", settings.upscale_style, 2);
    settings.link_notice = data.value("link_notice", settings.link_notice);
    settings.pointer = data.value("pointer", settings.pointer);
    for (const auto& [key, value] : toggles(settings))
        *value = data.value(key, *value);
    choice("widget_corner", settings.widget_corner, kCorners);
    choice("widget_strength", settings.widget_strength, kStrengths);
    choice("vision", settings.look.vision, kVisions);
    auto step = [&data](const char* key, int& value) {
        value = std::clamp(data.value(key, value), -2, 2);
    };
    step("brightness", settings.look.brightness);
    step("contrast", settings.look.contrast);
    step("saturation", settings.look.saturation);
    settings.split = data.value("split", settings.split);
    if (data.contains("handheld") && data["handheld"].is_object())
        settings.handheld = data["handheld"];
    const std::string ui_language = data.value("ui_language", "");
    if (ui_language == "auto") settings.ui_language = -1;
    for (int i = 0; i < kUiLanguages; ++i)
        if (ui_language == kUiLanguageCodes[i]) settings.ui_language = i;
    return settings;
}

Settings load_settings() {
    std::ifstream in(data_path("settings.json"));
    return settings_from(json::parse(in, nullptr, false), Settings{});
}

json settings_json(const Settings& settings) {
    json data = json{{"quality", settings.quality},
                {"mapping", settings.mapping},
                {"vibration", settings.vibration},
                {"region", settings.region},
                {"language", settings.language},
                {"source", settings.source},
                {"volume", settings.volume},
                {"smooth", settings.smooth},
                {"sharpness", settings.sharpness},
                {"upscale", settings.upscale},
                {"debug_hud", settings.debug_hud},
                {"deadzone", settings.deadzone},
                {"nexus", settings.nexus},
                {"players", settings.players},
                {"touch", settings.touch},
                {"buttons", settings.buttons},
                {"invert_left", settings.invert_left},
                {"invert_right", settings.invert_right},
                {"curve", settings.curve},
                {"gyro", settings.gyro},
                {"gyro_speed", settings.gyro_speed},
                {"gyro_invert", settings.gyro_invert},
                {"mouse", settings.mouse},
                {"mouse_speed", settings.mouse_speed},
                {"server", settings.server},
                {"upscale_style", settings.upscale_style},
                {"link_notice", settings.link_notice},
                {"pointer", settings.pointer},
                {"split", settings.split},
                {"handheld", settings.handheld},
                {"ui_language", settings.ui_language < 0
                                    ? "auto"
                                    : kUiLanguageCodes[settings.ui_language]},
                {"widget_corner", settings.widget_corner},
                {"widget_strength", settings.widget_strength},
                {"brightness", settings.look.brightness},
                {"contrast", settings.look.contrast},
                {"saturation", settings.look.saturation},
                {"vision", settings.look.vision}};
    Settings copy = settings;
    for (const auto& [key, value] : toggles(copy)) data[key] = *value;
    return data;
}

void save_settings(const Settings& settings) {
    std::ofstream out(data_path("settings.json"), std::ios::trunc);
    out << settings_json(settings).dump(2);
}

// What each game has of its own: {"HADES": {"quality": 1}}, with the names of
// settings.json. Everything else it takes from the general settings.
json load_game_settings() {
    std::ifstream in(user_path("game-settings.json"));
    json data = json::parse(in, nullptr, false);
    json games = json::object();
    if (data.is_object())
        for (const auto& item : data.items())
            if (item.value().is_object()) games[item.key()] = item.value();
    return games;
}

// Played on the console's own screen, and not on a TV.
// The achievement pinned in each game, by its title id.
json load_pinned() {
    std::ifstream in(user_path("pinned.json"));
    json data = json::parse(in, nullptr, false);
    return data.is_object() ? data : json::object();
}

bool is_handheld() {
#ifdef __SWITCH__
    return appletGetOperationMode() != AppletOperationMode_Console;
#else
    return std::getenv("GNX_HANDHELD") != nullptr;  // desktop testing
#endif
}

// The settings that can be others for the handheld screen: what depends on the
// screen, the speakers, or having the console in the hands.
bool differs_handheld(const std::string& key) {
    for (const char* one : {"quality", "volume", "smooth", "upscale",
                            "upscale_style", "sharpness", "vibration", "gyro",
                            "gyro_speed", "touch", "brightness", "contrast",
                            "saturation", "vision", "panel"})
        if (key == one) return true;
    return false;
}

Settings general_settings(const App& app, bool handheld) {
    if (!handheld || !app.settings.split) return app.settings;
    json changed = json::object();
    for (const auto& item : app.settings.handheld.items())
        if (differs_handheld(item.key())) changed[item.key()] = item.value();
    return settings_from(changed, app.settings);
}

// The ones a game is played with: its own, and the general ones for the rest.
Settings settings_for(const App& app, const std::string& title_id,
                      bool handheld = is_handheld()) {
    const Settings general = general_settings(app, handheld);
    auto own = app.game_settings.find(title_id);
    return own == app.game_settings.end() ? general
                                          : settings_from(*own, general);
}

// `key` as `set` has it, in the general settings or those of the handheld.
void change_general_setting(App& app, const std::string& key,
                            const Settings& set, bool handheld) {
    const json value = settings_json(set)[key];
    if (handheld && app.settings.split && differs_handheld(key))
        app.settings.handheld[key] = value;
    else
        app.settings = settings_from(json{{key, value}}, app.settings);
    save_settings(app.settings);
}

// `key` as `set` has it for this game; with no `set`, the general one again.
void change_game_setting(App& app, const std::string& title_id,
                         const std::string& key, const Settings* set) {
    json& own = app.game_settings[title_id];
    if (set) own[key] = settings_json(*set)[key];
    else own.erase(key);
    if (own.empty()) app.game_settings.erase(title_id);
    std::ofstream out(user_path("game-settings.json"), std::ios::trunc);
    out << app.game_settings.dump();
}

// Several at once: in what a game has of its own, or with no game in the general
// ones (or those of the handheld).
void change_settings(App& app, const std::string& title_id, const json& changes,
                     bool handheld) {
    if (!title_id.empty()) {
        app.game_settings[title_id].update(changes);
        std::ofstream out(user_path("game-settings.json"), std::ios::trunc);
        out << app.game_settings.dump();
        return;
    }
    json general = json::object();
    for (const auto& item : changes.items())
        if (handheld && app.settings.split && differs_handheld(item.key()))
            app.settings.handheld[item.key()] = item.value();
        else
            general[item.key()] = item.value();
    app.settings = settings_from(general, app.settings);
    save_settings(app.settings);
}

// The profiles there are: first the app's.
std::vector<ControlProfile> control_profiles(const App& app) {
    const json plain = {{"buttons", ""},    {"swap_sticks", false},
                        {"invert_left", 0}, {"invert_right", 0},
                        {"curve", 2},       {"deadzone", 0},
                        {"gyro", 0},        {"gyro_speed", 2},
                        {"gyro_invert", 0}};
    auto with = [&plain](json changes) {
        json set = plain;
        set.update(changes);
        return set;
    };
    std::vector<ControlProfile> all = {
        {tr("Standard"), plain},
        // Finer near the centre, and the last of the aim with the hands.
        {tr("Shooter"), with({{"curve", 1}, {"gyro", 1}, {"gyro_speed", 2}})},
        // A to go and B to brake; the triggers are the buttons they were.
        {tr("Racing"), with({{"curve", 1},
                             {"buttons", "A=RT,B=LT,ZL=B,ZR=A"}})},
        // What is on one side, on the other.
        {tr("Left-handed"),
         with({{"swap_sticks", true},
               {"buttons",
                "A=Right,B=Down,X=Up,Y=Left,L3=RS,R3=LS,L=RB,R=LB,ZL=RT,ZR=LT,"
                "Left=X,Up=Y,Right=B,Down=A"}})}};
    all.insert(all.end(), app.own_profiles.begin(), app.own_profiles.end());
    return all;
}

// The one `set` is as, or -1.
int profile_of(const std::vector<ControlProfile>& all, const Settings& set) {
    const json now = settings_json(set);
    for (std::size_t i = 0; i < all.size(); ++i) {
        bool same = true;
        for (const auto& item : all[i].set.items())
            same = same && now[item.key()] == item.value();
        if (same) return static_cast<int>(i);
    }
    return -1;
}

// The next one to the one in use.
const ControlProfile& next_profile(const std::vector<ControlProfile>& all,
                                   const Settings& set, int step) {
    const int count = static_cast<int>(all.size());
    const int now = profile_of(all, set);
    return all[now < 0 ? (step > 0 ? 0 : count - 1)
                       : (now + step + count) % count];
}

std::string profile_name(const App& app, const Settings& set) {
    const auto all = control_profiles(app);
    const int now = profile_of(all, set);
    return now < 0 ? tr("Your own") : all[now].name;
}

std::vector<ControlProfile> load_own_profiles() {
    std::ifstream in(data_path("profiles.json"));
    const json data = json::parse(in, nullptr, false);
    std::vector<ControlProfile> own;
    if (!data.is_array()) return own;
    for (const json& one : data)
        if (one.is_object() && one.contains("name") && one["name"].is_string() &&
            one.contains("set") && one["set"].is_object()) {
            // Read as any settings are: only what makes sense is kept.
            const json all = settings_json(settings_from(one["set"], Settings{}));
            json set = json::object();
            for (const char* key : kProfileKeys) set[key] = all[key];
            own.push_back({one["name"].get<std::string>(), set, true});
        }
    return own;
}

void save_own_profiles(const App& app) {
    json data = json::array();
    for (const ControlProfile& one : app.own_profiles)
        data.push_back({{"name", one.name}, {"set", one.set}});
    std::ofstream out(data_path("profiles.json"), std::ios::trunc);
    out << data.dump(2);
}

void apply_ui_language(const Settings& settings) {
    set_ui_language(settings.ui_language < 0 ? system_language()
                                             : settings.ui_language);
}

// Streamed console's system language (BCP-47). Games without an in-game
// language menu inherit this; sent as the session "locale". The set mirrors
// what xCloud accepts (better-xcloud's preferred-game-language list, the same
// mechanism). The font only constrains the LABEL, not the stream (#63):
// scripts the Switch Standard shared font may not render (Korean, Chinese,
// Thai, Arabic...) get English/Latin labels, like Russian and Japanese
// always did. Saved settings index into these arrays, so new entries only
// ever go at the end.
const char* kLanguageLabels[kLanguageCount] = {
    "English (US)", "English (UK)", "Español (España)", "Español (México)",
    "Français", "Deutsch", "Italiano", "Português (Brasil)",
    "Português (Portugal)", "Polski", "Nederlands", "Türkçe",
    "Russian", "Japanese",
    "Arabic", "Bulgarian", "Chinese (Simplified)", "Chinese (Traditional)",
    "Czech", "Dansk", "Greek", "Hebrew", "Korean", "Magyar",
    "Norsk", "Romanian", "Slovak", "Suomi", "Svenska", "Thai"};
const char* kLanguageCodes[kLanguageCount] = {
    "en-US", "en-GB", "es-ES", "es-MX", "fr-FR", "de-DE", "it-IT",
    "pt-BR", "pt-PT", "pl-PL", "nl-NL", "tr-TR", "ru-RU", "ja-JP",
    "ar-SA", "bg-BG", "zh-CN", "zh-TW", "cs-CZ", "da-DK", "el-GR", "he-IL",
    "ko-KR", "hu-HU", "nb-NO", "ro-RO", "sk-SK", "fi-FI", "sv-SE", "th-TH"};

// Rumble intensity. HD rumble at amplitude 1.0 is very strong and audibly hums,
// so even "High" leaves headroom rather than driving the actuators flat out.
const char* kVibrationLabels[kVibrationLevels] = {"Off", "Low", "Medium",
                                                  "High"};
const float kVibrationGain[kVibrationLevels] = {0.0f, 0.35f, 0.6f, 0.9f};

// Region bypass: spoof a supported-region IP via X-Forwarded-For so xCloud's
// geo gate opens for accounts outside the officially supported countries. IPs
// are the known-good values shipped by better-xcloud. Index 0 = disabled.
const char* kRegionLabels[6] = {"Off", "United States", "Brazil",
                                "Japan", "Korea", "Poland"};
const char* kRegionIps[6] = {"", "143.244.47.65", "169.150.198.66",
                             "138.199.21.239", "121.125.60.151",
                             "45.134.212.66"};

void apply_region(const Settings& settings) {
    Http::set_forwarded_for(kRegionIps[std::clamp(settings.region, 0, 5)]);
}

// ---- persistence ----------------------------------------------------------

// v1 lacked boxArt, v2 held only the playable titles and no availability
// flags, v3 predates the ad-supported offering, v4 the store metadata the
// Browse tab sorts and filters on, v5 the publisher and the pictures the
// styles show: all force a refresh. The
// cache is the whole catalog (~2400 entries, ~300 KB), which is what search
// needs to answer "is this game on xCloud?" without going back to the network.
constexpr int kGamesCacheVersion = 6;

void save_games_cache(const std::vector<Game>& games, std::int64_t fetched) {
    json list = json::array();
    for (const Game& game : games) {
        json entry = {{"titleId", game.title_id},
                      {"productId", game.product_id},
                      {"name", game.name},
                      {"boxArt", game.box_art_url},
                      {"owned", game.owned},
                      {"sub", game.subscription},
                      {"mySub", game.in_subscription},
                      {"ads", game.ad_supported},
                      {"adsGranted", game.ad_granted},
                      {"adsPlayable", game.ad_playable},
                      {"maxSession", game.max_session_secs}};
        if (game.playable()) entry["xboxId"] = game.xbox_title_id;
        // Only playable titles have these; leaving them out of the other
        // ~2000 keeps the file from doubling in size for nothing.
        if (!game.tags.empty()) {
            entry["added"] = game.added;
            entry["leaving"] = game.leaving;
            entry["released"] = game.released;
            entry["price"] = game.price;
            entry["msrp"] = game.msrp;
            entry["popular"] = game.popular_rank;
            entry["tags"] = game.tags;
            entry["publisher"] = game.publisher;
            entry["tile"] = game.tile_url;
            entry["hero"] = game.hero_url;
        }
        list.push_back(std::move(entry));
    }
    std::ofstream out(user_path("games.json"), std::ios::trunc);
    out << json{{"version", kGamesCacheVersion},
                {"fetched", fetched},
                {"games", list}}.dump();
}

std::vector<Game> load_games_cache(std::int64_t* fetched) {
    std::vector<Game> games;
    std::ifstream in(user_path("games.json"));
    if (!in) return games;
    json data = json::parse(in, nullptr, false);
    if (data.is_discarded() || !data.is_object() ||
        data.value("version", 0) < kGamesCacheVersion)
        return games;  // stale or old-format cache -> full refresh
    *fetched = data.value("fetched", std::int64_t{0});
    for (const json& entry : data.value("games", json::array())) {
        Game game;
        game.title_id = entry.value("titleId", "");
        game.product_id = entry.value("productId", "");
        game.name = entry.value("name", "");
        game.box_art_url = entry.value("boxArt", "");
        game.owned = entry.value("owned", false);
        game.subscription = entry.value("sub", false);
        game.in_subscription = entry.value("mySub", false);
        game.ad_supported = entry.value("ads", false);
        game.ad_granted = entry.value("adsGranted", false);
        game.ad_playable = entry.value("adsPlayable", false);
        game.max_session_secs = entry.value("maxSession", 0);
        game.xbox_title_id = entry.value("xboxId", "");
        game.added = entry.value("added", "");
        game.leaving = entry.value("leaving", "");
        game.released = entry.value("released", "");
        game.price = entry.value("price", -1.0);
        game.msrp = entry.value("msrp", -1.0);
        game.popular_rank = entry.value("popular", 0);
        game.tags = entry.value("tags", std::vector<std::string>{});
        game.publisher = entry.value("publisher", "");
        game.tile_url = entry.value("tile", "");
        game.hero_url = entry.value("hero", "");
        if (!game.title_id.empty()) games.push_back(std::move(game));
    }
    return games;
}

// Linked consoles are cached like the games list, so the source picker is
// available on cache-served boots too; refreshed on every full library load.
void save_consoles_cache(const std::vector<HomeConsole>& consoles) {
    json list = json::array();
    for (const HomeConsole& console : consoles)
        list.push_back({{"serverId", console.server_id},
                        {"name", console.name},
                        {"consoleType", console.console_type},
                        {"powerState", console.power_state}});
    std::ofstream out(user_path("consoles.json"), std::ios::trunc);
    out << json{{"consoles", list}}.dump();
}

std::vector<HomeConsole> load_consoles_cache() {
    std::vector<HomeConsole> consoles;
    std::ifstream in(user_path("consoles.json"));
    if (!in) return consoles;
    json data = json::parse(in, nullptr, false);
    if (data.is_discarded() || !data.is_object()) return consoles;
    for (const json& entry : data.value("consoles", json::array())) {
        HomeConsole console;
        console.server_id = entry.value("serverId", "");
        console.name = entry.value("name", "");
        console.console_type = entry.value("consoleType", "");
        console.power_state = entry.value("powerState", "");
        if (!console.server_id.empty()) consoles.push_back(std::move(console));
    }
    return consoles;
}

// Favorites and history are stored as plain title-id lists (JSON arrays).
std::vector<std::string> load_id_list(const char* leaf) {
    std::vector<std::string> ids;
    std::ifstream in(user_path(leaf));
    if (!in) return ids;
    json data = json::parse(in, nullptr, false);
    if (!data.is_array()) return ids;
    for (const json& entry : data)
        if (entry.is_string()) ids.push_back(entry.get<std::string>());
    return ids;
}

void save_id_list(const char* leaf, const std::vector<std::string>& ids) {
    std::ofstream out(user_path(leaf), std::ios::trunc);
    out << json(ids).dump();
}

// Browse tab picks. Only well-formed tags come back in: the filter code
// relies on the "<letter>:<value>" shape.
BrowseState browse_state_from(const json& data) {
    BrowseState state;
    if (!data.is_object()) return state;
    state.sort = static_cast<SortOrder>(
        std::clamp(data.value("sort", 0), 0, kSortOrders - 1));
    for (const json& tag : data.value("filters", json::array()))
        if (tag.is_string() && tag.get<std::string>().size() > 2 &&
            tag.get<std::string>()[1] == ':')
            state.tags.push_back(tag.get<std::string>());
    return state;
}

BrowseState load_browse_state() {
    std::ifstream in(user_path("browse.json"));
    return browse_state_from(json::parse(in, nullptr, false));
}

void save_browse_state(const BrowseState& state) {
    std::ofstream out(user_path("browse.json"), std::ios::trunc);
    out << json{{"sort", static_cast<int>(state.sort)},
                {"filters", state.tags}}.dump();
}

std::vector<SavedFilters> load_saved_filters() {
    std::vector<SavedFilters> saved;
    std::ifstream in(user_path("filters.json"));
    const json data = json::parse(in, nullptr, false);
    if (!data.is_array()) return saved;
    for (const json& entry : data) {
        if (!entry.is_object()) continue;
        SavedFilters one{entry.value("name", ""), browse_state_from(entry)};
        if (!one.name.empty()) saved.push_back(std::move(one));
    }
    return saved;
}

void store_saved_filters(const std::vector<SavedFilters>& saved) {
    json list = json::array();
    for (const SavedFilters& one : saved)
        list.push_back({{"name", one.name},
                        {"sort", static_cast<int>(one.state.sort)},
                        {"filters", one.state.tags}});
    std::ofstream out(user_path("filters.json"), std::ios::trunc);
    out << list.dump();
}

News load_news() {
    News news;
    std::ifstream in(user_path("news.json"));
    const json data = json::parse(in, nullptr, false);
    if (!data.is_object()) return news;
    const json known = data.value("known", json::array());
    for (const json& id : known)
        if (id.is_string()) news.known.insert(id.get<std::string>());
    const json told = data.value("leaving", json::object());
    for (const auto& item : told.items())
        if (item.value().is_string())
            news.leaving_told[item.key()] = item.value().get<std::string>();
    return news;
}

void save_news(const News& news) {
    std::ofstream out(user_path("news.json"), std::ios::trunc);
    out << json{{"known", news.known}, {"leaving", news.leaving_told}}.dump();
}

bool is_favorite(const App& app, const std::string& id) {
    return std::find(app.favorites.begin(), app.favorites.end(), id) !=
           app.favorites.end();
}

void toggle_favorite(App& app, const std::string& id) {
    auto it = std::find(app.favorites.begin(), app.favorites.end(), id);
    if (it != app.favorites.end())
        app.favorites.erase(it);
    else
        app.favorites.push_back(id);
    save_id_list("favorites.json", app.favorites);
}

// Record a launch: move the title to the front, dedup, cap at kHistoryMax.
void push_history(App& app, const std::string& id) {
    auto it = std::find(app.history.begin(), app.history.end(), id);
    if (it != app.history.end()) app.history.erase(it);
    app.history.insert(app.history.begin(), id);
    if (static_cast<int>(app.history.size()) > kHistoryMax)
        app.history.resize(kHistoryMax);
    save_id_list("history.json", app.history);
}

// ---- background work ------------------------------------------------------

void join_worker(App& app);
void cancel_refresh(App& app);

void start_signin(App& app) {
    cancel_refresh(app);
    app.signin_state = 0;
    app.worker = std::thread([&app] {
        try {
            app.device_code = app.auth->request_device_code();
        } catch (const std::exception& error) {
            app.signin_error = error.what();
            app.signin_state = 3;
            return;
        }
        while (app.signin_state == 0) {
            // Sleep in short slices so a cancel (exit) doesn't have to wait
            // out the full poll interval (5-15 s) before the join returns.
            Uint32 wait_ms = static_cast<Uint32>(
                std::max(app.device_code.interval_secs, 1) * 1000);
            for (Uint32 waited = 0; waited < wait_ms && app.signin_state == 0;
                 waited += 100)
                SDL_Delay(100);
            if (app.signin_state != 0) return;
            try {
                switch (app.auth->poll_device_code(app.device_code)) {
                    case PollResult::Authorized: app.signin_state = 1; return;
                    case PollResult::Expired:    app.signin_state = 2; return;
                    case PollResult::Pending:    break;
                }
            } catch (const std::exception& error) {
                app.signin_error = error.what();
                app.signin_state = 3;
                return;
            }
        }
    });
}

// The whole trip: what this account can play, with names, covers and all the
// Browse tab needs, left on the card too. Runs on the worker thread.
LibraryData fetch_library(App& app,
                          const std::function<void(const std::string&)>& say) {
    LibraryData data;
    say(tr("Fetching streaming credentials..."));
    StreamingCredentials credentials =
        app.auth->fetch_streaming_credentials();
    say(tr("Loading your library..."));
    Http http;
    http.set_abort_flag(&app.abort_http);
    // Linked consoles for xHome remote play. Non-fatal: no consoles
    // (or an error here) just leaves the source picker hidden. The
    // outcome lands in consoles-log.txt so "option not showing" is
    // diagnosable from the SD card.
    std::string console_log;
    try {
        data.consoles = fetch_home_consoles(http, credentials.home);
        save_consoles_cache(data.consoles);
        console_log = "found " + std::to_string(data.consoles.size()) +
                      " console(s)";
        for (const HomeConsole& c : data.consoles)
            console_log += "\n  " + c.name + " [" + c.console_type +
                           "] power=" + c.power_state;
    } catch (const std::exception& error) {
        data.consoles.clear();
        console_log = std::string("console list failed: ") +
                      error.what();
    }
    if (FILE* f = std::fopen(data_path("consoles-log.txt").c_str(),
                             "w")) {
        std::fprintf(f, "%s\n", console_log.c_str());
        std::fclose(f);
    }
    // The backend hands over its whole catalog (~2400 titles), not
    // just what this account can play. Keep all of it: the library
    // grid still lists only the playable ones, but search can then
    // say what a title would need instead of "nothing found".
    std::vector<Game> games = fetch_catalog(http, credentials.cloud);
    // The ad-supported offering is a separate catalog with its own
    // entitlements; without it an account with no Game Pass plan has
    // no way to know what it can stream for free. Non-fatal: the
    // offering is missing for plenty of accounts and regions.
    if (credentials.cloud_f2p) {
        try {
            merge_ad_supported(
                games, fetch_catalog(http, *credentials.cloud_f2p));
        } catch (const std::exception&) {
            // Leave the cloud catalog as it is.
        }
    }
    std::vector<Game*> playable;
    for (Game& game : games)
        if (game.playable()) playable.push_back(&game);
    say(trf("Resolving names and covers ({} of {} titles)...",
            std::to_string(playable.size()),
            std::to_string(games.size())));
    // Only the playable ones: the full catalog would be ~130 MB of
    // store metadata. The rest resolve lazily as search surfaces them.
    // fetch_details() brings names and covers along with the Browse
    // metadata; fetch_names() only picks up what it did not resolve.
    fetch_details(http, playable);
    fetch_names(http, playable);
    // Playable first, alphabetically -- that block is the library
    // grid. Catalog-only titles follow, ordered by id, and are only
    // ever reached through search.
    std::sort(games.begin(), games.end(),
              [](const Game& a, const Game& b) {
                  if (a.playable() != b.playable())
                      return a.playable();
                  if (!a.playable()) return a.title_id < b.title_id;
                  const std::string& left =
                      a.name.empty() ? a.title_id : a.name;
                  const std::string& right =
                      b.name.empty() ? b.title_id : b.name;
                  return left < right;
              });
    data.fetched = std::time(nullptr);
    // Cut short: what there is may lack names, and must not be kept.
    if (app.abort_http) throw std::runtime_error("cancelled");
    save_games_cache(games, data.fetched);
    data.games = std::move(games);
    return data;
}

void start_library_load(App& app, bool force_refresh) {
    cancel_refresh(app);
    app.load_state = 0;
    app.status = tr("Connecting to Xbox...");
    // Pending lookups belong to the library we are about to replace.
    if (app.names) app.names->reset();
    app.worker = std::thread([&app, force_refresh] {
        try {
            if (!force_refresh) {
                LibraryData cached;
                cached.games = load_games_cache(&cached.fetched);
                if (!cached.games.empty()) {
                    cached.consoles = load_consoles_cache();
                    cached.cached = true;
                    app.loaded = std::move(cached);
                    app.load_state = 1;
                    return;
                }
            }
            app.loaded = fetch_library(
                app, [&app](const std::string& text) { app.status = text; });
            app.load_state = 1;
        } catch (const std::exception& error) {
            app.load_error = error.what();
            app.load_state = 2;
        }
    });
}

// The library is kept on the card, so new games would only show up when asked
// for with ZR. Once what is listed is this old, it is fetched again while the
// user goes on with the old one.
constexpr std::int64_t kRefreshAfter = 6 * 3600;

void start_refresh(App& app) {
    app.refresh_state = App::kRunning;
    app.worker = std::thread([&app] {
        try {
            app.loaded = fetch_library(app, [](const std::string&) {});
            app.refresh_state = App::kDone;
        } catch (const std::exception&) {
            app.refresh_state = App::kFailed;
        }
    });
}

// Stops it, for whatever else needs the worker or the sign-in. It starts over
// when the library is back on screen.
void cancel_refresh(App& app) {
    if (app.refresh_state == App::kIdle) return;
    app.abort_http = true;
    join_worker(app);
    app.abort_http = false;
    app.refresh_state = App::kIdle;
    app.refresh_not_before = SDL_GetTicks() + 5000;
}

void join_worker(App& app) {
    if (app.worker.joinable()) app.worker.join();
}

// ---- helpers --------------------------------------------------------------

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return value;
}

int find_game(const App& app, const std::string& id) {
    for (int i = 0; i < static_cast<int>(app.games.size()); ++i)
        if (app.games[i].title_id == id) return i;
    return -1;
}

// Rebuild `visible` for the active tab, honouring the search query. All /
// Favorites keep the library's alphabetical order; History keeps recency order.
// Hand the app over to another account: repoint the token store, drop the
// previous account's library from memory, and either load the new account's
// library or ask it to sign in. Box art is shared, so switching is cheap.
void switch_account(App& app, const std::string& id) {
    cancel_refresh(app);
    std::string previous = g_active_account;
    if (app.worker.joinable()) {  // a sign-in poll may still be running
        app.signin_state = 4;     // cancel
        app.abort_http = true;    // unblock an in-flight request
        join_worker(app);
        app.abort_http = false;   // ... and re-arm HTTP for the new account
    }
    g_active_account = id;
    make_account_dir(id);
    save_accounts();
    app.abort_http = true;  // nobody is to keep the sign-in waiting
    app.auth->set_token_store(user_path("tokens.json"));
    app.abort_http = false;
    app.cloud->forget();
    app.games.clear();
    app.visible.clear();
    app.consoles.clear();
    if (app.names) app.names->reset();  // lookups belong to the old account
    app.favorites = load_id_list("favorites.json");
    app.history = load_id_list("history.json");
    app.play_log.load(user_path("playtime.json"));
    app.saved_filters = load_saved_filters();
    app.game_settings = load_game_settings();
    app.news = load_news();
    app.pinned = load_pinned();
    app.browse = load_browse_state();
    app.notices.clear();
    app.gamertag.clear();
    app.cursor = app.console_cursor = 0;
    app.tab = LibraryTab::All;
    app.query.clear();
    if (app.auth->has_saved_login()) {
        g_signin_return_account.clear();
        app.scene = Scene::LoadingLibrary;
        start_library_load(app, false);
    } else {
        // Signing in for an account we switched to: B on the sign-in screen
        // must come back here, not quit the app (which is what it means when
        // sign-in is the first screen of a fresh install). Only worth offering
        // if there is actually something to go back to.
        if (previous != id && account_exists(previous) &&
            account_has_login(previous))
            g_signin_return_account = previous;
        else
            g_signin_return_account.clear();
        app.scene = Scene::SignIn;
        start_signin(app);
    }
}

void add_account(App& app) {
    g_accounts.push_back({next_account_id(), ""});
    switch_account(app, g_accounts.back().id);
}

// Rebuild `visible` for the active tab and query.
//
// Without a query the grid is the playable library, exactly as before. With
// one, the search also reaches the titles this account cannot play: those hit
// the grid after the playable matches, flagged with what they would need
// (#41). Matching runs on search_key(), so "forza horizon" finds
// FORZAHORIZON5 whether or not its store name has been resolved yet.
// The game played last, which waits at the front of "All games". Editions and
// add-ons can share its id: it is the one History shows, and only that one.
bool is_continued(const App& app, const Game& game) {
    return !app.history.empty() && app.history.front() == game.title_id &&
           game.playable() && &app.games[find_game(app, game.title_id)] == &game;
}

// "Played 3 h 20 min · yesterday"; "" for a game that wasn't.
std::string played_line(const App& app, const Game& game) {
    const PlayLog::Entry& entry = app.play_log.of(game.title_id);
    const std::string time = played_text(entry.seconds);
    if (time.empty()) return "";
    const std::string when =
        last_played_text(entry.last, static_cast<std::int64_t>(std::time(nullptr)));
    return trf("Played {}", time) + (when.empty() ? "" : "  ·  " + when);
}

void apply_filter(App& app) {
    app.visible.clear();
    app.shared_ids.clear();
    std::unordered_set<std::string_view> ids;
    for (const Game& game : app.games)
        if (!ids.insert(game.title_id).second)
            app.shared_ids.insert(game.title_id);
    std::string needle = search_key(app.query);
    auto matches = [&](const Game& game) {
        return matches_query(game, needle);
    };

    if (app.tab == LibraryTab::Consoles) {
        return;  // the Consoles tab lists consoles, not games
    } else if (app.tab == LibraryTab::Browse) {
        app.visible = browse_games(app.games, app.browse, needle);
    } else if (app.tab == LibraryTab::History) {
        for (const std::string& id : app.history) {
            int i = find_game(app, id);
            if (i >= 0 && matches(app.games[i])) app.visible.push_back(i);
        }
    } else {
        for (int i = 0; i < static_cast<int>(app.games.size()); ++i) {
            const Game& game = app.games[i];
            // Catalog-only titles are search results, never browsable rows:
            // with no query they would bury the library under ~2400 cards.
            // Favorites are exempt -- pinning one is an explicit choice, and
            // a game that vanishes the moment you star it reads as a bug.
            if (!game.playable() && needle.empty() &&
                app.tab != LibraryTab::Favorites)
                continue;
            if (app.tab == LibraryTab::Favorites &&
                !is_favorite(app, game.title_id))
                continue;
            if (matches(game)) app.visible.push_back(i);
        }
        if (app.tab == LibraryTab::All && needle.empty())
            for (auto it = app.visible.begin(); it != app.visible.end(); ++it)
                if (is_continued(app, app.games[*it])) {
                    std::rotate(app.visible.begin(), it, it + 1);
                    break;
                }
    }
    app.cursor = std::min(app.cursor,
                          std::max(0, static_cast<int>(app.visible.size()) - 1));
    app.playable_visible = 0;
    for (int i : app.visible)
        if (app.games[i].playable()) ++app.playable_visible;
}

const std::string& shown_name(const Game& game) {
    return game.name.empty() ? game.title_id : game.name;
}

// Marks and announces the games of app.loaded that were not there the last
// time, or the ones added this week if there was no last time. True: there is
// something to save.
bool find_new_games(App& app) {
    News& news = app.news;
    const bool first = news.known.empty();
    // Old and about to be fetched again: what came meanwhile would pass for
    // new however long ago it did.
    if (first && app.loaded.cached &&
        std::time(nullptr) - app.loaded.fetched > kRefreshAfter)
        return false;
    std::set<std::string> known;
    std::vector<const Game*> found;
    bool dated = false;
    for (const Game& game : app.loaded.games) {
        if (!game.playable() || game.product_id.empty()) continue;
        known.insert(game.product_id);
        dated = dated || !game.added.empty();
        if (first ? added_lately(game) : !news.known.count(game.product_id))
            found.push_back(&game);
    }
    // Nothing came, or not the dates: left for the next time.
    if (known.empty() || (first && !dated)) return false;
    if (!found.empty()) {
        std::stable_sort(found.begin(), found.end(),
                         [](const Game* a, const Game* b) {
                             return a->added > b->added;
                         });
        for (const Game* game : found) news.fresh.insert(game->product_id);
        std::string text = shown_name(*found[0]);
        if (found.size() > 1) text += ", " + shown_name(*found[1]);
        if (found.size() > 2) text += "…";
        const int count = static_cast<int>(found.size());
        app.notices.push_back(
            first ? trf("Latest additions ({}): {}", std::to_string(count), text)
                  : trn("new game", "new games", count) + ": " + text);
    }
    const bool changed = known != news.known;
    news.known = std::move(known);
    return changed;
}

// Puts what the worker brought in place of what is listed, and sees what is
// new in it. The cursor stays on its game.
void take_library(App& app) {
    const std::string at = app.cursor < static_cast<int>(app.visible.size())
                               ? app.games[app.visible[app.cursor]].product_id
                               : "";
    bool changed = find_new_games(app);
    app.games = std::move(app.loaded.games);
    app.consoles = std::move(app.loaded.consoles);
    app.library_time = app.loaded.fetched;
    app.loaded = {};
    app.detail_index = -1;  // it counted on the old list
    for (Game& game : app.games) {
        game.fresh = app.news.fresh.count(game.product_id) > 0;
        if (!leaves_game_pass(game) || !is_favorite(app, game.title_id))
            continue;
        std::string& told = app.news.leaving_told[game.product_id];
        if (told == game.leaving) continue;
        told = game.leaving;
        changed = true;
        app.notices.push_back(trf("{} leaves Game Pass on {}", shown_name(game),
                                  pretty_date(game.leaving)));
    }
    if (changed) save_news(app.news);
    if (app.consoles.empty() && app.tab == LibraryTab::Consoles)
        app.tab = LibraryTab::All;
    app.console_cursor = 0;
    apply_filter(app);
    for (size_t row = 0; row < app.visible.size(); ++row)
        if (!at.empty() && app.games[app.visible[row]].product_id == at) {
            app.cursor = static_cast<int>(row);
            break;
        }
}

std::string update_path() { return data_path("update.nro"); }

// This app's .nro on the card, or "" if it is not there to be replaced: sent
// over the network, or started by something that does not say from where.
std::string find_own_nro(int argc, char** argv) {
#ifdef __SWITCH__
    const std::string started = argc > 0 && argv && argv[0] ? argv[0] : "";
    for (const std::string& path :
         {started, std::string("sdmc:/switch/" GNX_ASSET)}) {
        if (path.empty()) continue;
        const NroInfo info = nro_info(path);
        if (info.name == "NXCloud Gaming" && info.version == GNX_VERSION)
            return path;
    }
#else
    (void)argc;
    (void)argv;
#endif
    return "";
}

// A version that was downloaded takes the place of this one. Only with the
// .nro closed, and on Switch 1 its shaders are read from it all along.
bool install_downloaded(const std::string& own_nro) {
    return !own_nro.empty() && can_install(update_path(), own_nro) &&
           install_update(update_path(), own_nro);
}

bool install_now(App& app) {
#ifdef __SWITCH2__
    return install_downloaded(app.own_nro);
#else
    (void)app;
    return false;
#endif
}

// With the library on screen: keeps it up to date, and says what is new.
void update_library_news(App& app) {
    const Uint32 ticks = SDL_GetTicks();
    if (app.refresh_state == App::kDone || app.refresh_state == App::kFailed) {
        const bool done = app.refresh_state == App::kDone;
        join_worker(app);
        app.refresh_state = App::kIdle;
        app.refresh_not_before = ticks + 30 * 60 * 1000;
        if (done) take_library(app);
    } else if (app.refresh_state == App::kIdle && !app.worker.joinable() &&
               static_cast<Sint32>(ticks - app.refresh_not_before) >= 0 &&
               std::time(nullptr) - app.library_time > kRefreshAfter) {
        start_refresh(app);
    }
    if (!app.updates)  // now: before signing in there may be no connection
        app.updates = std::make_unique<Updater>(
            GNX_REPOSITORY, GNX_ASSET, GNX_VERSION,
            app.own_nro.empty() ? std::string() : update_path());
    const Updater::Status update = app.updates->status();
    if (update.state != app.update_told) {
        app.update_told = update.state;
        switch (update.state) {
            case Updater::State::None: break;
            case Updater::State::Available:
                app.notices.push_back(
                    trf("Version {} is out: {}", update.version,
                        "github.com/" GNX_REPOSITORY "/releases"));
                break;
            case Updater::State::Downloading:
                app.notices.push_back(
                    trf("Version {} is out: downloading it", update.version));
                break;
            case Updater::State::Ready:
                app.notices.push_back(
                    install_now(app)
                        ? trf("Version {} installed: close the app and open it "
                              "again", update.version)
                        : trf("Version {} downloaded: close the app to install "
                              "it", update.version));
                break;
        }
    }
    if (!app.notices.empty() && !app.skin.noticing()) {
        app.skin.notice(app.notices.front(), 5);
        app.notices.pop_front();
    }
}

std::string keyboard_input(const std::string& initial,
                           const char* guide = "Search your library",
                           bool* accepted = nullptr) {
#ifdef __SWITCH__
    SwkbdConfig keyboard;
    char buffer[256] = {};
    if (R_FAILED(swkbdCreate(&keyboard, 0))) return initial;
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetGuideText(&keyboard, tr(guide));
    swkbdConfigSetInitialText(&keyboard, initial.c_str());
    Result rc = swkbdShow(&keyboard, buffer, sizeof(buffer));
    swkbdClose(&keyboard);
    if (accepted) *accepted = R_SUCCEEDED(rc);
    return R_SUCCEEDED(rc) ? std::string(buffer) : initial;
#else
    (void)guide;
    if (accepted) {  // asked for a name: take the suggestion
        *accepted = true;
        return initial;
    }
    if (!initial.empty() && initial[0] == '#') return "#8B5CF6";
    return initial.empty() ? "halo" : "";  // desktop stub for testing
#endif
}

// ---- scenes (layout per docs-design/green-nx-redesign.dc.html) ------------

constexpr int kMargin = 60;    // TV-safe margin on all edges
constexpr int kFooterH = 84;
constexpr int kFooterY = gfx::kHeight - kFooterH;

// One footer hint: a button chip plus its label. The screen's primary action
// gets the solid-accent chip.
struct Hint {
    const char* key;
    const char* label;
    bool primary = false;
};

// Chip = 40x40 fill (wider for multi-char keys) + 2px frame + centered glyph.
int chip_width(App& app, const std::string& key) {
    int tw = app.gfx.text_width(key, gfx::FontSize::Small);
    return std::max(40, tw + 16);
}

void draw_chip(App& app, const std::string& key, int x, int y, bool primary) {
    SDL_Rect box = {x, y, chip_width(app, key), 40};
    app.gfx.fill(box, primary ? gfx::kAccent : gfx::kChip);
    if (!primary) app.gfx.frame(box, gfx::kChipEdge, 2);
    app.gfx.text_centered(key, box.x + box.w / 2, y + 4, gfx::FontSize::Small,
                          primary ? gfx::kOnAccent : gfx::kText);
}

// Right-aligned hint row. with_bar draws the footer band behind it; screens
// over video (stream) keep the background clear.
void draw_hints(App& app, const std::vector<Hint>& hints,
                bool with_bar = true) {
    if (with_bar) {
        app.gfx.fill({0, kFooterY, gfx::kWidth, kFooterH}, gfx::kBar);
        app.gfx.fill({0, kFooterY, gfx::kWidth, 2}, gfx::kChip);
    }
    app.hint_hits.clear();
    int x = gfx::kWidth - kMargin;
    for (auto it = hints.rbegin(); it != hints.rend(); ++it) {
        const std::string label = tr(it->label);
        int lw = app.gfx.text_width(label, gfx::FontSize::Small);
        int cw = chip_width(app, it->key);
        x -= cw + 12 + lw;
        app.hint_hits.push_back({{x, kFooterY, cw + 12 + lw, kFooterH}, it->key});
        int cy = kFooterY + (kFooterH - 40) / 2;
        draw_chip(app, it->key, x, cy, it->primary);
        app.gfx.text(label, x + cw + 12, cy + 4, gfx::FontSize::Small,
                     it->primary ? gfx::kText : gfx::kTextDim);
        x -= 32;
    }
}

// Focus system, layer 2+3 of card 1a: 6px kFocus border + two concentric
// "glow" frames (6px at +6 with 40% alpha, 8px at +14 with 15% alpha).
void draw_focus_frames(App& app, const SDL_Rect& r) {
    app.gfx.frame(r, gfx::kFocus, 6);
    app.gfx.frame({r.x - 6, r.y - 6, r.w + 12, r.h + 12},
                  {gfx::kFocus.r, gfx::kFocus.g, gfx::kFocus.b, 102}, 6);
    app.gfx.frame({r.x - 14, r.y - 14, r.w + 28, r.h + 28},
                  {gfx::kFocus.r, gfx::kFocus.g, gfx::kFocus.b, 38}, 8);
}

// Header: the small logo + wordmark, top-left inside margins.
void draw_header(App& app) {
    SDL_Rect logo = {kMargin, 48, 44, 44};
    app.gfx.logo_small(logo);
    app.gfx.text("NXCloud Gaming", logo.x + 64, logo.y + 4, gfx::FontSize::Note,
                 gfx::kText);
}

// Fallback cover: per-title dark hue + big translucent initials, so a grid
// with covers still downloading reads as content instead of gray boxes.
const gfx::Color kCoverHues[12] = {
    {35, 48, 71},  {58, 36, 48},  {31, 58, 51},  {59, 50, 32},
    {44, 36, 64},  {64, 38, 32},  {32, 48, 63},  {51, 32, 44},
    {36, 49, 58},  {49, 42, 30},  {30, 44, 36},  {46, 34, 51}};

gfx::Color cover_hue(const std::string& title_id) {
    unsigned hash = 5381;
    for (unsigned char c : title_id) hash = hash * 33 + c;
    return kCoverHues[hash % 12];
}

std::string cover_initials(const Game& game) {
    const std::string& name = game.name.empty() ? game.title_id : game.name;
    std::string initials;
    bool word_start = true;
    for (char c : name) {
        if (c == ' ') { word_start = true; continue; }
        if (word_start && initials.size() < 2)
            initials += static_cast<char>(std::toupper(c));
        word_start = false;
    }
    return initials;
}

void draw_cover_fallback(App& app, const Game& game, const SDL_Rect& rect,
                         gfx::FontSize initial_size) {
    app.gfx.fill(rect, cover_hue(game.title_id));
    app.gfx.text_centered(cover_initials(game), rect.x + rect.w / 2,
                          rect.y + rect.h / 2 - 40, initial_size,
                          {255, 255, 255, 36});
}

void draw_splash(App& app) {
    Uint32 elapsed = SDL_GetTicks() - app.scene_started;
    // The logo, which has the name in it, fades in as it rises into place.
    float in = std::min(elapsed / 300.0f, 1.0f);
    app.gfx.logo({gfx::kWidth / 2 - 180,
                  240 + static_cast<int>(24 * (1.0f - in) * (1.0f - in)), 360,
                  360},
                 static_cast<Uint8>(255 * in));
    if (elapsed > 300) {
        app.gfx.text_centered(tr("Xbox Cloud Gaming for Nintendo Switch"),
                              gfx::kWidth / 2, 648, gfx::FontSize::Note,
                              gfx::kTextDim);
    }
    // The bar IS the boot indicator: no spinner (card 1b).
    SDL_Rect track = {gfx::kWidth / 2 - 180, 728, 360, 6};
    app.gfx.fill(track, gfx::kChip);
    int progress = static_cast<int>(360 * std::min(elapsed / 1200.0f, 1.0f));
    app.gfx.fill({track.x, track.y, progress, 6}, gfx::kFocus);
}

// Numbered step bullet used by the sign-in screen.
void draw_step_box(App& app, const char* number, int x, int y) {
    SDL_Rect box = {x, y, 44, 44};
    app.gfx.fill(box, gfx::kSurface);
    app.gfx.frame(box, gfx::kChipEdge, 2);
    app.gfx.text_centered(number, x + 22, y + 6, gfx::FontSize::Small,
                          gfx::kTextDim);
}

// The device code split in two groups of glyphs drawn with a fixed 14px
// extra advance (readable at 3 m, card 1c).
int spaced_code_width(App& app, const std::string& group) {
    int w = 0;
    for (char c : group)
        w += app.gfx.text_width(std::string(1, c), gfx::FontSize::Huge) + 14;
    return w > 0 ? w - 14 : 0;
}

int draw_spaced_code(App& app, const std::string& group, int x, int y) {
    for (char c : group) {
        x += app.gfx.text(std::string(1, c), x, y, gfx::FontSize::Huge,
                          gfx::kText) + 14;
    }
    return x;
}

void draw_signin(App& app) {
    draw_header(app);
    app.gfx.text_centered(tr("Sign in with Microsoft"), gfx::kWidth / 2, 170,
                          gfx::FontSize::Title, gfx::kText);
    if (app.device_code.user_code.empty()) {
        app.gfx.spinner(gfx::kWidth / 2, 480, SDL_GetTicks());
        draw_hints(app, {{"B", "Exit"}});
        return;
    }

    // Step 1: box + text + URL chip, centered as one row.
    const std::string& uri = app.device_code.verification_uri;
    int uri_w = app.gfx.text_width(uri, gfx::FontSize::Body) + 56;
    int t1_w = app.gfx.text_width(tr("On your phone or computer, open"),
                                  gfx::FontSize::Note);
    int row1_w = 44 + 24 + t1_w + 24 + uri_w;
    int x = (gfx::kWidth - row1_w) / 2;
    draw_step_box(app, "1", x, 300);
    app.gfx.text(tr("On your phone or computer, open"), x + 68, 306,
                 gfx::FontSize::Note, gfx::kTextDim);
    SDL_Rect uri_box = {x + 68 + t1_w + 24, 292, uri_w, 62};
    app.gfx.fill(uri_box, gfx::kSurface);
    app.gfx.text_centered(uri, uri_box.x + uri_box.w / 2, 300,
                          gfx::FontSize::Body, gfx::kFocus);

    // Step 2.
    int t2_w = app.gfx.text_width(tr("and enter this code"), gfx::FontSize::Note);
    x = (gfx::kWidth - (44 + 24 + t2_w)) / 2;
    draw_step_box(app, "2", x, 392);
    app.gfx.text(tr("and enter this code"), x + 68, 398, gfx::FontSize::Note,
                 gfx::kTextDim);

    // The code, split 4+4 (or at the dash) to avoid read errors.
    std::string code = app.device_code.user_code;
    std::string left = code, right;
    size_t dash = code.find('-');
    if (dash != std::string::npos) {
        left = code.substr(0, dash);
        right = code.substr(dash + 1);
    } else if (code.size() > 4) {
        left = code.substr(0, code.size() / 2);
        right = code.substr(code.size() / 2);
    }
    int lw = spaced_code_width(app, left);
    int rw = spaced_code_width(app, right);
    int inner = lw + (right.empty() ? 0 : 48 + 24 + 48 + rw);
    // The code box and a QR of the same URL with the code already in it, as
    // one centred row: the phone camera is the fast path, typing the code the
    // fallback for anyone without one.
    constexpr int kQrSide = 288;
    constexpr int kQrGap = 64;
    const bool with_qr = !app.device_code.verification_uri_complete.empty();
    int box_w = inner + 160;
    int row_w = box_w + (with_qr ? kQrGap + kQrSide : 0);
    SDL_Rect box = {(gfx::kWidth - row_w) / 2, 480, box_w, 190};
    app.gfx.fill(box, gfx::kSurface);
    app.gfx.frame(box, gfx::kAccent, 4);
    int cx = box.x + 80;
    cx = draw_spaced_code(app, left, cx, box.y + 34);
    if (!right.empty()) {
        app.gfx.fill({cx + 48, box.y + box.h / 2 - 4, 24, 8}, gfx::kChipEdge);
        draw_spaced_code(app, right, cx + 48 + 24 + 48, box.y + 34);
    }

    if (with_qr) {
        SDL_Rect qr = {box.x + box.w + kQrGap, box.y + (box.h - kQrSide) / 2,
                       kQrSide, kQrSide};
        draw_qr(app.gfx, app.device_code.verification_uri_complete, qr);
        app.gfx.text_centered(tr("Or scan this with your phone"),
                              qr.x + kQrSide / 2, qr.y + kQrSide + 14,
                              gfx::FontSize::Small, gfx::kTextDim);
    }

    // Below the QR caption, not beside it: at 1080p the two would touch.
    app.gfx.spinner(gfx::kWidth / 2 - 140, 798, SDL_GetTicks());
    app.gfx.text(tr("Waiting for you to sign in…"), gfx::kWidth / 2 - 90, 790,
                 gfx::FontSize::Small, gfx::kTextDim);
    draw_hints(app, {{"ZL", "Settings · region bypass"}, {"B", "Exit"}});
}

// Grid geometry (card 1e): 6 columns of 230x345 covers from (170,220),
// 40px column gap, 72px row gap (room for the focused card's name plate).
constexpr int kColumns = 6;
constexpr int kCardW = 230;
constexpr int kCardH = 345;
constexpr int kGapX = 40;
constexpr int kGapY = 72;
constexpr int kGridX = 170;
constexpr int kGridY = 220;
constexpr int kRowsVisible = 2;

const char* kTabNames[kTabCount] = {"All games", "Browse", "Favorites",
                                    "History", "Consoles"};

const char* kQualityLabels[4] = {"720p", "1080p", "1080p high bitrate",
                                 "1440p"};
const char* kMappingLabels[2] = {"Positional (Switch A = Xbox B)",
                                 "Match labels (Switch A = Xbox A)"};
const char* kSharpnessLabels[4] = {"Off", "Low", "Medium", "High"};
const char* kUpscaleLabels[kUpscaleLevels] = {"Off", "1080p", "1440p", "2160p"};
const int kUpscaleLines[kUpscaleLevels] = {0, 1080, 1440, 2160};
const char* kUpscaleStyleLabels[2] = {"Clean", "Textured"};
const char* kInvertLabels[kInvertModes] = {"No", "Up and down",
                                           "Left and right", "Both"};
// Travel to the power of this: over 1, the first half of it does less.
const char* kCurveLabels[kCurves] = {"Very gentle", "Gentle", "Normal", "Quick",
                                     "Very quick"};
const float kCurveValues[kCurves] = {2.2f, 1.5f, 1.0f, 0.75f, 0.55f};
const char* kVisionLabels[kVisions] = {"Off", "Protanopia", "Deuteranopia",
                                      "Tritanopia"};
const char* kCornerLabels[kCorners] = {"Top right", "Top left", "Bottom right",
                                      "Bottom left"};
const char* kStrengthLabels[kStrengths] = {"Faint", "Medium", "Strong"};
const char* kGyroLabels[kGyroModes] = {"Off", "While aiming (LT)", "Always"};
const char* kGyroSpeedLabels[kGyroSpeeds] = {"Very low", "Low", "Medium",
                                             "High", "Very high"};
// The turn, in degrees a second, that is the stick all the way.
const float kGyroSpeedValues[kGyroSpeeds] = {360.0f, 240.0f, 160.0f, 110.0f,
                                             70.0f};
const char* kMouseLabels[kMouseModes] = {"Off", "Right stick", "Mouse"};
// What it has to move in a second, in the console's units, to be the stick all
// the way; and how much of it goes to the game when it is a mouse.
const float kMouseSpeedValues[kGyroSpeeds] = {4200.0f, 3000.0f, 2100.0f,
                                              1500.0f, 1000.0f};
const float kMouseScaleValues[kGyroSpeeds] = {0.5f, 0.75f, 1.0f, 1.5f, 2.25f};
const char* kPadLabels[kPadButtons] = {
    "A", "B", "X", "Y", "L3", "R3", "L", "R", "ZL", "ZR", "+", "-",
    "D-pad left", "D-pad up", "D-pad right", "D-pad down"};
const char* kXboxLabels[kXboxButtons] = {
    "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Menu", "View", "L3", "R3",
    "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Nothing",
    "Shortcuts wheel"};
// Deadzone as a fraction of full stick travel. Below the threshold the axis
// reports zero; above it, travel is rescaled so the stick still reaches full
// deflection at the edge instead of just losing its first few percent.
const char* kDeadzoneLabels[kDeadzoneLevels] = {"Off", "Low", "Medium", "High",
                                                "Very high"};
const float kDeadzoneValues[kDeadzoneLevels] = {0.0f, 0.08f, 0.15f, 0.22f,
                                                0.30f};
// How the Xbox guide (nexus) button is produced. The Switch has no spare
// physical button for it, so every choice trades away some input (#59):
// L3 + R3 conflicts with games using both stick clicks, ZL + ZR + Plus
// leaves the sticks untouched, Hold View delays View taps to release.
const char* kNexusLabels[kNexusModes] = {"L3 + R3", "ZL + ZR + Plus",
                                         "Hold View", "Off"};

const HomeConsole& selected_console(const App& app) {
    return app.consoles[std::clamp(
        app.console_cursor, 0, static_cast<int>(app.consoles.size()) - 1)];
}

std::string power_label(const HomeConsole& console) {
    return trc("power", console.power_state);
}

std::string console_label(const App& app) {
    if (app.consoles.empty()) return tr("Your Xbox");
    const HomeConsole& console = selected_console(app);
    return console.name.empty() ? tr("Your Xbox") : console.name;
}

// While a game is on, the console must neither dim the screen nor go to sleep
// for lack of presses: a long cutscene has none. This is what video players
// tell it, so it applies as to one.
void keep_awake(bool on) {
    static bool is_on = false;
    if (on == is_on) return;
    is_on = on;
#ifdef __SWITCH__
    appletSetMediaPlaybackState(on);
#endif
}

// Start the stream against the chosen target. launch_game must already be
// set (a game for xCloud; a pseudo-entry named after the console for home).
void launch_stream(App& app, bool home) {
    app.launching_home = home && !app.consoles.empty();
    app.play_settings = settings_for(app, app.launch_game.title_id);
    app.play_handheld = is_handheld();
    app.pointer.hide();
    app.menu = {};
    app.menu.style = gfx::palette;  // it changes when the video comes
    app.captures = list_captures(app.launch_game.title_id);
    app.touches.clear();
    app.finger_in_game = false;
    app.loading.start();
    app.queue_state = CloudInfo::State::None;
    app.load_shown = app.load_timed = true;
    // What the loading screen shows of the game.
    app.achievements = nullptr;
    app.store_pages->open(app.launch_game.product_id,
                          kUiLanguageLocales[ui_language()],
                          app.auth->xbox_live_token(),
                          app.launch_game.xbox_title_id);
    cancel_refresh(app);
    app.cloud->rest();
#ifdef GNX_NATIVE_STREAM
    QualityTier tier = static_cast<QualityTier>(app.play_settings.quality);
    const char* locale = kLanguageCodes[app.play_settings.language];
    app.engine->set_audio_gain(app.play_settings.volume);
    app.engine->set_pacing(app.play_settings.smooth ? stream::VideoPacing::Smooth
                                               : stream::VideoPacing::Steady);
    app.engine->set_sharpness(app.play_settings.sharpness);
    app.engine->set_upscale(kUpscaleLines[app.play_settings.upscale],
                            app.play_settings.upscale_style == 1);
    if (!app.layer)
        app.layer = std::make_unique<layer::Layer>(
            [&app](int px) { return app.gfx.open_font(px); });
    app.layer->show({});
    app.engine->set_layer(app.layer.get());
    app.engine->set_place({});
    app.engine->set_look(app.play_settings.look);
    app.engine->set_touch(app.play_settings.touch);
    if (app.launching_home)
        app.engine->start_home(selected_console(app).server_id, tier, locale);
    else
        app.engine->start(app.launch_game.title_id, tier, locale,
                          app.launch_game.needs_ad_offering());
    app.stream_hint_until = SDL_GetTicks() + 8000;
    app.scene = Scene::Stream;
#endif
}

void draw_loading(App& app) {
    draw_header(app);
    app.gfx.fill({kGridX, 124, 220, 38}, gfx::kSurface);
    // Skeleton: each card one step closer to the background, hinting at
    // content loading in.
    for (int i = 0; i < 6; ++i) {
        auto fade = [i](Uint8 from, Uint8 to) {
            return static_cast<Uint8>(from + (to - from) * i / 7);
        };
        app.gfx.fill({kGridX + i * (kCardW + kGapX), kGridY, kCardW, kCardH},
                     {fade(gfx::kSurface.r, gfx::kBg.r),
                      fade(gfx::kSurface.g, gfx::kBg.g),
                      fade(gfx::kSurface.b, gfx::kBg.b)});
    }
    app.gfx.spinner(gfx::kWidth / 2, 700, SDL_GetTicks());
    app.gfx.text_centered(app.status, gfx::kWidth / 2, 744,
                          gfx::FontSize::Note, gfx::kTextDim);
}

// How a card streams, in two words for its bottom edge. Only shown when the
// answer is not the obvious one: either the account cannot launch it, or it
// launches ad-supported rather than from the library proper.
const char* availability_badge(const Game& game) {
    if (game.ad_supported) return tr("Free · ads");
    if (game.subscription) return "Game Pass";
    return tr("Unavailable");
}

// The same answer with room to breathe, for the detail screen's meta chips.
// A title can qualify several ways at once, so this fills a small list.
std::vector<std::pair<std::string, gfx::Color>> availability_chips(
    const Game& game) {
    std::vector<std::pair<std::string, gfx::Color>> chips;
    if (game.owned) chips.push_back({tr("You own it"), gfx::kFocus});
    if (game.in_subscription)
        chips.push_back({tr("In your Game Pass"), gfx::kFocus});
    else if (game.subscription && !game.needs_ad_offering())
        // A title you can already stream free with ads is not "missing" a
        // subscription; leading with what it needs would just be wrong.
        chips.push_back({tr("Needs Game Pass"), gfx::kWarn});
    // The session cap that comes with ad-supported play is spelled out in the
    // footnote instead: chips share one row with quality and favorite, and a
    // title can be owned, in the catalog and ad-supported all at once.
    if (game.ad_supported)
        chips.push_back({game.needs_ad_offering() ? tr("Free with ads")
                                                  : tr("Ad-supported"),
                         gfx::kWarn});
    if (chips.empty())
        chips.push_back({tr("Not available to this account"), gfx::kError});
    return chips;
}

std::string fit_text(App& app, std::string text, gfx::FontSize size,
                     int max_width);

// Names a game's pictures in the cache. Editions and add-ons that share a
// title id must not end up with each other's.
std::string picture_key(const App& app, const Game& game) {
    return app.shared_ids.count(game.title_id)
               ? game.title_id + "." + game.product_id
               : game.title_id;
}

// One library card. The focused card scales 1.08x (230x345 -> 248x372,
// centered), gets border+glow and a name plate under it (card 1a layer 1+4).
void draw_card(App& app, const Game& game, const SDL_Rect& card,
               bool focused) {
    SDL_Rect dst = card;
    if (focused) dst = {card.x - 9, card.y - 13, kCardW + 18, kCardH + 27};

    // Catalog hits arrive with an id and nothing else; resolve the name (and
    // with it the box art) for the cards actually on screen, like covers do.
    if (game.name.empty()) app.names->request(game);

    SDL_Texture* cover = app.covers->get(picture_key(app, game),
                                          game.box_art_url);
    if (cover)
        app.gfx.draw_texture(cover, dst);
    else
        draw_cover_fallback(app, game, dst, gfx::FontSize::Huge);

    // A search hit this account cannot launch is dimmed and labelled with
    // what it would take, so the grid never mixes "play this" with "you
    // can't play this" silently (#41). Ad-supported titles are playable, so
    // they keep their colour but still say how they stream.
    if (!game.playable() || game.needs_ad_offering()) {
        if (!game.playable())
            app.gfx.fill(dst, {gfx::kBg.r, gfx::kBg.g, gfx::kBg.b, 150});
        const char* badge = availability_badge(game);
        SDL_Rect plate = {dst.x, dst.y + dst.h - 44, dst.w, 44};
        app.gfx.fill(plate, gfx::kBar);
        app.gfx.text_centered(badge, plate.x + plate.w / 2, plate.y + 8,
                              gfx::FontSize::Small,
                              game.subscription || game.ad_supported
                                  ? gfx::kWarn
                                  : gfx::kError);
    }

    // What you were playing, and for how long everything in History was.
    const bool continued = app.tab == LibraryTab::All && app.query.empty() &&
                           is_continued(app, game);
    const std::string played =
        app.tab == LibraryTab::History && game.playable() &&
                !game.needs_ad_offering()
            ? played_text(app.play_log.of(game.title_id).seconds)
            : "";
    if (continued || !played.empty()) {
        SDL_Rect plate = {dst.x, dst.y + dst.h - 44, dst.w, 44};
        app.gfx.fill(plate, continued ? gfx::kAccent : gfx::kBar);
        app.gfx.text_centered(continued ? tr("Continue") : played,
                              plate.x + plate.w / 2, plate.y + 8,
                              gfx::FontSize::Small,
                              continued ? gfx::kOnAccent : gfx::kText);
    }

    if (continued || !played.empty()) {
    } else if (leaves_game_pass(game)) {
        SDL_Rect plate = {dst.x, dst.y + dst.h - 44, dst.w, 44};
        app.gfx.fill(plate, gfx::kBar);
        std::string date = pretty_date(game.leaving);
        date.resize(std::max<size_t>(date.size(), 5) - 5);  // not the year
        app.gfx.text_centered(
            fit_text(app, tr("Leaves ") + date, gfx::FontSize::Small,
                     plate.w - 8),
            plate.x + plate.w / 2, plate.y + 8, gfx::FontSize::Small,
            gfx::kWarn);
    }
    if (game.fresh) {
        const int w = app.gfx.text_width(tr("New"), gfx::FontSize::Small) + 24;
        SDL_Rect tag = {dst.x + dst.w - w - 8, dst.y + 8, w, 44};
        app.gfx.fill(tag, gfx::kAccent);
        app.gfx.text_centered(tr("New"), tag.x + w / 2, tag.y + 6,
                              gfx::FontSize::Small, gfx::kOnAccent);
    }

    if (is_favorite(app, game.title_id)) {
        SDL_Rect badge = {dst.x + 8, dst.y + 8, 44, 44};
        app.gfx.fill(badge, gfx::kWarn);
        app.gfx.text_centered("★", badge.x + 22, badge.y + 6,
                              gfx::FontSize::Small, gfx::kBg);
    }

    if (focused) {
        draw_focus_frames(app, dst);
        SDL_Rect plate = {card.x - 18, card.y + kCardH + 14, kCardW + 36, 44};
        app.gfx.fill(plate, gfx::kSurface);
        const std::string& label =
            game.name.empty() ? game.title_id : game.name;
        app.gfx.text_centered(
            fit_text(app, label, gfx::FontSize::Small, plate.w - 12),
            plate.x + plate.w / 2, plate.y + 8, gfx::FontSize::Small,
            gfx::kText);
    }
}

// Empty-state pattern (card 1l): big glyph box + title + instruction with
// the relevant button chip embedded in the line.
void draw_empty_state(App& app, const std::string& glyph, gfx::Color glyph_col,
                      const std::string& title_text,
                      const std::string& pre_text, const char* chip_key,
                      const std::string& post_text) {
    const std::string title = tr(title_text), pre = tr(pre_text),
                      post = tr(post_text);
    if (!glyph.empty()) {
        SDL_Rect box = {gfx::kWidth / 2 - 60, 380, 120, 120};
        app.gfx.fill(box, gfx::kSurface);
        app.gfx.text_centered(glyph, box.x + 60, box.y + 28,
                              gfx::FontSize::Title, glyph_col);
    }
    app.gfx.text_centered(title, gfx::kWidth / 2, 540, gfx::FontSize::Body,
                          gfx::kText);
    int pre_w = app.gfx.text_width(pre, gfx::FontSize::Note);
    int post_w = app.gfx.text_width(post, gfx::FontSize::Note);
    int cw = chip_key ? chip_width(app, chip_key) : 0;
    int total = pre_w + (chip_key ? 14 + cw + 14 : 0) + post_w;
    int x = (gfx::kWidth - total) / 2;
    x += app.gfx.text(pre, x, 616, gfx::FontSize::Note, gfx::kTextDim);
    if (chip_key) {
        draw_chip(app, chip_key, x + 14, 612, false);
        x += 14 + cw + 14;
    }
    app.gfx.text(post, x, 616, gfx::FontSize::Note, gfx::kTextDim);
}

// Cut a line to the pixels available, never inside a UTF-8 character.
std::string fit_text(App& app, std::string text, gfx::FontSize size,
                     int max_width) {
    if (app.gfx.text_width(text, size) <= max_width) return text;
    while (!text.empty() &&
           app.gfx.text_width(text + "…", size) > max_width) {
        while (text.size() > 1 &&
               (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80)
            text.pop_back();
        text.pop_back();
    }
    return text + "…";
}

// ---- the library in a style (skin.hpp) ---------------------------------------

// What the library lists: the count on its top line.
std::string library_counter(App& app);

std::string clock_text() {
    const std::time_t now = std::time(nullptr);
    char text[8] = "";
    if (const std::tm* tm = std::localtime(&now))
        std::strftime(text, sizeof(text), "%H:%M", tm);
    return text;
}

int battery_percent() {
#ifdef __SWITCH__
    static bool ready = R_SUCCEEDED(psmInitialize());
    static Uint32 next = 0;
    static int percent = -1;
    if (ready && static_cast<Sint32>(SDL_GetTicks() - next) >= 0) {
        next = SDL_GetTicks() + 15000;
        u32 charge = 0;
        percent = R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))
                      ? static_cast<int>(charge)
                      : -1;
    }
    return percent;
#else
    return 76;  // desktop stub for testing
#endif
}

// The store serves any size asked for; two of each are enough for a game
// drawn as a thumbnail and as a case, and keep the thumbnails sharp.
const Covers::Image* game_poster(App& app, const Game& game, float height) {
    const std::string& url = game.box_art_url;
    const size_t query = url.rfind("?h=300");
    if (height > 380 && query != std::string::npos) {
        const Covers::Image* big = app.covers->picture(
            picture_key(app, game) + ".big", url.substr(0, query) + "?h=720");
        return big ? big : app.covers->ready(picture_key(app, game));
    }
    return app.covers->picture(picture_key(app, game), url);
}

const Covers::Image* game_icon(App& app, const Game& game, float height) {
    if (game.tile_url.empty()) return game_poster(app, game, height);
    if (height > 240) {
        const Covers::Image* big = app.covers->picture(
            picture_key(app, game) + ".tile480", game.tile_url + "?w=480");
        return big ? big : app.covers->ready(picture_key(app, game) + ".tile200");
    }
    return app.covers->picture(picture_key(app, game) + ".tile200",
                               game.tile_url + "?w=200");
}

// The selected game's wide picture, once the cursor has rested on it: they
// are ten times the size of a cover.
const Covers::Image* game_hero(App& app, const Game& game) {
    if (game.hero_url.empty()) return nullptr;
    const std::string key = picture_key(app, game) + ".hero";
    if (app.hero_id != key) {
        app.hero_id = key;
        app.hero_since = SDL_GetTicks();
    }
    if (SDL_GetTicks() - app.hero_since < 250) return app.covers->ready(key);
    return app.covers->picture(key, game.hero_url + "?w=1280", true);
}

std::string game_tag_list(const Game& game, char group, size_t most) {
    std::string list;
    for (const std::string& tag : game.tags) {
        if (tag[0] != group || most == 0) continue;
        --most;
        list += (list.empty() ? "" : ", ") + filter_label(tag);
    }
    return list;
}

// What a style can write about a game. The names are the ones the styles use
// (they were made for a loader of installed games): what stands behind each
// is the nearest thing a cloud game has.
std::string game_fact(App& app, const Game& game, const std::string& field) {
    auto dated = [](const char* what, const std::string& iso) {
        std::string date = pretty_date(iso);
        return date.empty() ? date : tr(what) + date;
    };
    if (field == "title") return game.name.empty() ? game.title_id : game.name;
    if (field == "publisher") return game.publisher;
    if (field == "file") return game.title_id;  // its pictures, on the card
    if (field == "kind") return game_tag_list(game, 'g', 2);
    if (field == "version") return dated("Released ", game.released);
    if (field == "size") return dated("Added ", game.added);
    if (field == "id") return game_tag_list(game, 'm', 2);
    if (field == "start")
        return leaving_soon(game) ? dated("Leaves ", game.leaving) : "";
    if (field == "slot") {
        if (game.owned) return tr("You own it");
        if (game.in_subscription) return "Game Pass";
        return game.ad_playable ? tr("Free with ads") : "";
    }
    if (field == "error")
        return game.playable()     ? ""
               : game.subscription ? tr("Needs Game Pass")
                                   : tr("Not available to this account");
    if (field == "source")
        return std::string("xCloud ") + tr(kQualityLabels[general_settings(app, is_handheld()).quality]);
    if (field == "played") return played_line(app, game);
    if (field == "line") {
        std::string line = is_continued(app, game) ? tr("Continue")
                           : game.fresh            ? tr("New")
                                                   : "";
        const std::string played = played_line(app, game);
        if (!played.empty()) line += (line.empty() ? "" : "  ·  ") + played;
        for (const char* part : {"publisher", "kind", "slot", "error"}) {
            std::string text = game_fact(app, game, part);
            if (!text.empty()) line += (line.empty() ? "" : "  ·  ") + text;
        }
        return line;
    }
    return "";
}

SwitchFrontend::Ui::u32 skin_color(gfx::Color c) {
    return SwitchFrontend::Ui::MakeColor(c.r, c.g, c.b, c.a);
}

void draw_skin(App& app, float dt) {
    SkinView view;
    int tabs = app.consoles.empty() ? kTabCount - 1 : kTabCount;
    for (int t = 0; t < tabs; ++t) view.tabs.push_back(tr(kTabNames[t]));
    view.tab = static_cast<int>(app.tab);
    view.battery = battery_percent();
    view.spin = app.spin;
    view.key = std::to_string(view.tab) + "/" + app.query;

    if (app.tab == LibraryTab::Consoles) {
        view.count = static_cast<int>(app.consoles.size());
        view.selected = app.console_cursor;
        view.key += "/" + std::to_string(view.count);
        view.item = [&app](int index, float, float) {
            const HomeConsole& console = app.consoles[index];
            SwitchFrontend::Ui::ShelfItem item;
            item.title = console.name.empty() ? tr("Your Xbox") : console.name;
            item.publisher = console.console_type;
            item.color = skin_color(gfx::palette.accent);
            item.back_text = {tr("Remote play over your network"),
                              trf("Power: {}", power_label(console))};
            return item;
        };
        view.fact = [&app](int index, const std::string& field) {
            const HomeConsole& console = app.consoles[index];
            if (field == "title")
                return console.name.empty() ? std::string(tr("Your Xbox"))
                                            : console.name;
            if (field == "publisher") return console.console_type;
            if (field == "kind" || field == "source")
                return std::string(tr("Remote play"));
            if (field == "slot") return power_label(console);
            if (field == "line")
                return console.console_type + "  ·  " + power_label(console) +
                       "  ·  " + tr("local network");
            return std::string();
        };
    } else {
        view.count = static_cast<int>(app.visible.size());
        view.selected = app.cursor;
        view.counter = library_counter(app);
        view.key += "/" + std::to_string(static_cast<int>(app.browse.sort)) +
                    "/" + std::to_string(app.browse.tags.size()) + "/" +
                    std::to_string(view.count);
        if (app.tab == LibraryTab::Browse) {
            view.empty_title = tr("No games match");
            view.empty_text = tr("Press - to change the filters");
        } else if (!app.query.empty()) {
            view.empty_title =
                trf("\"{}\" isn't on Xbox Cloud Gaming", app.query);
            view.empty_text = tr("Press Y to search again");
        } else if (app.tab == LibraryTab::Favorites) {
            view.empty_title = tr("No favorites yet");
            view.empty_text = tr("Press X on any game to pin it here");
        } else if (app.tab == LibraryTab::History) {
            view.empty_title = tr("Nothing played yet");
            view.empty_text = tr("Games you launch appear here");
        } else {
            view.empty_title = tr("No games available for this account");
            view.empty_text = tr("Press ZR to refresh your library");
        }
        if (view.count > 0 && app.skin.wants_hero())
            view.hero = game_hero(app, app.games[app.visible[app.cursor]]);
        view.item = [&app](int index, float cover, float icon) {
            const Game& game = app.games[app.visible[index]];
            if (game.name.empty()) app.names->request(game);
            SwitchFrontend::Ui::ShelfItem item;
            item.title = game.name.empty() ? game.title_id : game.name;
            item.publisher = game.publisher;
            if (icon > 0) item.icon = game_icon(app, game, icon);
            if (cover > 0) item.cover = game_poster(app, game, cover);
            item.color = skin_color(cover_hue(game.title_id));
            item.dimmed = !game.playable();
            item.star = is_favorite(app, game.title_id);
            for (const char* field :
                 {"played", "kind", "slot", "error", "size", "version",
                  "start", "id"}) {
                std::string text = game_fact(app, game, field);
                if (!text.empty()) item.back_text.push_back(std::move(text));
            }
            return item;
        };
        view.fact = [&app](int index, const std::string& field) {
            return game_fact(app, app.games[app.visible[index]], field);
        };
    }
    app.skin.draw(app.gfx, view, dt);
    app.hint_hits.clear();  // its buttons are the style's own
}

std::string library_counter(App& app) {
    std::string info;
    if (app.tab == LibraryTab::Browse) {
        // Filters first: on a narrow line they are what must not be cut off.
        int picks = static_cast<int>(app.browse.tags.size());
        if (picks > 0)
            info = trn("filter", "filters", picks) + "  ·  ";
        info += tr(kSortLabels[static_cast<int>(app.browse.sort)]);
        if (!app.query.empty()) info += "  ·  \"" + app.query + "\"";
    } else if (!app.query.empty()) {
        int extra = static_cast<int>(app.visible.size()) - app.playable_visible;
        if (extra > 0)
            info = trf("{} in catalog", std::to_string(extra)) + "  ·  ";
        info += "\"" + app.query + "\"";
    }
    return info;
}

void draw_library(App& app, float dt) {
    if (!app.skin.classic()) return draw_skin(app, dt);

    // Row 1: identity (logo left, gamertag + source chip right). The source
    // chip only exists when a console is linked (card 1e visibility rule).
    draw_header(app);
    int right = gfx::kWidth - kMargin;
    if (!app.gamertag.empty()) {
        int gt_w = app.gfx.text_width(app.gamertag, gfx::FontSize::Small);
        app.gfx.text(app.gamertag, right - gt_w, 56, gfx::FontSize::Small,
                     gfx::kTextDim);
        right -= gt_w + 28;
    }
    if (!app.consoles.empty()) {
        std::string label =
            app.settings.source == 2
                ? console_label(app)
                : std::string("xCloud · ") +
                      tr(kQualityLabels[general_settings(app, is_handheld()).quality]);
        int lw = app.gfx.text_width(label, gfx::FontSize::Small);
        SDL_Rect chip = {right - (lw + 64), 48, lw + 64, 44};
        app.gfx.fill(chip, gfx::kSurface);
        app.gfx.fill({chip.x + 20, chip.y + 16, 12, 12}, gfx::kFocus);
        app.gfx.text(label, chip.x + 44, chip.y + 6, gfx::FontSize::Small,
                     gfx::kText);
    }

    // Consoles tab: one card per linked Xbox — pick one to stream.
    auto draw_console_cards = [&app]() {
        for (int i = 0; i < static_cast<int>(app.consoles.size()) && i < 3;
             ++i) {
            const HomeConsole& console = app.consoles[i];
            bool focused = i == app.console_cursor;
            SDL_Rect card = {kGridX + i * (560 + 56), 300, 560, 380};
            app.gfx.fill(card, focused ? gfx::kSurfaceHi : gfx::kSurface);
            SDL_Rect icon = {card.x + 48, card.y + 56, 72, 72};
            app.gfx.fill(icon, focused ? gfx::kAccent : gfx::kChip);
            if (!focused) app.gfx.frame(icon, gfx::kChipEdge, 2);
            app.gfx.text_centered("⌂", icon.x + 36, icon.y + 14,
                                  gfx::FontSize::Body,
                                  focused ? gfx::kOnAccent : gfx::kTextDim);
            app.gfx.text(console.name.empty() ? tr("Your Xbox") : console.name,
                         card.x + 48, card.y + 164, gfx::FontSize::Body,
                         gfx::kText);
            app.gfx.text(tr("Remote play from"), card.x + 48, card.y + 220,
                         gfx::FontSize::Note, gfx::kTextDim);
            app.gfx.text(console.console_type, card.x + 48, card.y + 260,
                         gfx::FontSize::Note, gfx::kTextDim);
            bool on = console.power_state == "On";
            app.gfx.fill({card.x + 48, card.y + 322, 12, 12},
                         on ? gfx::kFocus : gfx::kWarn);
            app.gfx.text(power_label(console) + " · " + tr("local network"),
                         card.x + 72, card.y + 312, gfx::FontSize::Small,
                         gfx::kTextDim);
            app.row_hits.push_back({card, i});
            if (focused) draw_focus_frames(app, card);
        }
    };

    // Row 2: navigation — L/R chips hugging the tabs (the hint lives where it
    // acts), active tab kText + 5px accent underline, idle tabs kFaint.
    int tx = kGridX;
    draw_chip(app, "L", tx, 128, false);
    tx += chip_width(app, "L") + 44;
    int tabs = app.consoles.empty() ? kTabCount - 1 : kTabCount;
    for (int t = 0; t < tabs; ++t) {
        bool active = static_cast<int>(app.tab) == t;
        int w = app.gfx.text(tr(kTabNames[t]), tx, 124, gfx::FontSize::Body,
                             active ? gfx::kText : gfx::kFaint);
        app.row_hits.push_back({{tx - 16, 118, w + 32, 70}, t});
        if (active) app.gfx.fill({tx, 176, w, 5}, gfx::kAccent);
        tx += w + 44;
    }
    draw_chip(app, "R", tx, 128, false);

    if (app.tab == LibraryTab::Consoles) {
        std::string info =
            trn("console", "consoles", static_cast<int>(app.consoles.size()));
        app.gfx.text(info,
                     gfx::kWidth - kGridX -
                         app.gfx.text_width(info, gfx::FontSize::Small),
                     138, gfx::FontSize::Small, gfx::kFaint);
        draw_console_cards();
        draw_hints(app, {{"A", "Connect", true},
                         {"L R", "Tabs"},
                         {"ZR", "Refresh"},
                         {"ZL", "Settings"},
                         {"+", "Exit"}});
        return;
    }

    std::string info =
        trn("game", "games", static_cast<int>(app.visible.size()));
    if (app.tab == LibraryTab::Browse) {
        // Filters first: on a narrow line they are what must not be cut off.
        int picks = static_cast<int>(app.browse.tags.size());
        if (picks > 0)
            info += "  ·  " + trn("filter", "filters", picks);
        info += std::string("  ·  ") +
                tr(kSortLabels[static_cast<int>(app.browse.sort)]);
        if (!app.query.empty()) info += "  ·  \"" + app.query + "\"";
    } else if (!app.query.empty()) {
        // With a query the count mixes the library with the wider catalog;
        // spell the split out instead of implying they are all playable.
        int extra = static_cast<int>(app.visible.size()) - app.playable_visible;
        info = trf("{} playable", std::to_string(app.playable_visible));
        if (extra > 0)
            info += "  ·  " + trf("{} in catalog", std::to_string(extra));
        info += "  ·  \"" + app.query + "\"";
    }
    info = fit_text(app, info, gfx::FontSize::Small,
                    gfx::kWidth - kGridX - (tx + chip_width(app, "R") + 32));
    app.gfx.text(info,
                 gfx::kWidth - kGridX -
                     app.gfx.text_width(info, gfx::FontSize::Small),
                 138, gfx::FontSize::Small, gfx::kFaint);

    if (app.visible.empty()) {
        if (app.tab == LibraryTab::Browse)
            draw_empty_state(app, "", gfx::kText, "No games match",
                             "Press", "-", "to change the filters");
        else if (!app.query.empty())
            // Searching the whole catalog turns "nothing found" into a real
            // answer: the title is not on xCloud at all (#41).
            draw_empty_state(app, "", gfx::kText,
                             trf("\"{}\" isn't on Xbox Cloud Gaming", app.query),
                             "Not with Game Pass or as a game you own · press",
                             "Y", "to search again");
        else if (app.tab == LibraryTab::Favorites)
            draw_empty_state(app, "★", gfx::kWarn, "No favorites yet",
                             "Press", "X", "on any game to pin it here");
        else if (app.tab == LibraryTab::History)
            draw_empty_state(app, "…", gfx::kTextDim, "Nothing played yet",
                             "Games you launch appear here", nullptr, "");
        else
            draw_empty_state(app, "", gfx::kText,
                             "No games available for this account",
                             "Press", "ZR", "to refresh your library");
    }

    // Draw the focused card last so its scale/glow overlaps neighbours.
    int first_row = std::max(0, app.cursor / kColumns - (kRowsVisible - 1));
    int focused_slot = -1;
    for (int slot = 0; slot < kColumns * (kRowsVisible + 1); ++slot) {
        int index = first_row * kColumns + slot;
        if (index >= static_cast<int>(app.visible.size())) break;
        int column = slot % kColumns;
        int row = slot / kColumns;
        SDL_Rect card = {kGridX + column * (kCardW + kGapX),
                         kGridY + row * (kCardH + kGapY), kCardW, kCardH};
        if (card.y + 40 > kFooterY) break;
        app.row_hits.push_back({card, index});
        if (index == app.cursor) {
            focused_slot = slot;
            continue;
        }
        draw_card(app, app.games[app.visible[index]], card, false);
    }
    if (focused_slot >= 0) {
        int column = focused_slot % kColumns;
        int row = focused_slot / kColumns;
        SDL_Rect card = {kGridX + column * (kCardW + kGapX),
                         kGridY + row * (kCardH + kGapY), kCardW, kCardH};
        draw_card(app, app.games[app.visible[app.cursor]], card, true);
    }

    std::vector<Hint> hints = {{"A", "Details", true},
                               {"LS", "Random"},
                               {"X", "Favorite"},
                               {"Y", "Search"},
                               {"ZR", "Refresh"},
                               {"ZL", "Settings"},
                               {"+", "Exit"}};
    if (app.tab == LibraryTab::Browse)
        hints.insert(hints.begin() + 1, {"-", "Sort & filter"});
    draw_hints(app, hints);
}

// ---- Sort & filter panel (Browse tab) --------------------------------------
// Two columns: the groups on the left (sort order first), the highlighted
// group's options on the right. Picks apply as they are made.
constexpr int kFilterY = 160;
constexpr int kFilterPitch = 63;
constexpr int kFilterRowH = 57;
constexpr int kFilterRows = 13;  // rows on screen per column
constexpr int kFilterGroupX = kMargin;
constexpr int kFilterGroupW = 600;
constexpr int kFilterOptionX = kFilterGroupX + kFilterGroupW + 40;
constexpr int kFilterOptionW = gfx::kWidth - kMargin - kFilterOptionX;

// The combinations the user saved are one more group, first in the list: its
// tags are "*:" and the place in saved_filters.
constexpr char kSavedPrefix = '*';

bool same_filters(const BrowseState& a, const BrowseState& b) {
    return a.sort == b.sort && a.tags.size() == b.tags.size() &&
           std::is_permutation(a.tags.begin(), a.tags.end(), b.tags.begin());
}

int saved_index(const std::string& tag) { return std::atoi(tag.c_str() + 2); }

bool filter_picked(const App& app, const FilterOption& option) {
    if (option.tag[0] != kSavedPrefix) return app.browse.selected(option.tag);
    return same_filters(app.browse,
                        app.saved_filters[saved_index(option.tag)].state);
}

bool on_saved_filter(const App& app) {
    return app.filter_in_options && app.filter_row > 0 &&
           app.filter_groups[app.filter_row - 1].prefix == kSavedPrefix;
}

int filter_option_count(const App& app) {
    return app.filter_row == 0
               ? kSortOrders
               : static_cast<int>(
                     app.filter_groups[app.filter_row - 1].options.size());
}

// Scroll just enough to keep the option cursor on screen, so a list being
// tapped does not move under the finger.
void scroll_filter_options(App& app) {
    app.filter_scroll =
        std::clamp(app.filter_scroll, app.filter_option - kFilterRows + 1,
                   app.filter_option);
    app.filter_scroll =
        std::clamp(app.filter_scroll, 0,
                   std::max(0, filter_option_count(app) - kFilterRows));
}

// Re-run the filter and refresh the per-option counts after any change.
void refresh_filters(App& app) {
    apply_filter(app);
    app.filter_groups =
        build_filter_groups(app.games, app.browse, search_key(app.query));
    if (!app.saved_filters.empty()) {
        FilterGroup saved{"Saved", kSavedPrefix, {}};
        for (size_t i = 0; i < app.saved_filters.size(); ++i)
            saved.options.push_back(
                {std::string(1, kSavedPrefix) + ":" + std::to_string(i),
                 app.saved_filters[i].name,
                 static_cast<int>(browse_games(app.games,
                                               app.saved_filters[i].state,
                                               search_key(app.query))
                                      .size())});
        app.filter_groups.insert(app.filter_groups.begin(), std::move(saved));
    }
    app.filter_row = std::clamp(app.filter_row, 0,
                                static_cast<int>(app.filter_groups.size()));
    app.filter_option =
        std::clamp(app.filter_option, 0, filter_option_count(app) - 1);
    scroll_filter_options(app);
}

// Highlight a group; its first pick (or the top) becomes the option cursor.
void select_filter_row(App& app, int row) {
    app.filter_row = row;
    app.filter_option = app.filter_scroll = 0;
    if (row == 0) {
        app.filter_option = static_cast<int>(app.browse.sort);
    } else {
        const auto& options = app.filter_groups[row - 1].options;
        for (int i = static_cast<int>(options.size()) - 1; i >= 0; --i)
            if (filter_picked(app, options[i])) app.filter_option = i;
    }
    scroll_filter_options(app);
}

void open_filters(App& app) {
    app.filter_in_options = false;
    refresh_filters(app);
    select_filter_row(app, app.filter_row);
    app.scene = Scene::Filters;
}

void close_filters(App& app) {
    save_browse_state(app.browse);
    app.scene = Scene::Library;
}

void activate_filter_option(App& app) {
    if (app.filter_row == 0) {
        app.browse.sort = static_cast<SortOrder>(app.filter_option);
    } else {
        const std::string tag = app.filter_groups[app.filter_row - 1]
                                    .options[app.filter_option].tag;
        if (tag[0] == kSavedPrefix)
            app.browse = app.saved_filters[saved_index(tag)].state;
        else
            app.browse.toggle(tag);
    }
    app.cursor = 0;
    refresh_filters(app);
}

// Asks for a name and keeps what is picked under it; a name already used is
// saved over.
void save_filters(App& app) {
    std::string name;  // suggested: what it picks, or else how it sorts
    for (const std::string& tag : app.browse.tags)
        if (name.size() < 40)
            name += (name.empty() ? "" : ", ") + filter_label(tag);
    if (name.empty()) name = tr(kSortLabels[static_cast<int>(app.browse.sort)]);
    bool accepted = false;
    name = keyboard_input(name, "A name for these filters", &accepted);
    if (!accepted || name.find_first_not_of(' ') == std::string::npos) return;
    auto same = std::find_if(
        app.saved_filters.begin(), app.saved_filters.end(),
        [&name](const SavedFilters& saved) { return saved.name == name; });
    if (same != app.saved_filters.end())
        same->state = app.browse;
    else
        app.saved_filters.push_back({name, app.browse});
    store_saved_filters(app.saved_filters);
    refresh_filters(app);
    select_filter_row(app, 1);
    app.filter_in_options = true;
}

void forget_filters(App& app) {
    app.saved_filters.erase(app.saved_filters.begin() + app.filter_option);
    store_saved_filters(app.saved_filters);
    if (app.saved_filters.empty()) app.filter_in_options = false;
    refresh_filters(app);
    if (app.saved_filters.empty()) select_filter_row(app, 0);
}

void draw_filters(App& app) {
    app.gfx.text(tr("Sort & filter"), kMargin, 48, gfx::FontSize::Title,
                 gfx::kText);
    std::string total =
        trn("game", "games", static_cast<int>(app.visible.size()));
    if (!app.query.empty()) total += "  ·  \"" + app.query + "\"";
    total = fit_text(app, total, gfx::FontSize::Body, 900);
    app.gfx.text(total,
                 gfx::kWidth - kMargin -
                     app.gfx.text_width(total, gfx::FontSize::Body),
                 60, gfx::FontSize::Body, gfx::kTextDim);

    auto draw_row = [&app](const SDL_Rect& row, bool current, bool focused) {
        app.gfx.fill(row, current ? gfx::kSurfaceHi : gfx::kSurface);
        if (focused) {
            app.gfx.fill({row.x, row.y, 10, row.h}, gfx::kFocus);
            app.gfx.frame(row, gfx::kFocus, 4);
        }
    };

    // Left: every group with what is picked in it.
    for (int i = 0; i <= static_cast<int>(app.filter_groups.size()); ++i) {
        SDL_Rect row = {kFilterGroupX, kFilterY + i * kFilterPitch,
                        kFilterGroupW, kFilterRowH};
        bool current = i == app.filter_row;
        app.row_hits.push_back({row, i});
        draw_row(row, current, current && !app.filter_in_options);
        std::string title = tr("Sort by"), value;
        if (i == 0) {
            value = tr(kSortLabels[static_cast<int>(app.browse.sort)]);
        } else {
            const FilterGroup& group = app.filter_groups[i - 1];
            title = tr(group.title);
            const bool saved = group.prefix == kSavedPrefix;
            int picks = saved ? 1 : app.browse.selected_in(group.prefix);
            for (const FilterOption& option : group.options)
                if (picks == 1 && filter_picked(app, option))
                    value = option.label;
            if (picks > 1) value = trf("{} selected", std::to_string(picks));
        }
        app.gfx.text(title, row.x + 32, row.y + 12, gfx::FontSize::Note,
                     gfx::kText);
        value = fit_text(app, value, gfx::FontSize::Small,
                         row.w - 32 - 24 - 24 -
                             app.gfx.text_width(title, gfx::FontSize::Note));
        app.gfx.text(value,
                     row.x + row.w - 24 -
                         app.gfx.text_width(value, gfx::FontSize::Small),
                     row.y + 16, gfx::FontSize::Small, gfx::kFocus);
    }

    // Right: the highlighted group's options.
    int count = filter_option_count(app);
    int first = app.filter_scroll;
    for (int i = first; i < std::min(count, first + kFilterRows); ++i) {
        SDL_Rect row = {kFilterOptionX, kFilterY + (i - first) * kFilterPitch,
                        kFilterOptionW, kFilterRowH};
        bool focused = app.filter_in_options && i == app.filter_option;
        app.row_hits.push_back({row, i});
        draw_row(row, focused, focused);

        bool picked = app.filter_row == 0 &&
                      i == static_cast<int>(app.browse.sort);
        std::string label, matches;
        bool dead = false;  // ticking it would leave nothing to show
        if (app.filter_row == 0) {
            label = tr(kSortLabels[i]);
        } else {
            const FilterOption& option =
                app.filter_groups[app.filter_row - 1].options[i];
            picked = filter_picked(app, option);
            label = fit_text(app, option.label, gfx::FontSize::Note, 760);
            matches = std::to_string(option.count);
            dead = option.count == 0 && !picked;
        }
        SDL_Rect box = {row.x + 32, row.y + 16, 28, 28};
        app.gfx.fill(box, gfx::kChip);
        app.gfx.frame(box, picked ? gfx::kFocus : gfx::kChipEdge, 2);
        if (picked)
            app.gfx.fill({box.x + 6, box.y + 6, 16, 16}, gfx::kFocus);
        app.gfx.text(label, row.x + 84, row.y + 12, gfx::FontSize::Note,
                     dead ? gfx::kFaint : gfx::kText);
        app.gfx.text(matches,
                     row.x + row.w - 32 -
                         app.gfx.text_width(matches, gfx::FontSize::Small),
                     row.y + 16, gfx::FontSize::Small,
                     dead ? gfx::kFaint : gfx::kTextDim);
    }
    if (count > kFilterRows) {  // more options than rows: scroll position
        int track = kFilterRows * kFilterPitch - (kFilterPitch - kFilterRowH);
        int thumb = track * kFilterRows / count;
        int y = (track - thumb) * first / (count - kFilterRows);
        int x = kFilterOptionX + kFilterOptionW + 14;
        app.gfx.fill({x, kFilterY, 6, track}, gfx::kChip);
        app.gfx.fill({x, kFilterY + y, 6, thumb}, gfx::kTextDim);
    }

    // No genres at all means the metadata download failed on the last refresh.
    bool has_details = std::any_of(
        app.filter_groups.begin(), app.filter_groups.end(),
        [](const FilterGroup& group) { return group.prefix == 'g'; });
    if (!has_details)
        app.gfx.text(tr("Genres, dates and prices didn't download. Refresh the "
                        "library (ZR) to get them."),
                     kFilterGroupX, 944, gfx::FontSize::Small, gfx::kWarn);

    draw_hints(app, {{"A", app.filter_in_options ? "Select" : "Open", true},
                     {"LS", "Random"},
                     {"Y", "Save"},
                     {"X", on_saved_filter(app) ? "Delete" : "Clear filters"},
                     {"B", app.filter_in_options ? "Back" : "Show games"},
                     {"-", "Show games"}});
}

// ---- game page ---------------------------------------------------------------
// Big cover left; on the right the title, its facts, the start of the store's
// description, the buttons and the screenshots. Play is focused on entry, so
// A-A launches as fast as ever.
constexpr int kPageX = 790;
constexpr int kPageW = gfx::kWidth - kMargin - kPageX;
constexpr int kShotGap = 22;
constexpr int kShotsShown = 3;
constexpr int kShotW = (kPageW - (kShotsShown - 1) * kShotGap) / kShotsShown;
constexpr int kShotH = kShotW * 9 / 16;
constexpr int kTextLines = 18;  // of the description, on its own screen
constexpr int kAchievementsShown = 8;

// `text` as lines no wider than `width`; its own line ends are kept.
std::vector<std::string> wrap_lines(App& app, const std::string& text,
                                    gfx::FontSize size, int width) {
    std::vector<std::string> lines;
    std::string line;
    size_t at = 0;
    while (at < text.size()) {
        const size_t end = std::min(text.find_first_of(" \n", at), text.size());
        const std::string word = text.substr(at, end - at);
        const std::string longer = line.empty() ? word : line + " " + word;
        if (!line.empty() && app.gfx.text_width(longer, size) > width) {
            lines.push_back(line);
            line = word;
        } else {
            line = longer;
        }
        if (end < text.size() && text[end] == '\n') {
            lines.push_back(line);
            line.clear();
        }
        at = end + 1;
    }
    if (!line.empty()) lines.push_back(line);
    for (std::string& l : lines) l = fit_text(app, l, size, width);
    return lines;
}

const Game* page_game(const App& app) {
    return app.detail_index >= 0 &&
                   app.detail_index < static_cast<int>(app.games.size())
               ? &app.games[app.detail_index]
               : nullptr;
}

// The store's page of the game shown, once it is here; its text is cut into
// lines that first time.
const StorePage* store_page(App& app, const Game& game) {
    const char* locale = kUiLanguageLocales[ui_language()];
    const StorePage* page = nullptr;
    app.page_state = app.store_pages->state(game.product_id, locale, &page);
    if (page && app.page_lines_of != page) {
        app.page_lines_of = page;
        std::string plain = page->description;  // one paragraph, for the start
        for (size_t i = 0; (i = plain.find('\n', i)) != std::string::npos;)
            plain.replace(i, plain.compare(i, 2, "\n\n") == 0 ? 2 : 1, " ");
        app.page_start =
            wrap_lines(app, plain, gfx::FontSize::Small, kPageW);
        app.page_text = wrap_lines(app, page->description, gfx::FontSize::Note,
                                   gfx::kWidth - 2 * kGridX);
    }
    return page;
}

int page_text_bottom(const App& app) {
    return std::max(0, static_cast<int>(app.page_text.size()) - kTextLines);
}

void open_page(App& app, int game_index, bool random) {
    app.detail_index = game_index;
    app.detail_cursor = app.shot_cursor = 0;
    app.page_on_shots = false;
    app.page_view = PageView::Page;
    app.page_random = random;
    app.page_lines_of = nullptr;
    app.page_hits.clear();
    app.page_state = StorePages::State::None;
    Game& game = app.games[game_index];
    app.captures = list_captures(game.title_id);
    app.achievements = nullptr;
    app.page_code = false;
    app.queue_state = CloudInfo::State::None;
    app.store_pages->open(game.product_id, kUiLanguageLocales[ui_language()],
                          app.auth->xbox_live_token(), game.xbox_title_id);
    if (game.fresh) {  // seen: no longer new
        game.fresh = false;
        app.news.fresh.erase(game.product_id);
    }
    app.scene = Scene::Detail;
}

// A game to play out of what the library is listing, filters and search
// included; not the one it gave last, nor the last played unless it must.
void open_random_page(App& app) {
    std::vector<int> rows, fresh;
    const std::string last = app.history.empty() ? "" : app.history.front();
    for (int row = 0; row < static_cast<int>(app.visible.size()); ++row) {
        const Game& game = app.games[app.visible[row]];
        if (!game.playable()) continue;
        rows.push_back(row);
        if (game.title_id != app.random_id && game.title_id != last)
            fresh.push_back(row);
    }
    if (rows.empty()) {
        app.skin.notice(tr("No game here to choose from"));
        return;
    }
    const std::vector<int>& from = fresh.empty() ? rows : fresh;
    static std::mt19937 random{std::random_device{}()};
    app.cursor = from[std::uniform_int_distribution<size_t>(
        0, from.size() - 1)(random)];
    app.random_id = app.games[app.visible[app.cursor]].title_id;
    open_page(app, app.visible[app.cursor], true);
}

const Covers::Image* screenshot(App& app, const Game& game,
                                const StorePage& page, int index, bool large) {
    const std::string key = game.product_id + ".shot" + std::to_string(index);
    const std::string& url = page.screenshots[index];
    if (!large)
        return app.covers->picture(key, url + "?w=480&q=80&format=jpg", false,
                                   false);
    const Covers::Image* big = app.covers->picture(
        key + "big", url + "?w=1280&q=85&format=jpg", true, false);
    return big ? big : app.covers->ready(key);
}

// One screenshot over the whole screen.
void draw_screenshot(App& app, const Game& game, const StorePage& page) {
    const int count = static_cast<int>(page.screenshots.size());
    app.shot_cursor = std::clamp(app.shot_cursor, 0, count - 1);
    app.gfx.fill({0, 0, gfx::kWidth, gfx::kHeight}, {0, 0, 0});
    if (const Covers::Image* shot =
            screenshot(app, game, page, app.shot_cursor, true)) {
        const float scale = std::min(gfx::kWidth / static_cast<float>(shot->w),
                                     gfx::kHeight / static_cast<float>(shot->h));
        const int w = static_cast<int>(shot->w * scale);
        const int h = static_cast<int>(shot->h * scale);
        app.gfx.draw_texture(shot->texture, {(gfx::kWidth - w) / 2,
                                             (gfx::kHeight - h) / 2, w, h});
    } else {
        app.gfx.spinner(gfx::kWidth / 2, gfx::kHeight / 2, SDL_GetTicks());
    }
    // The next one is fetched while this one is looked at.
    if (count > 1)
        screenshot(app, game, page, (app.shot_cursor + 1) % count, true);
    draw_hints(app, {{"◀ ▶", "Change"}, {"B", "Back"}});
    app.gfx.text(trf("{} of {}", std::to_string(app.shot_cursor + 1),
                     std::to_string(count)),
                 kMargin, kFooterY + 26, gfx::FontSize::Small, gfx::kTextDim);
}

// The whole description on its own screen.
void draw_description(App& app, const std::string& title) {
    app.gfx.text(fit_text(app, title, gfx::FontSize::Title,
                          gfx::kWidth - 2 * kGridX),
                 kGridX, 70, gfx::FontSize::Title, gfx::kText);
    const int count = static_cast<int>(app.page_text.size());
    app.page_scroll = std::clamp(app.page_scroll, 0, page_text_bottom(app));
    for (int i = 0; i < kTextLines && app.page_scroll + i < count; ++i)
        app.gfx.text(app.page_text[app.page_scroll + i], kGridX, 170 + i * 44,
                     gfx::FontSize::Note, gfx::kTextDim);
    if (count > kTextLines) {  // where we are in it
        const SDL_Rect bar = {gfx::kWidth - kMargin - 8, 170, 8,
                              kTextLines * 44};
        const int h = bar.h * kTextLines / count;
        app.gfx.fill(bar, gfx::kSurface);
        app.gfx.fill({bar.x,
                      bar.y + (bar.h - h) * app.page_scroll /
                                  (count - kTextLines),
                      bar.w, h},
                     gfx::kAccent);
        draw_hints(app, {{"▲ ▼", "Scroll"}, {"B", "Back"}});
    } else {
        draw_hints(app, {{"B", "Back"}});
    }
}

// "12 of 50 achievements, 340 of 1000 G"; empty if they are not known.
std::string achievements_line(const App& app) {
    if (!app.achievements || app.achievements->all.empty()) return "";
    const AchievementList& list = *app.achievements;
    return trf("{} of {} achievements", std::to_string(list.unlocked),
               std::to_string(list.all.size())) +
           (list.max_score > 0 ? "  ·  " + std::to_string(list.score) + "/" +
                                     std::to_string(list.max_score) + " G"
                               : "");
}

// An achievement's guide, for the phone: over what there is.
void draw_code(App& app, const std::string& name, const std::string& url) {
    app.hint_hits.clear();
    app.gfx.fill({0, 0, gfx::kWidth, gfx::kHeight}, {0, 0, 0, 170});
    constexpr int kSide = 460, kW = 1000, kH = 780;
    const SDL_Rect card = {(gfx::kWidth - kW) / 2, 120, kW, kH};
    app.gfx.fill(card, {gfx::kBg.r, gfx::kBg.g, gfx::kBg.b, 255});
    app.gfx.fill(card, gfx::kSurface);
    app.gfx.frame(card, gfx::kFocus, 4);
    const int middle = gfx::kWidth / 2;
    app.gfx.text_centered(tr("Its guide in TrueAchievements"), middle,
                          card.y + 34, gfx::FontSize::Body, gfx::kText);
    app.gfx.text_centered(fit_text(app, name, gfx::FontSize::Note, kW - 80),
                          middle, card.y + 94, gfx::FontSize::Note,
                          gfx::kFocus);
    draw_qr(app.gfx, url, {middle - kSide / 2, card.y + 156, kSide, kSide});
    app.gfx.text_centered(tr("Scan it with your phone's camera"), middle,
                          card.y + 640, gfx::FontSize::Note, gfx::kTextDim);
    app.gfx.text_centered(tr("It opens on trueachievements.com"), middle,
                          card.y + 690, gfx::FontSize::Small, gfx::kFaint);
    draw_hints(app, {{"B", "Close"}});
}

// The game's achievements on their own screen: the player's first.
void draw_achievements(App& app, const std::string& title) {
    app.gfx.text(fit_text(app, title, gfx::FontSize::Title,
                          gfx::kWidth - 2 * kGridX),
                 kGridX, 48, gfx::FontSize::Title, gfx::kText);
    app.gfx.text(achievements_line(app), kGridX, 118, gfx::FontSize::Small,
                 gfx::kFocus);
    const std::vector<Achievement>& all = app.achievements->all;
    const int count = static_cast<int>(all.size());
    const int at = std::clamp(app.achievement_cursor, 0, std::max(0, count - 1));
    const int first = std::clamp(at - kAchievementsShown / 2, 0,
                                 std::max(0, count - kAchievementsShown));
    constexpr int kPitch = 98;
    for (int i = first; i < std::min(count, first + kAchievementsShown); ++i) {
        const Achievement& one = all[i];
        const SDL_Rect row = {kGridX, 170 + (i - first) * kPitch,
                              gfx::kWidth - 2 * kGridX, kPitch - 10};
        app.gfx.fill(row, i == at ? gfx::kSurfaceHi : gfx::kSurface);
        app.gfx.fill({row.x, row.y, 8, row.h},
                     one.unlocked ? gfx::kFocus : gfx::kChip);
        if (i == at) app.gfx.frame(row, gfx::kFocus, 4);
        app.page_hits.push_back({row, false, i});
        std::string state =
            one.unlocked      ? (one.date.empty() ? tr("Unlocked")
                                                  : pretty_date(one.date))
            : one.percent > 0 ? std::to_string(one.percent) + " %"
                              : "";
        if (one.score > 0)
            state += (state.empty() ? "" : "  ·  ") +
                     std::to_string(one.score) + " G";
        const int state_w = app.gfx.text_width(state, gfx::FontSize::Small);
        app.gfx.text(state, row.x + row.w - 32 - state_w, row.y + 12,
                     gfx::FontSize::Small,
                     one.unlocked ? gfx::kFocus : gfx::kTextDim);
        const bool hidden = one.secret && !one.unlocked;
        app.gfx.text(fit_text(app,
                              hidden ? tr("Secret achievement") : one.name,
                              gfx::FontSize::Note, row.w - state_w - 110),
                     row.x + 36, row.y + 8, gfx::FontSize::Note,
                     one.unlocked ? gfx::kText : gfx::kTextDim);
        app.gfx.text(fit_text(app,
                              hidden ? tr("Keep playing to find out")
                                     : one.description,
                              gfx::FontSize::Small, row.w - 72),
                     row.x + 36, row.y + 48, gfx::FontSize::Small,
                     gfx::kFaint);
    }
    if (count > kAchievementsShown) {
        const SDL_Rect bar = {gfx::kWidth - kMargin - 8, 170, 8,
                              kAchievementsShown * kPitch - 10};
        const int h = std::max(24, bar.h * kAchievementsShown / count);
        app.gfx.fill(bar, gfx::kSurface);
        app.gfx.fill({bar.x,
                      bar.y + (bar.h - h) * first / (count - kAchievementsShown),
                      bar.w, h},
                     gfx::kAccent);
    }
    std::vector<Hint> hints = {{"B", "Back"}};
    const StorePage* page = store_page(app, *page_game(app));
    if (page && count > 0 && !guide_url(page->xbox_title_id, "").empty()) {
        hints.insert(hints.begin(), {"A", "Guide on your phone", true});
        if (app.page_code) {
            const Achievement& one = all[at];
            return draw_code(app,
                             one.secret && !one.unlocked
                                 ? std::string(tr("Secret achievement"))
                                 : one.name,
                             guide_url(page->xbox_title_id, one.id));
        }
    }
    draw_hints(app, hints);
}

// A capture of the game whose page is open: small, or as it was saved.
const Covers::Image* capture_picture(App& app, const CaptureFile& file,
                                     bool large) {
    const std::string key = "cap." + file.path;
    const Covers::Image* small =
        app.covers->picture(key, "file://" + file.small, false, false);
    if (!large || file.clip) return small;
    const Covers::Image* big =
        app.covers->picture(key + ".big", "file://" + file.path, true, false);
    return big ? big : small;
}

// What the player saved while playing it.
constexpr int kCaptureColumns = 4, kCaptureRows = 3;
void draw_captures(App& app, const std::string& title) {
    app.gfx.text(fit_text(app, title, gfx::FontSize::Title,
                          gfx::kWidth - 2 * kGridX),
                 kGridX, 48, gfx::FontSize::Title, gfx::kText);
    const int count = static_cast<int>(app.captures.size());
    app.gfx.text(trn("capture", "captures", count), kGridX, 118,
                 gfx::FontSize::Small, gfx::kFocus);
    app.capture_cursor = std::clamp(app.capture_cursor, 0, std::max(0, count - 1));
    constexpr int kGap = 24;
    constexpr int kW = (gfx::kWidth - 2 * kGridX - (kCaptureColumns - 1) * kGap) /
                       kCaptureColumns;
    constexpr int kH = kW * 9 / 16, kPitch = kH + kGap;
    const int rows = (count + kCaptureColumns - 1) / kCaptureColumns;
    const int first = std::clamp(app.capture_cursor / kCaptureColumns - 1, 0,
                                 std::max(0, rows - kCaptureRows));
    SDL_Rect focused{};
    for (int i = first * kCaptureColumns;
         i < std::min(count, (first + kCaptureRows) * kCaptureColumns); ++i) {
        const CaptureFile& file = app.captures[i];
        const SDL_Rect box = {kGridX + i % kCaptureColumns * (kW + kGap),
                              170 + (i / kCaptureColumns - first) * kPitch, kW,
                              kH};
        app.page_hits.push_back({box, false, i});
        if (const Covers::Image* picture = capture_picture(app, file, false))
            app.gfx.draw_texture(picture->texture, box);
        else
            app.gfx.fill(box, gfx::kSurface);
        app.gfx.fill({box.x, box.y + box.h - 40, box.w, 40}, {0, 0, 0, 150});
        app.gfx.text((file.clip ? "▶  " : "") + capture_date(file), box.x + 14,
                     box.y + box.h - 36, gfx::FontSize::Small, {240, 240, 240});
        if (i == app.capture_cursor) focused = box;
    }
    if (focused.w) draw_focus_frames(app, focused);
    draw_hints(app, {{"A", "See", true},
                     {"X", app.capture_armed ? "Press X again to delete it"
                                             : "Delete"},
                     {"B", "Back"}});
}

// One of them over the whole screen.
void draw_capture(App& app) {
    const int count = static_cast<int>(app.captures.size());
    app.capture_cursor = std::clamp(app.capture_cursor, 0, count - 1);
    const CaptureFile& file = app.captures[app.capture_cursor];
    app.gfx.fill({0, 0, gfx::kWidth, gfx::kHeight}, {0, 0, 0});
    if (const Covers::Image* picture = capture_picture(app, file, true)) {
        const float scale =
            std::min(gfx::kWidth / static_cast<float>(picture->w),
                     gfx::kHeight / static_cast<float>(picture->h));
        const int w = static_cast<int>(picture->w * scale);
        const int h = static_cast<int>(picture->h * scale);
        app.gfx.draw_texture(picture->texture, {(gfx::kWidth - w) / 2,
                                                (gfx::kHeight - h) / 2, w, h});
    }
    if (file.clip) {  // the app has no player for them
        app.gfx.fill({0, 380, gfx::kWidth, 250}, {0, 0, 0, 200});
        app.gfx.text_centered(tr("A video with sound, to be watched on a computer "
                                 "or a phone"),
                              gfx::kWidth / 2, 420, gfx::FontSize::Body,
                              {240, 240, 240});
        app.gfx.text_centered(tr("On the card it is here:"), gfx::kWidth / 2, 496,
                              gfx::FontSize::Small, {170, 170, 170});
        app.gfx.text_centered(fit_text(app, file.path, gfx::FontSize::Small,
                                       gfx::kWidth - 2 * kMargin),
                              gfx::kWidth / 2, 544, gfx::FontSize::Small,
                              {120, 220, 130});
    }
    draw_hints(app, {{"◀ ▶", "Change"},
                     {"X", app.capture_armed ? "Press X again to delete it"
                                             : "Delete"},
                     {"B", "Back"}});
    app.gfx.text(capture_date(file) + "  ·  " +
                     trf("{} of {}", std::to_string(app.capture_cursor + 1),
                         std::to_string(count)),
                 kMargin, kFooterY + 26, gfx::FontSize::Small, gfx::kTextDim);
}

// What the game costs in the store the app asks, with the discount if any.
std::string price_text(const Game& game) {
    if (game.owned || game.price < 0) return "";
    if (game.price == 0) return tr("Free in the store");
    char now[24], before[24];
    std::snprintf(now, sizeof(now), "$%.2f", game.price);
    std::snprintf(before, sizeof(before), "$%.2f", game.msrp);
    return game.msrp > game.price + 0.004
               ? trf("US store: {}, was {}", now, before)
               : trf("US store: {}", now);
}

void draw_detail(App& app) {
    const Game* shown = page_game(app);
    if (!shown) return;
    const Game& game = *shown;
    if (game.name.empty()) app.names->request(game);
    const std::string& title = game.name.empty() ? game.title_id : game.name;
    const StorePage* page = store_page(app, game);
    app.page_hits.clear();
    if (page && app.page_view == PageView::Shot && !page->screenshots.empty())
        return draw_screenshot(app, game, *page);
    if (app.page_view == PageView::Capture && !app.captures.empty())
        return draw_capture(app);

    if (!app.skin.classic()) {  // its own picture behind it, well dimmed
        if (const Covers::Image* hero = game_hero(app, game)) {
            int h = gfx::kWidth * hero->h / std::max(1, hero->w);
            app.gfx.draw_texture(
                hero->texture,
                {0, (gfx::kHeight - h) / 2, gfx::kWidth, h});
            app.gfx.fill({0, 0, gfx::kWidth, gfx::kHeight},
                         {gfx::kBg.r, gfx::kBg.g, gfx::kBg.b, 232});
        }
    }
    if (page && app.page_view == PageView::Text)
        return draw_description(app, title);
    if (app.page_view == PageView::Achievements && app.achievements)
        return draw_achievements(app, title);
    if (app.page_view == PageView::Captures) return draw_captures(app, title);

    SDL_Rect cover_rect = {kGridX, 110, 520, 780};
    const Covers::Image* cover = game_poster(app, game, cover_rect.h);
    if (cover)
        app.gfx.draw_texture(cover->texture, cover_rect);
    else
        draw_cover_fallback(app, game, cover_rect, gfx::FontSize::Huge);
    bool fav = is_favorite(app, game.title_id);
    if (fav) {
        SDL_Rect badge = {cover_rect.x + 12, cover_rect.y + 12, 56, 56};
        app.gfx.fill(badge, gfx::kWarn);
        app.gfx.text_centered("★", badge.x + 28, badge.y + 10,
                              gfx::FontSize::Body, gfx::kBg);
    }

    const int rx = kPageX;
    app.gfx.text(fit_text(app, title, gfx::FontSize::Title, kPageW), rx, 98,
                 gfx::FontSize::Title, gfx::kText);

    // Meta chips: kSurface pills with XS text.
    int cx2 = rx;
    auto meta_chip = [&](const std::string& label, gfx::Color color) {
        int w = app.gfx.text_width(label, gfx::FontSize::Small) + 36;
        app.gfx.fill({cx2, 178, w, 44}, gfx::kSurface);
        app.gfx.text(label, cx2 + 18, 184, gfx::FontSize::Small, color);
        cx2 += w + 20;
    };
    for (const auto& [label, color] : availability_chips(game))
        meta_chip(label, color);
    if (game.playable())
        meta_chip(tr(kQualityLabels[settings_for(app, game.title_id).quality]),
                  gfx::kTextDim);
    if (fav) meta_chip(tr("★ Favorite"), gfx::kWarn);

    // Store facts, when the library refresh brought them: the same values the
    // Browse tab sorts and filters on.
    int y = 240;
    auto facts = [&](const std::vector<std::string>& parts, gfx::Color color) {
        std::string line;
        for (const std::string& part : parts)
            if (!part.empty()) line += (line.empty() ? "" : "  ·  ") + part;
        if (line.empty()) return;
        app.gfx.text(fit_text(app, line, gfx::FontSize::Small, kPageW), rx, y,
                     gfx::FontSize::Small, color);
        y += 36;
    };
    auto dated = [](const char* what, const std::string& iso) {
        std::string date = pretty_date(iso);
        return date.empty() ? date : tr(what) + date;
    };
    std::vector<std::string> genres = {game.publisher};
    for (const std::string& tag : game.tags)
        if (tag[0] == 'g') genres.push_back(filter_label(tag));
    facts(genres, gfx::kTextDim);
    facts({dated("Added ", game.added), dated("Released ", game.released),
           leaving_soon(game) ? dated("Leaves ", game.leaving) : "",
           price_text(game)},
          gfx::kFaint);
    facts({played_line(app, game), achievements_line(app)}, gfx::kFocus);

    // As much of the description as fits above the buttons.
    constexpr int kButtonsY = 548, kButtonH = 88;
    y += 12;
    const int room = std::max(1, (kButtonsY - 24 - y) / 34);
    const int have = page ? static_cast<int>(app.page_start.size()) : 0;
    for (int i = 0; i < std::min(room, have); ++i) {
        std::string line = app.page_start[i];
        if (i == room - 1 && have > room)
            line = fit_text(app, line + " …", gfx::FontSize::Small, kPageW);
        app.gfx.text(line, rx, y + i * 34, gfx::FontSize::Small,
                     gfx::kTextDim);
    }
    if (app.page_state == StorePages::State::Loading)
        app.gfx.text(tr("Loading the store page..."), rx, y,
                     gfx::FontSize::Small, gfx::kFaint);

    // Action buttons. They don't scale on focus — only border+glow (and the
    // primary keeps its accent fill). "Play on…" is drawn only with a linked
    // console (card 1f visibility rule).
    const int buttons = app.consoles.empty() ? 2 : 3;
    const int button_w = (kPageW - (buttons - 1) * 20) / buttons;
    SDL_Rect focused{};
    for (int i = 0; i < buttons; ++i) {
        const SDL_Rect box = {rx + i * (button_w + 20), kButtonsY, button_w,
                              kButtonH};
        const int middle = box.x + box.w / 2;
        app.page_hits.push_back({box, false, i});
        if (!app.page_on_shots && i == app.detail_cursor) focused = box;
        if (i == 2) {
            app.gfx.fill(box, gfx::kSurface);
            std::string target =
                app.settings.source == 2   ? console_label(app)
                : app.settings.source == 1 ? "xCloud"
                                           : tr("Ask every time");
            app.gfx.text_centered(tr("Play on…"), middle, box.y + 8,
                                  gfx::FontSize::Small, gfx::kTextDim);
            app.gfx.text_centered(
                fit_text(app, target, gfx::FontSize::Note, box.w - 32), middle,
                box.y + 40, gfx::FontSize::Note, gfx::kText);
            continue;
        }
        // Search reaches titles the account cannot stream; the button says so
        // rather than starting a session that the backend would refuse.
        const bool play = i == 0 && game.playable();
        const std::string label =
            i == 1   ? (fav ? tr("★ Remove favorite") : tr("★ Add favorite"))
            : !play  ? tr("Can't play this yet")
                     : tr(is_continued(app, game) ? "Continue" : "Play");
        gfx::FontSize size = gfx::FontSize::Body;
        if (app.gfx.text_width(label, size) > box.w - 32)
            size = gfx::FontSize::Small;
        app.gfx.fill(box, play ? gfx::kAccent : gfx::kSurface);
        app.gfx.text_centered(fit_text(app, label, size, box.w - 24), middle,
                              box.y + (size == gfx::FontSize::Body ? 20 : 28),
                              size,
                              play     ? gfx::kOnAccent
                              : i == 0 ? gfx::kTextDim
                                       : gfx::kText);
    }

    // How long it would take to get in, while there is time to think of it.
    int note_x = rx;
    if (game.playable() && (app.consoles.empty() || app.settings.source != 2)) {
        std::string queue;
        gfx::Color color = gfx::kFaint;
        switch (app.queue_state) {
            case CloudInfo::State::None: break;
            case CloudInfo::State::Asking: queue = tr("Queue: asking..."); break;
            case CloudInfo::State::Failed: break;
            case CloudInfo::State::Known: {
                const int minutes = (app.queue_seconds + 59) / 60;
                queue = app.queue_seconds <= 0
                            ? std::string(tr("No queue now"))
                            : trf("Queue now: about {} min",
                                  std::to_string(minutes));
                color = minutes <= 2    ? gfx::kFocus
                        : minutes <= 15 ? gfx::kWarn
                                        : gfx::kError;
                break;
            }
        }
        if (!queue.empty()) {
            app.gfx.text(queue, note_x, kButtonsY + kButtonH + 16,
                         gfx::FontSize::Small, color);
            note_x += app.gfx.text_width(queue + "  ·  ", gfx::FontSize::Small);
        }
    }
    std::string note;
    if (game.needs_ad_offering())
        note = tr("Streams free with ads");
    else if (game.playable())
        note = tr("Streams in your account's language · change in Settings");
    else if (game.subscription)
        note = tr("Included with Game Pass — this account has no plan covering it");
    else
        note = tr("This title isn't streamable from Xbox Cloud Gaming");
    // The cap is the server's, not ours: an ad-supported session is cut at
    // maxSessionLengthInSeconds, so say it before the stream starts.
    if (game.needs_ad_offering() && game.max_session_secs > 0)
        note += " · " + trf("sessions end after {} minutes",
                            std::to_string(game.max_session_secs / 60));
    app.gfx.text(fit_text(app, note, gfx::FontSize::Small,
                          rx + kPageW - note_x),
                 note_x,
                 kButtonsY + kButtonH + 16, gfx::FontSize::Small, gfx::kFaint);

    // Screenshots: three on screen, following the cursor.
    const int shots = page ? static_cast<int>(page->screenshots.size()) : 0;
    if (shots > 0) {
        const int first = std::clamp(app.shot_cursor - 1, 0,
                                     std::max(0, shots - kShotsShown));
        for (int i = first; i < std::min(shots, first + kShotsShown); ++i) {
            const SDL_Rect box = {rx + (i - first) * (kShotW + kShotGap),
                                  cover_rect.y + cover_rect.h - kShotH, kShotW,
                                  kShotH};
            app.page_hits.push_back({box, true, i});
            if (const Covers::Image* shot =
                    screenshot(app, game, *page, i, false))
                app.gfx.draw_texture(shot->texture, box);
            else
                app.gfx.fill(box, gfx::kSurface);
            if (app.page_on_shots && i == app.shot_cursor) focused = box;
        }
    }
    if (focused.w) draw_focus_frames(app, focused);

    std::vector<Hint> hints = {{"A", "Select", true},
                               {"-", "Game settings"}};
    if (have > 0) hints.push_back({"Y", "Description"});
    if (app.achievements && !app.achievements->all.empty())
        hints.push_back({"R", "Achievements"});
    if (!app.captures.empty()) hints.push_back({"L", "Captures"});
    if (app.page_random) hints.push_back({"LS", "Another game"});
    hints.push_back({"B", "Back"});
    draw_hints(app, hints);
}

// Over the library when the app opens: the last game, one press away.
void draw_resume(App& app) {
    const int index = find_game(app, app.resume_id);
    if (index < 0) return;
    const Game& game = app.games[index];
    app.hint_hits.clear();
    app.row_hits.clear();
    app.gfx.fill({0, 0, gfx::kWidth, gfx::kHeight}, {0, 0, 0, 170});
    const SDL_Rect box = {430, 300, 1060, 480};
    app.resume_box = box;
    app.row_hits.push_back({box, 0});
    auto solid = [](gfx::Color c) { c.a = 255; return c; };
    app.gfx.fill(box, solid(gfx::kBg));
    app.gfx.fill(box, gfx::kSurface);
    app.gfx.frame(box, gfx::kFocus, 4);
    const SDL_Rect cover = {box.x + 40, box.y + 45, 260, 390};
    if (const Covers::Image* picture = game_poster(app, game, cover.h))
        app.gfx.draw_texture(picture->texture, cover);
    else
        draw_cover_fallback(app, game, cover, gfx::FontSize::Title);
    const int x = cover.x + cover.w + 44, w = box.x + box.w - 40 - x;
    app.gfx.text(tr("Where you left it"), x, box.y + 50, gfx::FontSize::Small,
                 gfx::kFocus);
    app.gfx.text(fit_text(app, shown_name(game), gfx::FontSize::Title, w), x,
                 box.y + 94, gfx::FontSize::Title, gfx::kText);
    app.gfx.text(fit_text(app, played_line(app, game), gfx::FontSize::Small, w),
                 x, box.y + 180, gfx::FontSize::Small, gfx::kTextDim);
    const SDL_Rect button = {x, box.y + 266, w, 92};
    app.gfx.fill(button, gfx::kAccent);
    app.gfx.text_centered("A   " + std::string(tr("Continue")),
                          button.x + button.w / 2, button.y + 22,
                          gfx::FontSize::Body, gfx::kOnAccent);
    app.gfx.text_centered(
        fit_text(app, tr("Any other button: the library"), gfx::FontSize::Small, w),
        button.x + button.w / 2, button.y + button.h + 26, gfx::FontSize::Small,
        gfx::kTextDim);
}

// Source picker (card 1k): shown on Play when a console is linked and no
// default source was fixed. Hold A on a card to make it the default and
// skip this screen from then on.
void draw_source_picker(App& app) {
    const std::string& game =
        app.launch_game.name.empty() ? app.launch_game.title_id
                                     : app.launch_game.name;
    app.gfx.text_centered(trf("Play {} on…", game.substr(0, 24)),
                          gfx::kWidth / 2, 150, gfx::FontSize::Title,
                          gfx::kText);

    int total = 560 * 2 + 56;
    int x0 = (gfx::kWidth - total) / 2;
    for (int i = 0; i < 2; ++i) {
        bool focused = app.pick_cursor == i;
        SDL_Rect card = {x0 + i * (560 + 56), 300, 560, 440};
        app.gfx.fill(card, focused ? gfx::kSurfaceHi : gfx::kSurface);
        app.row_hits.push_back({card, i});

        SDL_Rect icon = {card.x + 48, card.y + 56, 72, 72};
        app.gfx.fill(icon, i == 0 ? gfx::kAccent : gfx::kChip);
        if (i == 1) app.gfx.frame(icon, gfx::kChipEdge, 2);
        app.gfx.text_centered(i == 0 ? "☁" : "⌂", icon.x + 36, icon.y + 14,
                              gfx::FontSize::Body,
                              i == 0 ? gfx::kOnAccent : gfx::kTextDim);

        if (i == 0) {
            app.gfx.text("xCloud", card.x + 48, card.y + 164,
                         gfx::FontSize::Body, gfx::kText);
            app.gfx.text(tr("Play in the cloud."), card.x + 48, card.y + 224,
                         gfx::FontSize::Note, gfx::kTextDim);
            app.gfx.text(tr("No console needed."), card.x + 48, card.y + 264,
                         gfx::FontSize::Note, gfx::kTextDim);
            app.gfx.fill({card.x + 48, card.y + 352, 12, 12}, gfx::kFocus);
            app.gfx.text(trf("Ready · {}",
                             tr(kQualityLabels[general_settings(app, is_handheld()).quality])),
                         card.x + 72, card.y + 342, gfx::FontSize::Small,
                         gfx::kTextDim);
        } else {
            const HomeConsole& console = selected_console(app);
            app.gfx.text(console_label(app), card.x + 48, card.y + 164,
                         gfx::FontSize::Body, gfx::kText);
            app.gfx.text(tr("Remote play from"), card.x + 48, card.y + 224,
                         gfx::FontSize::Note, gfx::kTextDim);
            app.gfx.text(console.console_type, card.x + 48, card.y + 264,
                         gfx::FontSize::Note, gfx::kTextDim);
            bool on = console.power_state == "On";
            app.gfx.fill({card.x + 48, card.y + 352, 12, 12},
                         on ? gfx::kFocus : gfx::kWarn);
            app.gfx.text(power_label(console) + " · " + tr("local network"),
                         card.x + 72, card.y + 342, gfx::FontSize::Small,
                         gfx::kTextDim);
        }
        if (focused) draw_focus_frames(app, card);
    }

    app.gfx.text_centered(
        tr("Hold A on either option to make it the default and skip this screen"),
        gfx::kWidth / 2, 880, gfx::FontSize::Small, gfx::kFaint);
    draw_hints(app, {{"A", "Play", true}, {"B", "Back"}});
}

// Account picker: the known accounts plus an "Add account" row. Reached from
// Settings; A switches to the highlighted account, B goes back.
// "Amsterdam", or Xbox's name for one this app does not know.
std::string server_name(const std::string& name) {
    const ServerPlace place = server_place(name);
    return *place.place ? place.place : name;
}

// Scene::Servers: the automatic one, and all there are with how far they are.
constexpr int kServersShown = 8;

void open_servers(App& app) {
    app.servers.clear();
    app.servers_cursor = 0;
    app.servers_state = CloudInfo::State::None;
    app.cloud->ask_servers();
    app.scene = Scene::Servers;
}

void use_server(App& app, const std::string& name) {
    cancel_refresh(app);  // it is with the other one
    app.settings.server = name;
    save_settings(app.settings);
    app.auth->set_server(name);
    app.cloud->forget();
}

void draw_servers(App& app) {
    using State = CloudInfo::State;
    app.gfx.text(tr("Xbox server"), kMargin, 48, gfx::FontSize::Title,
                 gfx::kText);
    const int count = 1 + static_cast<int>(app.servers.size());
    const std::string& chosen = app.settings.server;
    int best = -1;  // the nearest one, once all have answered or not
    bool measured = !app.servers.empty();
    for (const CloudInfo::Server& one : app.servers) {
        measured = measured && one.ms != CloudInfo::kNotYet;
        if (one.ms >= 0 && (best < 0 || one.ms < best)) best = one.ms;
    }
    const int first = std::clamp(app.servers_cursor - kServersShown / 2, 0,
                                 std::max(0, count - kServersShown));
    constexpr int kPitch = 84;
    for (int i = first; i < std::min(count, first + kServersShown); ++i) {
        const SDL_Rect row = {120, 150 + (i - first) * kPitch,
                              gfx::kWidth - 240, kPitch - 10};
        const bool focused = i == app.servers_cursor;
        app.row_hits.push_back({row, i});
        app.gfx.fill(row, focused ? gfx::kSurfaceHi : gfx::kSurface);
        if (focused) {
            app.gfx.fill({row.x, row.y, 10, row.h}, gfx::kFocus);
            app.gfx.frame(row, gfx::kFocus, 4);
        }
        std::string title = tr("Automatic"), about = tr("The one Xbox chooses");
        bool in_use = chosen.empty();
        int ms = CloudInfo::kNotYet;
        if (i > 0) {
            const CloudInfo::Server& one = app.servers[i - 1];
            const ServerPlace place = server_place(one.server.name);
            title = server_name(one.server.name);
            about = tr(place.country);
            if (one.server.automatic)
                about += (about.empty() ? "" : "  ·  ") +
                         std::string(tr("Xbox's choice"));
            in_use = one.server.name == chosen;
            ms = one.ms;
        } else {
            for (const CloudInfo::Server& one : app.servers)
                if (one.server.automatic) {
                    about = server_name(one.server.name);
                    ms = one.ms;
                }
        }
        if (in_use)
            app.gfx.fill({row.x + 38, row.y + row.h / 2 - 10, 20, 20},
                         gfx::kAccent);
        app.gfx.text(title, row.x + 84, row.y + 14, gfx::FontSize::Body,
                     gfx::kText);
        app.gfx.text(about, row.x + 620, row.y + 20, gfx::FontSize::Note,
                     gfx::kTextDim);
        const std::string value =
            ms >= 0                        ? std::to_string(ms) + " ms"
            : ms == CloudInfo::kNoAnswer   ? tr("No answer")
            : i > 0 || !app.servers.empty() ? "…"
                                            : "";
        const int level = ms < 0 ? 0 : ping_level(ms);
        const gfx::Color color = ms < 0        ? gfx::kFaint
                                 : level >= 3  ? gfx::kFocus
                                 : level == 2  ? gfx::kText
                                 : level == 1  ? gfx::kWarn
                                               : gfx::kError;
        const int right = row.x + row.w - 44;
        app.gfx.text(value,
                     right - app.gfx.text_width(value, gfx::FontSize::Body),
                     row.y + 14, gfx::FontSize::Body, color);
        if (i > 0 && measured && ms == best && ms >= 0) {
            const std::string near = tr("The nearest");
            app.gfx.text(near,
                         right - 170 -
                             app.gfx.text_width(near, gfx::FontSize::Small),
                         row.y + 22, gfx::FontSize::Small, gfx::kFocus);
        }
    }
    if (first > 0)
        app.gfx.text_centered("· · ·", gfx::kWidth / 2, 118,
                              gfx::FontSize::Small, gfx::kFaint);
    if (first + kServersShown < count)
        app.gfx.text_centered("· · ·", gfx::kWidth / 2,
                              150 + kServersShown * kPitch - 16,
                              gfx::FontSize::Small, gfx::kFaint);
    const int below = 150 + std::min(count, kServersShown) * kPitch + 40;
    if (app.servers.empty() && app.servers_state == State::Asking) {
        app.gfx.spinner(gfx::kWidth / 2, below + 60, SDL_GetTicks());
        app.gfx.text_centered(tr("Asking Xbox for its servers..."),
                              gfx::kWidth / 2, below + 110, gfx::FontSize::Note,
                              gfx::kTextDim);
    } else if (app.servers.empty() && app.servers_state == State::Failed) {
        app.gfx.text_centered(tr("Xbox has not told its servers"),
                              gfx::kWidth / 2, below + 60, gfx::FontSize::Note,
                              gfx::kTextDim);
    }
    const SDL_Rect note = {120, 836, gfx::kWidth - 240, 104};
    app.gfx.fill(note, gfx::kBar);
    app.gfx.frame(note, gfx::kChip, 2);
    app.gfx.fill({note.x + 28, note.y + 24, 8, 56}, gfx::kAccent);
    app.gfx.text(tr("The nearest is the one that answers soonest. Another can have "
                    "less of a queue,"),
                 note.x + 64, note.y + 14, gfx::FontSize::Note, gfx::kTextDim);
    app.gfx.text(tr("or be the one near your friends. It is used from the next game "
                    "on."),
                 note.x + 64, note.y + 52, gfx::FontSize::Note, gfx::kTextDim);
    draw_hints(app, {{"A", "Choose", true}, {"X", "Measure again"}, {"B", "Back"}});
}

void draw_accounts(App& app) {
    app.gfx.text(tr("Accounts"), kMargin, 48, gfx::FontSize::Title, gfx::kText);

    int add_row = static_cast<int>(g_accounts.size());
    int count = add_row + 1;
    int pitch = count <= 6 ? 108 : 92;
    for (int i = 0; i < count; ++i) {
        SDL_Rect row = {120, 170 + i * pitch, gfx::kWidth - 240, 96};
        bool focused = i == app.accounts_cursor;
        app.row_hits.push_back({row, i});
        app.gfx.fill(row, focused ? gfx::kSurfaceHi : gfx::kSurface);
        if (focused) {
            app.gfx.fill({row.x, row.y, 10, row.h}, gfx::kFocus);
            app.gfx.frame(row, gfx::kFocus, 4);
        }
        std::string title;
        std::string value;
        if (i == add_row) {
            title = tr("Add account");
            value = tr("Sign in with another account");
        } else {
            const Account& account = g_accounts[i];
            title = account.gamertag.empty()
                        ? trf("Account {}", std::to_string(i + 1))
                        : account.gamertag;
            if (account.id == g_active_account) {
                value = tr("Active");
            } else if (focused && app.remove_armed) {
                value = tr("Press X again to remove");
            } else {
                value = account_has_login(account.id) ? tr("Signed in")
                                                      : tr("Not signed in");
            }
        }
        app.gfx.text(title, row.x + 68, row.y + 26, gfx::FontSize::Body,
                     gfx::kText);
        int vw = app.gfx.text_width(value, gfx::FontSize::Body);
        app.gfx.text(value, row.x + row.w - 44 - vw, row.y + 26,
                     gfx::FontSize::Body,
                     focused && app.remove_armed && i < add_row ? gfx::kError
                     : i < add_row && g_accounts[i].id == g_active_account
                         ? gfx::kAccent
                         : gfx::kTextDim);
    }
    // X only applies to the accounts you are not currently using; the active
    // one leaves through Settings -> Sign out.
    bool can_remove = app.accounts_cursor < add_row &&
                      g_accounts[app.accounts_cursor].id != g_active_account;
    std::vector<Hint> hints = {
        {"A", app.accounts_cursor == add_row ? "Add" : "Switch"}};
    if (can_remove)
        hints.push_back({"X", app.remove_armed ? "Confirm remove" : "Remove"});
    hints.push_back({"B", "Back"});
    draw_hints(app, hints);
}

// The rows of Settings, in the order they are listed.
enum class SettingId {
    Style, Look, UiLanguage, Pointer, QuickStart, Split, Quality, Profile,
    Mapping, Buttons, SwapSticks, InvertLeft, InvertRight, Curve, Deadzone, Gyro, GyroSpeed, GyroInvert,
    Mouse, MouseSpeed, Vibration, Server, Region, Language, Volume, Pacing, Upscale, UpscaleStyle,
    Sharpness, Brightness, Contrast, Saturation, Vision, LinkNotice, Nexus, Players, Touch, Source, DebugHud, Accounts,
    SignOut
};

struct SettingRow {
    SettingId id;
    const char* title;
    std::string value;
    const char* line1;  // the note under the list
    const char* line2;
    bool opens = false;  // an A-row: no ‹ › carets
};

// What a setting is called in settings.json, for the ones a game can have of
// its own; "" for the rest.
const char* game_setting_key(SettingId id) {
    switch (id) {
        case SettingId::Quality: return "quality";
        case SettingId::Mapping: return "mapping";
        case SettingId::Vibration: return "vibration";
        case SettingId::Language: return "language";
        case SettingId::Volume: return "volume";
        case SettingId::Pacing: return "smooth";
        case SettingId::Upscale: return "upscale";
        case SettingId::Sharpness: return "sharpness";
        case SettingId::Deadzone: return "deadzone";
        case SettingId::Nexus: return "nexus";
        case SettingId::Players: return "players";
        case SettingId::Touch: return "touch";
        case SettingId::Buttons: return "buttons";
        case SettingId::InvertLeft: return "invert_left";
        case SettingId::InvertRight: return "invert_right";
        case SettingId::Curve: return "curve";
        case SettingId::Gyro: return "gyro";
        case SettingId::GyroSpeed: return "gyro_speed";
        case SettingId::GyroInvert: return "gyro_invert";
        case SettingId::Mouse: return "mouse";
        case SettingId::MouseSpeed: return "mouse_speed";
        case SettingId::UpscaleStyle: return "upscale_style";
        case SettingId::SwapSticks: return "swap_sticks";
        case SettingId::Brightness: return "brightness";
        case SettingId::Contrast: return "contrast";
        case SettingId::Saturation: return "saturation";
        case SettingId::Vision: return "vision";
        default: return "";
    }
}

// The same for all that are kept there.
const char* setting_key(SettingId id) {
    switch (id) {
        case SettingId::UiLanguage: return "ui_language";
        case SettingId::Pointer: return "pointer";
        case SettingId::QuickStart: return "quick_start";
        case SettingId::Split: return "split";
        case SettingId::Region: return "region";
        case SettingId::LinkNotice: return "link_notice";
        case SettingId::Source: return "source";
        case SettingId::DebugHud: return "debug_hud";
        default: return game_setting_key(id);
    }
}

// Those on screen in Settings: a game's, or the general ones.
Settings shown_settings(const App& app) {
    return settings_for(app, app.settings_game, app.settings_handheld);
}

// Keeps `key` as `set` has it, where Settings is showing it from.
void change_shown_setting(App& app, const std::string& key,
                          const Settings& set) {
    if (app.settings_game.empty())
        change_general_setting(app, key, set, app.settings_handheld);
    else
        change_game_setting(app, app.settings_game, key, &set);
}

void open_settings(App& app, Scene back, const std::string& game = "") {
    app.settings_game = game;
    if (!game.empty()) app.settings_cursor = 0;
    app.settings_handheld = app.settings.split && is_handheld();
    app.settings_return = back;
    app.scene = Scene::Settings;
}

bool has_own_setting(const App& app, SettingId id) {
    auto own = app.game_settings.find(app.settings_game);
    if (own == app.game_settings.end()) return false;
    if (id != SettingId::Profile) return own->contains(game_setting_key(id));
    for (const char* key : kProfileKeys)
        if (own->contains(key)) return true;
    return false;
}

std::vector<SettingRow> setting_rows(const App& app) {
    const Settings set = shown_settings(app);
    int changed = 0;
    for (const ButtonUse& use : button_map_from(set.buttons))
        changed += use.changed();
    auto steps = [](int value) {
        return (value > 0 ? "+" : "") + std::to_string(value);
    };
    std::vector<SettingRow> rows = {
        {SettingId::Style, "Style", app.skin.name(),
         "How the library looks: shelves, carousels, grids, lists. A opens the",
         "whole list. In the library, press the right stick for the next one."},
        {SettingId::Look, "Colours & fonts", tr("Customize"),
         "Change the style's colours, font, glass and 3D cases, seeing the",
         "library as you do. Each style remembers a look of its own.", true},
        {SettingId::UiLanguage, "Language",
         set.ui_language < 0 ? trf("Automatic ({})",
                                   kUiLanguageNames[system_language()])
                             : kUiLanguageNames[set.ui_language],
         "The language of the menus. Automatic uses the console's.",
         "Games have a language of their own: see Game language."},
        {SettingId::Pointer, "Mouse in the menus", tr(set.pointer ? "On" : "Off"),
         "Slide a Joy-Con 2 on its edge over the table: R or ZR click (L or ZL",
         "on the left one) and its stick goes up and down the lists."},
        {SettingId::QuickStart, "Continue when opening",
         tr(set.quick_start ? "On" : "Off"),
         "When the app opens, A goes straight to the last game you played.",
         "Any other button leaves you in the library."},
        {SettingId::Split, "TV and handheld",
         tr(set.split ? "Separate settings" : "The same settings"),
         "Separate: picture, volume, vibration, gyro and touch are kept apart",
         "for the TV and for the handheld screen. Y goes from one to the other."},
        {SettingId::Quality, "Stream quality", tr(kQualityLabels[set.quality]),
         set.quality == 3
             ? "Xbox gives 1440p with Game Pass Ultimate and only in some games;"
             : "Higher quality needs a stronger connection — 5 GHz",
         set.quality == 3
             ? "the rest come in 1080p. It takes some 14 GB an hour."
             : "Wi-Fi or docked LAN is recommended for high bitrate."},
        {SettingId::Profile, "Controls profile",
         app.profile_armed ? tr("Press A again to delete it")
                           : profile_name(app, set),
         "Buttons, sticks and motion in one go. What you change below is yours:",
         "A keeps it with a name, to have it in any game."},
        {SettingId::Mapping, "Button layout", tr(kMappingLabels[set.mapping]),
         "Positional keeps the Switch layout under your thumbs;",
         "match labels follows the printed A/B/X/Y letters."},
        {SettingId::Buttons, "Change buttons",
         changed ? trn("change", "changes", changed) : tr("None"),
         "Choose what each button of the Switch is in the game, with turbo and",
         "two at once. It goes on top of the button layout.", true},
        {SettingId::SwapSticks, "Swap the sticks",
         tr(set.swap_sticks ? "On" : "Off"),
         "Each stick does what the other one would.", ""},
        {SettingId::InvertLeft, "Invert left stick",
         tr(kInvertLabels[set.invert_left]),
         "The game gets the left stick the other way round.", ""},
        {SettingId::InvertRight, "Invert right stick",
         tr(kInvertLabels[set.invert_right]),
         "The game gets the right stick the other way round: up and down is",
         "the usual one for those who look as if flying a plane."},
        {SettingId::Curve, "Stick sensitivity", tr(kCurveLabels[set.curve]),
         "Gentle gives finer control near the center, to aim; quick gets to",
         "full speed sooner. All the way is always all the way."},
        {SettingId::Deadzone, "Stick deadzone", tr(kDeadzoneLabels[set.deadzone]),
         "How far a stick must move off-center before it registers —",
         "raise this if a stick drifts or creeps on its own at rest."},
        {SettingId::Gyro, "Aim by moving", tr(kGyroLabels[set.gyro]),
         "Turning the controller, or the console, moves the right stick.",
         "While aiming: only with the game's LT pressed."},
        {SettingId::GyroSpeed, "Motion sensitivity",
         tr(kGyroSpeedLabels[set.gyro_speed]),
         "How much the view turns for what the controller does. It adds up",
         "with the sensitivity the game has for its right stick."},
        {SettingId::GyroInvert, "Invert motion", tr(kInvertLabels[set.gyro_invert]),
         "If the view goes the other way from the controller.", ""},
        {SettingId::Mouse, "Mouse in games", tr(kMouseLabels[set.mouse]),
         set.mouse == 2
             ? "Only in games marked as playable with a mouse: ZR and R are its"
             : "Slide a Joy-Con 2 on its edge over the table to look around.",
         set.mouse == 2
             ? "buttons. In the rest it moves the right stick."
             : "While it moves, aiming by moving the controller waits."},
        {SettingId::MouseSpeed, "Mouse sensitivity",
         tr(kGyroSpeedLabels[set.mouse_speed]),
         "How far the view goes for what the mouse moves. It adds up with the",
         "sensitivity the game has for its right stick."},
        {SettingId::Vibration, "Vibration", tr(kVibrationLabels[set.vibration]),
         "Rumble intensity for the game's vibration effects.",
         "High still leaves headroom to avoid the HD-rumble hum."},
        {SettingId::Server, "Xbox server",
         set.server.empty() ? tr("Automatic") : server_name(set.server),
         "Where your games run. Xbox chooses one for you; here you can see how",
         "far each of them is, and choose another.", true},
        {SettingId::Region, "Region bypass", tr(kRegionLabels[set.region]),
         "Region bypass spoofs your location to Xbox to reach",
         "xCloud from an unsupported country. Use at your own risk."},
        {SettingId::Language, "Game language", tr(kLanguageLabels[set.language]),
         "Sets the streamed console's language for games without",
         "an in-game language menu. Takes effect on next launch."},
        {SettingId::Volume, "Volume",
         std::to_string(static_cast<int>(set.volume * 100 + 0.5f)) + "%",
         "Output volume for streamed audio — raise it if the stream",
         "sounds quiet even with the console at full volume."},
        {SettingId::Pacing, "Video pacing", tr(set.smooth ? "Smooth" : "Standard"),
         "Smooth evens motion out by holding one frame in reserve —",
         "steadier 30 fps scenes for about one frame of extra lag."},
        {SettingId::Upscale, "Upscaling", tr(kUpscaleLabels[set.upscale]),
         "Redraws the video with more lines (FSR 1) for a 1440p or 4K TV.",
         "The handheld screen is 1080p: there it only helps 720p video."},
        {SettingId::UpscaleStyle, "Upscaling style",
         tr(kUpscaleStyleLabels[set.upscale_style]),
         "Clean smooths what it enlarges. Textured gives wood, stone and cloth",
         "their grain back, and the noise of the video with it."},
        {SettingId::Sharpness, "Sharpness", tr(kSharpnessLabels[set.sharpness]),
         "Sharpens the streamed image, which is a touch soft at",
         "cloud bitrates. Low is subtle; High can ring on edges."},
        {SettingId::Brightness, "Brightness", steps(set.look.brightness),
         "Of the game's video. 0 leaves it as it comes.",
         "While playing, the menu changes it only for that game."},
        {SettingId::Contrast, "Contrast", steps(set.look.contrast),
         "Of the game's video. 0 leaves it as it comes.",
         "While playing, the menu changes it only for that game."},
        {SettingId::Saturation, "Saturation", steps(set.look.saturation),
         "Of the game's video. 0 leaves it as it comes.",
         "While playing, the menu changes it only for that game."},
        {SettingId::Vision, "Colour blindness",
         tr(kVisionLabels[set.look.vision]),
         "Moves the colours that are hard to tell apart to others that are not.",
         "Protanopia: red; deuteranopia: green; tritanopia: blue."},
        {SettingId::LinkNotice, "Weak connection notice",
         tr(set.link_notice ? "On" : "Off"),
         "Says it over the game when the network is losing picture or sound,",
         "to tell it apart from the game being slow."},
        {SettingId::Nexus, "Xbox button", tr(kNexusLabels[set.nexus]),
         "Which combo presses the Xbox guide button. L3 + R3",
         "conflicts with games that use both stick clicks."},
        {SettingId::Players, "More players", tr(set.players ? "On" : "Off"),
         "Controllers paired as players 2, 3 and 4 play too.",
         "Off: only the first one reaches the game."},
        {SettingId::Touch, "Touch in games", tr(set.touch ? "On" : "Off"),
         "Experimental: one finger on the screen reaches the game, for",
         "those made for touch. Takes effect on next launch."},
    };
    // Without those that would do nothing.
    auto useless = [&set](const SettingRow& row) {
        switch (row.id) {
            case SettingId::Pointer: return !kHasPointer;
            case SettingId::Upscale: return !kCanUpscale;
            case SettingId::UpscaleStyle:
                return !kCanUpscale || set.upscale == 0;
            case SettingId::GyroSpeed:
            case SettingId::GyroInvert: return set.gyro == 0;
            case SettingId::Mouse: return !kHasPointer;
            case SettingId::MouseSpeed: return !kHasPointer || set.mouse == 0;
            default: return false;
        }
    };
    rows.erase(std::remove_if(rows.begin(), rows.end(), useless), rows.end());
    if (!app.settings_game.empty()) {
        rows.erase(std::remove_if(rows.begin(), rows.end(),
                                  [](const SettingRow& row) {
                                      return row.id != SettingId::Profile &&
                                             !*game_setting_key(row.id);
                                  }),
                   rows.end());
        for (SettingRow& row : rows)
            if (!has_own_setting(app, row.id))
                row.value = trf("{} (general)", row.value);
        return rows;
    }
    if (app.settings.split)
        for (SettingRow& row : rows)
            if (differs_handheld(setting_key(row.id)))
                row.value += std::string("  ·  ") +
                             tr(app.settings_handheld ? "Handheld" : "TV");
    if (!app.consoles.empty())  // only with a linked console
        rows.push_back({SettingId::Source, "Preferred source",
                        set.source == 2   ? console_label(app)
                        : set.source == 1 ? "xCloud"
                                          : tr("Ask every time"),
                        "Where Play launches games: xCloud (cloud servers) or",
                        "remote play from your own console over your network."});
    rows.push_back({SettingId::DebugHud, "Debug HUD",
                    tr(set.debug_hud ? "On" : "Off"),
                    "On-screen overlay with live stream stats (resolution, FPS,",
                    "bitrate, loss). Toggle in-game by holding ZL + ZR + −."});
    rows.push_back({SettingId::Accounts, "Accounts",
                    trn("account", "accounts",
                        static_cast<int>(g_accounts.size())),
                    "Share the console: each account keeps its own sign-in,",
                    "library and favorites. Press A to switch or add one.",
                    true});
    // Sign out lives here rather than on a library shoulder button so a stray
    // press can never log the account out; it also takes a second A to confirm.
    rows.push_back({SettingId::SignOut, "Sign out",
                    app.signout_armed ? tr("Press A again to confirm")
                                      : app.gamertag,
                    "Signs this Switch out of your Microsoft account and clears",
                    "the saved sign-in. Cloud saves and games are not affected.",
                    true});
    return rows;
}

int draw_text_wrapped(App& app, const std::string& text, int x, int y,
                      gfx::FontSize size, gfx::Color color, int max_width,
                      int line_height, int max_lines);

void drop_preview(App& app) {
    for (SDL_Texture*& texture : app.preview) {
        if (texture) SDL_DestroyTexture(texture);
        texture = nullptr;
    }
}

// The library as the style in use shows it, with the player's own games and
// moving, in a corner of another screen. Whole and then halved: from one to the
// other at once it would come out in crumbs.
void draw_library_preview(App& app, const SDL_Rect& rect, bool lively) {
    SDL_Renderer* renderer = app.gfx.renderer();
    if (!app.preview[0]) {
        for (int i = 0; i < 2; ++i) {
            app.preview[i] = SDL_CreateTexture(
                renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET,
                gfx::kWidth >> i, gfx::kHeight >> i);
            if (!app.preview[i]) {
                drop_preview(app);
                return app.gfx.fill(rect, gfx::kBar);
            }
            SDL_SetTextureScaleMode(app.preview[i], SDL_ScaleModeLinear);
            SDL_SetTextureBlendMode(app.preview[i], SDL_BLENDMODE_NONE);
        }
        app.preview_at = 0;
    }
    // Half the frames will do, and fewer when it is not what is looked at.
    const Uint32 now = SDL_GetTicks(), since = now - app.preview_at;
    if (app.preview_at == 0 || since >= (lively ? 30u : 100u)) {
        app.preview_at = std::max<Uint32>(now, 1);
        // What can be pressed is this screen's, not the one in the corner.
        const std::vector<HintHit> hints = app.hint_hits;
        const std::vector<RowHit> rows = app.row_hits;
        if (SDL_SetRenderTarget(renderer, app.preview[0]) == 0) {
            app.gfx.fill({0, 0, gfx::kWidth, gfx::kHeight}, gfx::kBg);
            draw_library(app, std::min(0.1f, since / 1000.0f));
            SDL_SetRenderTarget(renderer, app.preview[1]);
            SDL_RenderCopy(renderer, app.preview[0], nullptr, nullptr);
        }
        SDL_SetRenderTarget(renderer, nullptr);
        app.hint_hits = hints;
        app.row_hits = rows;
    }
    app.gfx.draw_texture(app.preview[1], rect);
}

// The style's row in Settings: as tall as several, with the preview in it.
void draw_style_row(App& app, const SettingRow& style, const SDL_Rect& row,
                    int index, bool focused) {
    const int h = row.h - 32, w = h * gfx::kWidth / gfx::kHeight;
    const SDL_Rect view = {row.x + row.w - 16 - w, row.y + 16, w, h};
    draw_library_preview(app, view, focused);
    app.gfx.frame({view.x, view.y, view.w, view.h},
                  focused ? gfx::kFocus : gfx::kChipEdge, focused ? 3 : 2);

    const int x = row.x + 68, room = view.x - x - 48;
    app.gfx.text(tr(style.title), x, row.y + 24, gfx::FontSize::Body,
                 gfx::kText);
    const std::string place = trf("{} of {}", std::to_string(app.skin.place() + 1),
                                  std::to_string(app.skin.count()));
    app.gfx.text(place,
                 x + room - app.gfx.text_width(place, gfx::FontSize::Small),
                 row.y + 32, gfx::FontSize::Small, gfx::kTextDim);
    int nx = x;
    if (focused) {
        app.gfx.text("‹", nx, row.y + 90, gfx::FontSize::Title, gfx::kTextDim);
        app.row_hits.push_back({{nx - 24, row.y + 80, 80, 90}, index, -1});
        nx += 44;
    }
    nx += app.gfx.text(
              fit_text(app, style.value, gfx::FontSize::Title, room - 100), nx,
              row.y + 90, gfx::FontSize::Title,
              focused ? gfx::kFocus : gfx::kAccent) +
          24;
    if (focused)
        app.gfx.text("›", nx, row.y + 90, gfx::FontSize::Title, gfx::kTextDim);
    draw_text_wrapped(app, tr(app.skin.about()), x, row.y + 178,
                      gfx::FontSize::Small, gfx::kTextDim, room, 36, 3);
}

void draw_settings(App& app) {
    const int owner = find_game(app, app.settings_game);
    app.gfx.text(owner < 0 ? tr("Settings") +
                                 (app.settings.split
                                      ? std::string("  ·  ") +
                                            tr(app.settings_handheld
                                                   ? "Handheld"
                                                   : "TV")
                                      : std::string())
                           : fit_text(app,
                                      trf("Only for {}",
                                          shown_name(app.games[owner])),
                                      gfx::FontSize::Title,
                                      gfx::kWidth - 2 * kMargin),
                 kMargin, 48, gfx::FontSize::Title, gfx::kText);

    std::vector<SettingRow> rows = setting_rows(app);
    app.settings_cursor = std::clamp(app.settings_cursor, 0,
                                     static_cast<int>(rows.size()) - 1);
    const SettingRow& current = rows[app.settings_cursor];
    bool danger = current.id == SettingId::SignOut && app.signout_armed;
    // The list must clear the note box at y=820, which fits 8 rows at the
    // tightened 78/70 pitch. Volume + pacing + Debug HUD (+ source + sign out on
    // a linked console) overflow that, so instead of shrinking rows further the
    // list scrolls: an 8-row window slides only when the cursor crosses its
    // edge, and dots mark hidden rows. Up to 7 rows keeps the original 108/92.
    // The style's row takes the place of four: it shows what it looks like.
    constexpr int kVisibleRows = 8, kStyleRows = 4;
    const int count = static_cast<int>(rows.size());
    auto places = [&rows](int from, int to) {  // both included
        int sum = 0;
        for (int i = from; i <= to; ++i)
            sum += rows[i].id == SettingId::Style ? kStyleRows : 1;
        return sum;
    };
    // It moves only as far as needed to have the cursor in it.
    int& first = app.settings_first;
    first = std::clamp(first, 0, app.settings_cursor);
    while (places(first, app.settings_cursor) > kVisibleRows) ++first;
    while (first > 0 && places(first - 1, count - 1) <= kVisibleRows) --first;
    int shown = 0;
    while (first + shown < count && places(first, first + shown) <= kVisibleRows)
        ++shown;
    int pitch = shown <= 6 ? 108 : shown <= 7 ? 92 : 78;
    int row_h = shown <= 7 ? 96 : 70;
    if (places(first, first + shown - 1) != shown) pitch = 78, row_h = 70;
    if (first > 0)
        app.gfx.text("· · ·", 120 + (gfx::kWidth - 240) / 2 - 24, 140,
                     gfx::FontSize::Small, gfx::kFaint);
    if (first + shown < static_cast<int>(rows.size()))
        app.gfx.text("· · ·", 120 + (gfx::kWidth - 240) / 2 - 24,
                     170 + (places(first, first + shown - 1) - 1) * pitch +
                         row_h + 4,
                     gfx::FontSize::Small, gfx::kFaint);
    for (int i = first; i < first + shown; ++i) {
        SDL_Rect row = {120, 170 + places(first, i - 1) * pitch,
                        gfx::kWidth - 240,
                        (places(i, i) - 1) * pitch + row_h};
        int text_y = row.y + (row.h - 44) / 2;
        bool focused = i == app.settings_cursor;
        app.row_hits.push_back({row, i});
        // Row-focus variant (card 1g): wide elements don't scale — surface
        // lift + 10px side bar + 4px border + one glow frame instead.
        app.gfx.fill(row, focused ? gfx::kSurfaceHi : gfx::kSurface);
        if (focused) {
            app.gfx.fill({row.x, row.y, 10, row.h}, gfx::kFocus);
            app.gfx.frame(row, gfx::kFocus, 4);
            app.gfx.frame({row.x - 4, row.y - 4, row.w + 8, row.h + 8},
                          {gfx::kFocus.r, gfx::kFocus.g, gfx::kFocus.b, 90},
                          5);
        }
        if (rows[i].id == SettingId::Style) {
            draw_style_row(app, rows[i], row, i, focused);
            continue;
        }
        app.gfx.text(tr(rows[i].title), row.x + 68, text_y,
                     gfx::FontSize::Body, gfx::kText);
        int vw = app.gfx.text_width(rows[i].value, gfx::FontSize::Body);
        if (rows[i].opens) {
            // Action rows: no ‹ › carets (A opens/confirms them), and the
            // armed sign-out reads as danger.
            app.gfx.text(rows[i].value, row.x + row.w - 44 - vw, text_y,
                         gfx::FontSize::Body,
                         focused && danger ? gfx::kError
                         : focused         ? gfx::kText
                                           : gfx::kTextDim);
        } else if (focused) {
            int vx = row.x + row.w - 44 - vw;
            app.gfx.text("‹", vx - 56, text_y, gfx::FontSize::Body,
                         gfx::kTextDim);
            app.row_hits.push_back({{vx - 80, row.y, 70, row.h}, i, -1});
            app.gfx.text(rows[i].value, vx, text_y, gfx::FontSize::Body,
                         gfx::kFocus);
            app.gfx.text("›", row.x + row.w - 44 + 20, text_y,
                         gfx::FontSize::Body, gfx::kTextDim);
        } else {
            app.gfx.text(rows[i].value, row.x + row.w - 44 - vw, text_y,
                         gfx::FontSize::Body, gfx::kAccent);
        }
    }

    // Contextual note: a fixed structured box (fill kBar + frame + accent
    // side bar), swapping content with the focused row. The bar turns kWarn
    // while Region bypass is active.
    SDL_Rect note = {120, 820, gfx::kWidth - 240, 120};
    app.gfx.fill(note, gfx::kBar);
    app.gfx.frame(note, gfx::kChip, 2);
    app.gfx.fill({note.x + 28, note.y + 28, 8, 64},
                 danger ? gfx::kError
                 : app.settings.region != 0 ? gfx::kWarn
                                            : gfx::kAccent);
    app.gfx.text(tr(current.line1), note.x + 64, note.y + 20, gfx::FontSize::Note,
                 gfx::kTextDim);
    app.gfx.text(tr(current.line2), note.x + 64, note.y + 60, gfx::FontSize::Note,
                 gfx::kTextDim);

    if (!app.last_exit_step.empty())
        app.gfx.text("debug · last exit reached: " + app.last_exit_step,
                     kMargin, kFooterY - 36, gfx::FontSize::Small,
                     gfx::kFaint);
    std::vector<Hint> hints = {{"◀ ▶", "Change"}, {"B", "Back"}};
    std::string update;
    if (app.updates) {
        const Updater::Status status = app.updates->status();
        switch (status.state) {
            case Updater::State::None: break;
            case Updater::State::Available:
                update = trf("{} is out", status.version);
                break;
            case Updater::State::Downloading:
                update = trf("downloading {}: {} %", status.version,
                             std::to_string(status.percent));
                break;
            case Updater::State::Ready:
                update = trf("{} is ready: open the app again", status.version);
                break;
        }
    }
    const std::string about = "NXCloud Gaming " GNX_VERSION +
                              (update.empty() ? "" : "  ·  " + update);
    if (current.id == SettingId::SignOut)
        hints[0] = {"A", app.signout_armed ? "Confirm sign out" : "Sign out",
                    true};
    else if (current.opens)
        hints[0] = {"A", "Open", true};
    else if (current.id == SettingId::Style)
        hints.insert(hints.begin(), {"A", "All styles", true});
    else if (current.id == SettingId::Profile) {
        const auto all = control_profiles(app);
        const int now = profile_of(all, shown_settings(app));
        if (now < 0)
            hints.insert(hints.begin(), {"A", "Save with a name", true});
        else if (all[now].own)
            hints.insert(hints.begin(), {"A", "Delete", true});
    }
    if (has_own_setting(app, current.id))
        hints.insert(hints.begin() + 1, {"X", "As in general"});
    if (app.settings.split)
        hints.insert(hints.end() - 1,
                     {"Y", app.settings_handheld ? "See the TV's"
                                                 : "See the handheld's"});
    draw_hints(app, hints);
    app.gfx.text(about, kMargin, kFooterY + 26, gfx::FontSize::Small,
                 update.empty() ? gfx::kFaint : gfx::kWarn);
}

// What the controller does in the game, with these settings.
// A on the profile's row: what there is gets a name, or one of the player's is
// deleted the second time.
void keep_profile(App& app) {
    const Settings set = shown_settings(app);
    const auto all = control_profiles(app);
    const int now = profile_of(all, set);
    if (now >= 0) {
        if (!all[now].own) return;
        if (!app.profile_armed) {
            app.profile_armed = true;
            return;
        }
        app.profile_armed = false;
        for (auto one = app.own_profiles.begin(); one != app.own_profiles.end();
             ++one)
            if (one->name == all[now].name) {
                app.own_profiles.erase(one);
                break;
            }
        save_own_profiles(app);
        return;
    }
    bool accepted = false;
    const std::string name =
        keyboard_input("", "A name for these controls", &accepted);
    if (!accepted || name.find_first_not_of(' ') == std::string::npos) return;
    ControlProfile mine{name, json::object(), true};
    const json values = settings_json(set);
    for (const char* key : kProfileKeys) mine.set[key] = values[key];
    auto same = std::find_if(
        app.own_profiles.begin(), app.own_profiles.end(),
        [&name](const ControlProfile& one) { return one.name == name; });
    if (same != app.own_profiles.end()) *same = mine;
    else app.own_profiles.push_back(mine);
    save_own_profiles(app);
}

PadShape pad_shape(const Settings& set) {
    PadShape shape;
    shape.mapping = set.mapping;
    shape.buttons = button_map_from(set.buttons);
    shape.deadzone = kDeadzoneValues[set.deadzone];
    shape.curve = kCurveValues[set.curve];
    shape.invert_left = set.invert_left;
    shape.invert_right = set.invert_right;
    shape.nexus = set.nexus;
    shape.swap_sticks = set.swap_sticks;
    return shape;
}

// Scene::Buttons: the Switch's buttons in two columns, and what each one is.
void draw_buttons(App& app) {
    const PadShape shape = pad_shape(shown_settings(app));
    const int owner = find_game(app, app.settings_game);
    std::string title = tr("Change buttons");
    if (owner >= 0) title += "  ·  " + shown_name(app.games[owner]);
    app.gfx.text(fit_text(app, title, gfx::FontSize::Title,
                          gfx::kWidth - 2 * kMargin),
                 kMargin, 48, gfx::FontSize::Title, gfx::kText);
    constexpr int kRows = kPadButtons / 2, kW = 820, kPitch = 82;
    for (int i = 0; i < kPadButtons; ++i) {
        const SDL_Rect row = {120 + i / kRows * (kW + 40),
                              160 + i % kRows * kPitch, kW, 72};
        const bool focused = i == app.buttons_cursor;
        const ButtonUse& use = shape.buttons[i];
        app.row_hits.push_back({row, i});
        app.gfx.fill(row, focused ? gfx::kSurfaceHi : gfx::kSurface);
        if (focused) {
            app.gfx.fill({row.x, row.y, 10, row.h}, gfx::kFocus);
            app.gfx.frame(row, gfx::kFocus, 4);
        }
        app.gfx.text(tr(kPadLabels[i]), row.x + 40, row.y + 14,
                     gfx::FontSize::Body, gfx::kText);
        std::string value =
            tr(kXboxLabels[static_cast<int>(xbox_button(shape, i))]);
        if (use.also >= 0) value += std::string(" + ") + tr(kXboxLabels[use.also]);
        if (use.turbo) value += std::string("  ·  ") + tr("Turbo");
        const int vx = row.x + row.w - 60 -
                       app.gfx.text_width(value, gfx::FontSize::Body);
        app.gfx.text(value, vx, row.y + 14, gfx::FontSize::Body,
                     use.changed() ? gfx::kWarn
                     : focused ? gfx::kFocus
                               : gfx::kAccent);
        if (!focused) continue;
        app.gfx.text("‹", vx - 56, row.y + 14, gfx::FontSize::Body,
                     gfx::kTextDim);
        app.gfx.text("›", row.x + row.w - 40, row.y + 14, gfx::FontSize::Body,
                     gfx::kTextDim);
        app.row_hits.push_back({{vx - 80, row.y, 70, row.h}, i, -1});
    }
    app.gfx.text(tr("On the left the Switch's button; on the right, what the "
                    "game gets. Turbo presses it again and again while it is "
                    "held; a second button goes down with the first."),
                 120, 860, gfx::FontSize::Small, gfx::kTextDim);
    std::vector<Hint> hints = {{"◀ ▶", "Change"},
                               {"A", "Turbo"},
                               {"ZR", "Second button"}};
    if (shape.buttons[app.buttons_cursor].changed())
        hints.push_back({"X", "As it was"});
    if (shape.buttons != no_button_changes())
        hints.push_back({"Y", "All as they were"});
    hints.push_back({"B", "Back"});
    draw_hints(app, hints);
}

#ifdef GNX_NATIVE_STREAM
PadView pad_view(SDL_Joystick* joystick) {
    PadView view;
    if (!joystick) return view;
    for (int i = 0; i < kPadButtons; ++i)
        if (SDL_JoystickGetButton(joystick, i)) view.buttons |= 1u << i;
    for (int i = 0; i < 4; ++i)
        view.axes[i] = SDL_JoystickGetAxis(joystick, i) / 32767.0f;
    return view;
}

// How player 1's controller is being moved, or the console itself if it has
// its Joy-Con on. False: it has no sensors, or they are not heard from.
bool read_motion(Motion& motion) {
#ifdef __SWITCH__
    static HidSixAxisSensorHandle handles[4];  // handheld, Pro, left, right
    static bool started = false;
    if (!started) {
        started = true;
        hidGetSixAxisSensorHandles(&handles[0], 1, HidNpadIdType_Handheld,
                                   HidNpadStyleTag_NpadHandheld);
        hidGetSixAxisSensorHandles(&handles[1], 1, HidNpadIdType_No1,
                                   HidNpadStyleTag_NpadFullKey);
        hidGetSixAxisSensorHandles(&handles[2], 2, HidNpadIdType_No1,
                                   HidNpadStyleTag_NpadJoyDual);
        for (const HidSixAxisSensorHandle& handle : handles)
            hidStartSixAxisSensor(handle);
    }
    int from, or_else = -1;
    const u32 first = hidGetNpadStyleSet(HidNpadIdType_No1);
    if (hidGetNpadStyleSet(HidNpadIdType_Handheld) &
        HidNpadStyleTag_NpadHandheld)
        from = 0;
    else if (first & HidNpadStyleTag_NpadFullKey)
        from = 1;
    else if (first & HidNpadStyleTag_NpadJoyDual)
        from = 3, or_else = 2;  // the right one aims
    else
        return false;
    HidSixAxisSensorState state;
    auto read = [&state](int which) {
        state = {};
        return which >= 0 &&
               hidGetSixAxisSensorStates(handles[which], &state, 1) > 0 &&
               (state.attributes & HidSixAxisSensorAttribute_IsConnected);
    };
    if (!read(from) && !read(or_else)) return false;
    motion = {{state.angular_velocity.x, state.angular_velocity.y,
               state.angular_velocity.z},
              {state.acceleration.x, state.acceleration.y,
               state.acceleration.z}};
    return true;
#else
    (void)motion;
    return false;
#endif
}

// Drain the newest rumble command from the engine and drive the motors, then
// service the auto-stop timer. Runs every frame on the main thread. The setting
// gates it: when vibration is off we stop and never start. See SwitchRumble for
// why this goes through libnx instead of SDL_JoystickRumble.
void apply_rumble(App& app) {
#ifdef __SWITCH__
    Uint32 now = SDL_GetTicks();
    float gain = kVibrationGain[std::clamp(app.play_settings.vibration, 0,
                                           kVibrationLevels - 1)];
    stream::Engine::RumbleCommand cmd;
    if (app.engine->take_rumble(cmd)) {
        if (gain > 0.0f)
            app.rumble.play(cmd.low / 65535.0f, cmd.high / 65535.0f, gain,
                            cmd.duration_ms, now);
        else
            app.rumble.stop();
    }
    app.rumble.tick(now);
#else
    stream::Engine::RumbleCommand cmd;
    (void)app.engine->take_rumble(cmd);  // PC: no rumble hardware
#endif
}

// Shared error card (cards 1i/1j): top 8px error band + a boxed card with
// an "!" glyph header, message body, and optional context/log lines.
// Returns the y where extra content (suggestion box) may continue.
// Turn a raw engine/HTTP error into a short, actionable line. Unmatched errors
// fall through unchanged; the full text is always in stream-log.txt.
std::string friendly_error(const std::string& raw) {
    std::string s = lowercase(raw);
    auto has = [&](const char* n) { return s.find(n) != std::string::npos; };
    if (has("resolve host") || has("couldn't resolve") || has("could not resolve"))
        return tr("Couldn't reach Microsoft sign-in (DNS). Check your connection; "
               "on a shared PC or phone hotspot, set a manual DNS such as "
               "1.1.1.1 on the console.");
    if (has("timed out") || has("timeout"))
        return tr("The connection timed out. Check your network and try again.");
    if (has("connection refused") || has("connect to host") ||
        has("couldn't connect") || has("could not connect"))
        return tr("Couldn't connect to the server. Check your internet and retry.");
    if (has("agentcommanderror"))
        return tr("Your console didn't accept the session. Make sure it's on (or "
               "in Instant-on) and try again.");
    if (has("401") || has("403") || has("unauthorized") || has("token"))
        return tr("Sign-in expired or was rejected. Try signing in again.");
    const std::string failed = "Session failed: ";
    if (raw.compare(0, failed.size(), failed) == 0)
        return trf("Session failed: {}", raw.substr(failed.size()));
    return tr(raw);
}

// Word-wrap `text` to lines no wider than max_width at `size`, drawing them from
// (x, y) downward; caps at max_lines and ellipsizes the overflow. Returns the y
// just past the last line. Fixes long errors spilling outside their card.
int draw_text_wrapped(App& app, const std::string& text, int x, int y,
                      gfx::FontSize size, gfx::Color color, int max_width,
                      int line_h, int max_lines) {
    auto width = [&](const std::string& s) { return app.gfx.text_width(s, size); };
    std::vector<std::string> words;
    for (size_t i = 0; i < text.size();) {
        while (i < text.size() && text[i] == ' ') ++i;
        size_t start = i;
        while (i < text.size() && text[i] != ' ') ++i;
        if (i > start) words.push_back(text.substr(start, i - start));
    }
    std::string line;
    int lines = 0;
    for (size_t w = 0; w < words.size(); ++w) {
        std::string cand = line.empty() ? words[w] : line + " " + words[w];
        if (width(cand) <= max_width) {
            line = cand;
            continue;
        }
        if (line.empty()) {  // a single word wider than the box: hard-truncate
            line = words[w];
            while (line.size() > 1 && width(line) > max_width) line.pop_back();
            continue;
        }
        if (lines >= max_lines - 1) {  // no more room: ellipsize and stop
            while (!line.empty() && width(line + "...") > max_width) line.pop_back();
            app.gfx.text(line + "...", x, y, size, color);
            return y + line_h;
        }
        app.gfx.text(line, x, y, size, color);
        y += line_h;
        ++lines;
        line = words[w];
        while (line.size() > 1 && width(line) > max_width) line.pop_back();
    }
    if (!line.empty()) {
        app.gfx.text(line, x, y, size, color);
        y += line_h;
    }
    return y;
}

int draw_error_card(App& app, const SDL_Rect& card, const char* title,
                    const std::string& message, const std::string& context,
                    bool show_log_path) {
    app.gfx.fill({0, 0, gfx::kWidth, 8}, gfx::kError);
    app.gfx.fill(card, gfx::kBar);
    app.gfx.frame(card, gfx::kChipEdge, 2);

    SDL_Rect icon = {card.x + 48, card.y + 36, 56, 56};
    app.gfx.fill(icon, {42, 20, 22});
    app.gfx.frame(icon, gfx::kError, 3);
    app.gfx.text_centered("!", icon.x + 28, icon.y + 10, gfx::FontSize::Body,
                          gfx::kError);
    app.gfx.text(tr(title), icon.x + 80, card.y + 34, gfx::FontSize::Title,
                 gfx::kError);
    app.gfx.fill({card.x, card.y + 128, card.w, 2}, gfx::kChip);

    int y = card.y + 164;
    y = draw_text_wrapped(app, friendly_error(message), card.x + 48, y,
                          gfx::FontSize::Body, gfx::kText, card.w - 96, 46, 4);
    y += 12;
    if (!context.empty()) {
        app.gfx.text(context, card.x + 48, y, gfx::FontSize::Note,
                     gfx::kTextDim);
        y += 52;
    }
    if (show_log_path) {
        std::string log_file = data_path("stream-log.txt");
        log_file.erase(0, log_file.find('/'));  // without the "sdmc:"
        SDL_Rect log = {card.x + 48, y, card.w - 96, 56};
        app.gfx.fill(log, gfx::kSurface);
        app.gfx.text(trf("log: {}", log_file), log.x + 24,
                     log.y + 12, gfx::FontSize::Small, gfx::kTextDim);
        y += 76;
    }
    return y;
}

// What connecting takes, in seconds: to an Xbox and to the cloud apart.
std::string load_times_path() { return data_path("load-times.json"); }

void read_load_times(App& app) {
    std::ifstream in(load_times_path());
    const json data = json::parse(in, nullptr, false);
    if (!data.is_object()) return;
    for (const auto& [where, seconds] : data.items())
        if (seconds.is_number())
            app.load_times[where] =
                std::clamp(seconds.get<int>(), 0, 600);
}

// The picture has arrived. Near what it has been taking, not what it took once.
void note_load_time(App& app) {
    if (!app.load_timed) return;
    app.load_timed = false;
    const int took = std::clamp(static_cast<int>(app.loading.seconds()), 1, 600);
    int& usual = app.load_times[app.launching_home ? "home" : "cloud"];
    usual = usual > 0 ? (usual * 2 + took + 1) / 3 : took;
    std::ofstream(load_times_path()) << json(app.load_times).dump();
}

// From Play until the game's picture. `cover`: how far it is gone into black,
// which is what the video comes out of.
void draw_connecting(App& app, const std::string& status, int step, int wait,
                     float dt, float cover = 0) {
    const Game& game = app.launch_game;
    const bool is_game = !game.product_id.empty();
    const char* locale = kUiLanguageLocales[ui_language()];
    LoadingView view;
    view.title = game.name.empty() ? game.title_id : game.name;
    view.item.title = view.title;
    view.item.publisher = game.publisher;
    view.item.color =
        skin_color(is_game ? cover_hue(game.title_id) : gfx::palette.accent);
    if (is_game) view.item.cover = game_poster(app, game, 720);

    const StorePage* page = nullptr;
    const bool asked = is_game && app.store_pages->state(game.product_id, locale,
                                                         &page) ==
                                      StorePages::State::Loading;
    view.boxed = is_game;
    const int hero = game.hero_url.empty() ? 0 : 1;
    // First the player's own, the newest of them.
    std::vector<const CaptureFile*> own;
    for (const CaptureFile& file : app.captures)
        if (!file.clip && own.size() < 4) own.push_back(&file);
    const int mine = static_cast<int>(own.size());
    view.pictures =
        mine + hero + (page ? std::min<int>(page->screenshots.size(), 8) : 0);
    view.picture = [&, mine](int index) {
        if (index < mine) return capture_picture(app, *own[index], true);
        index -= mine;
        return index < hero ? game_hero(app, game)
                            : screenshot(app, game, *page, index - hero, true);
    };

    view.chips.push_back(
        app.launching_home
            ? console_label(app)
            : std::string("xCloud  ·  ") +
                  tr(kQualityLabels[app.play_settings.quality]));
    const std::time_t now = std::time(nullptr);
    char clock[16];
    std::strftime(clock, sizeof(clock), "%H:%M", std::localtime(&now));
    const int battery = battery_percent();
    view.chips.push_back(battery < 0 ? std::string(clock)
                                     : std::string(clock) + "  ·  " +
                                           trf("Battery {} %",
                                               std::to_string(battery)));

    if (is_game) {
        view.about = game.publisher;
        const std::string genres = game_tag_list(game, 'g', 3);
        if (!genres.empty())
            view.about += (view.about.empty() ? "" : "  ·  ") + genres;
        if (leaving_soon(game))
            view.notice = tr("Leaves ") + pretty_date(game.leaving);
        else if (game.needs_ad_offering() && game.max_session_secs > 0 &&
                 !app.launching_home)
            view.notice = trf("sessions end after {} minutes",
                              std::to_string(game.max_session_secs / 60));
        const PlayLog::Entry& entry = app.play_log.of(game.title_id);
        const std::string played = played_text(entry.seconds);
        if (played.empty()) {
            view.figures.push_back({tr("Time played"), tr("First time")});
        } else {
            view.figures.push_back({tr("Time played"), played});
            view.figures.push_back({tr("Last time"),
                                    last_played_text(entry.last, now)});
        }
        auto dated = [&](const char* what, const std::string& iso) {
            const std::string date = pretty_date(iso);
            if (!date.empty() && !asked) view.facts.push_back(tr(what) + date);
        };
        dated("Released ", game.released);
        dated("Added ", game.added);
        if (page) view.description = page->description;
        app.achievements =
            app.store_pages->achievements(game.product_id, locale);
        view.achievements = app.achievements;
        view.achievements_line = achievements_line(app);
        view.icon = [&app](const Achievement& one) -> const Covers::Image* {
            if (one.icon.empty()) return nullptr;
            return app.covers->picture(
                "ach." + std::to_string(std::hash<std::string>{}(one.icon)),
                one.icon);
        };
    } else {
        view.about = tr("Remote play over your network");
    }

    view.status = status;
    view.step = std::clamp(step, 0, kLoadingSteps - 1);
    // Time in a queue says nothing of the next time.
    if (wait >= 0) {
        app.load_timed = false;
        view.wait = wait == 0
                        ? std::string(tr("It should be your turn any moment now"))
                        : trf("Xbox estimates a wait of {} min",
                              std::to_string((wait + 59) / 60));
    }
    auto usual = app.load_times.find(app.launching_home ? "home" : "cloud");
    if (usual != app.load_times.end() && wait < 0) view.usual = usual->second;

    app.loading.draw(app.gfx, view, dt);
    draw_header(app);
    std::vector<Hint> hints;
    if (app.loading.pages() > 1) hints.push_back({"◀ ▶", "Change"});
    hints.push_back({"B", "Cancel"});
    draw_hints(app, hints, /*with_bar=*/false);
    if (cover > 0)
        app.gfx.fill({0, 0, gfx::kWidth, gfx::kHeight},
                     {0, 0, 0, static_cast<Uint8>(255 * cover)});
}

// Map the engine's status line onto the 4 real connection stages shown under
// the progress bar.
// The engine's stage, which may end in "... (attempt 2 of 6)".
std::string stream_status(const std::string& status) {
    size_t at = status.find(" (attempt "), of = status.find(" of ", at);
    if (at == std::string::npos || of == std::string::npos) return tr(status);
    size_t number = at + 10;
    return tr(status.substr(0, at)) + " " +
           trf("(attempt {} of {})", status.substr(number, of - number),
               status.substr(of + 4, status.size() - of - 5));
}

int stream_phase(const std::string& status) {
    std::string s = lowercase(status);
    if (s.find("video") != std::string::npos ||
        s.find("frame") != std::string::npos)
        return 3;
    if (s.find("dtls") != std::string::npos ||
        s.find("handshake") != std::string::npos ||
        s.find("srtp") != std::string::npos)
        return 2;
    if (s.find("ice") != std::string::npos ||
        s.find("candidate") != std::string::npos ||
        s.find("connect") != std::string::npos)
        return 1;
    return 0;
}

void send_input(App& app, SDL_Joystick* joystick);

void draw_stream(App& app, SDL_Joystick* joystick) {
    stream::EngineState state = app.engine->state();

    // Pure black behind everything: the video arrives over black, so the
    // SDL->deko3d handoff never flashes a colored frame.
    app.gfx.fill({0, 0, gfx::kWidth, gfx::kHeight}, {0, 0, 0});

    if (state == stream::EngineState::Failed) {
        SDL_Rect card = {460, 250, 1000, 460};
        draw_error_card(app, card, "Stream failed",
                        app.engine->error(),
                        app.launch_game.name.empty() ? app.launch_game.title_id
                                                     : app.launch_game.name,
                        true);
        draw_hints(app, {{"A", "Retry", true}, {"B", "Back to library"}});
        return;
    }

    SDL_Texture* frame = app.engine->pump_video();
    if (frame) {
        // Letterbox to preserve aspect.
        int width = app.engine->video_width();
        int height = app.engine->video_height();
        SDL_Rect destination = {0, 0, gfx::kWidth, gfx::kHeight};
        if (width > 0 && height > 0) {
            float scale = std::min(
                static_cast<float>(gfx::kWidth) / width,
                static_cast<float>(gfx::kHeight) / height);
            destination.w = static_cast<int>(width * scale);
            destination.h = static_cast<int>(height * scale);
            destination.x = (gfx::kWidth - destination.w) / 2;
            destination.y = (gfx::kHeight - destination.h) / 2;
        }
        app.gfx.draw_texture(frame, destination);
        send_input(app, joystick);
        apply_rumble(app);

        if (SDL_GetTicks() < app.stream_hint_until) {
            app.gfx.fill({0, kFooterY, gfx::kWidth, kFooterH},
                         {0, 0, 0, 153});
            app.gfx.text_centered(
                tr("Hold  −  and  +  together to leave the stream"),
                gfx::kWidth / 2, gfx::kHeight - 62, gfx::FontSize::Small,
                gfx::kTextDim);
        }
        return;
    }

    const std::string status = app.engine->status();
    draw_connecting(app, stream_status(status), stream_phase(status),
                    app.engine->wait_seconds(), app.frame_time);
}
#endif

// The error card wraps to four lines, and a TLS failure with its backend
// detail overruns that -- the part that gets cut is exactly the part worth
// reading. Keep the full text on the SD card as well.
void log_fatal(const std::string& message) {
#ifdef __SWITCH__
    if (FILE* f = std::fopen(data_path("error-log.txt").c_str(), "a")) {
        std::fprintf(f, "%s\n", message.c_str());
        std::fclose(f);
    }
#else
    (void)message;
#endif
}

void draw_fatal(App& app) {
    SDL_Rect card = {410, 180, 1100,
                     app.fatal.find("streaming login") != std::string::npos
                         ? 560
                         : 400};
    int y = draw_error_card(app, card, "Something went wrong", app.fatal, "",
                            false);
    // The streaming-login step is the geo gate; if it failed, point the user
    // at Region bypass instead of leaving a dead end (card 1j).
    if (app.fatal.find("streaming login") != std::string::npos) {
        SDL_Rect tip = {card.x + 48, y, card.w - 96, 150};
        app.gfx.fill(tip, gfx::kSurface);
        app.gfx.frame(tip, gfx::kWarn, 2);
        app.gfx.fill({tip.x + 28, tip.y + 28, 8, 94}, gfx::kWarn);
        app.gfx.text(tr("Xbox Cloud Gaming may be unavailable in your region."),
                     tip.x + 64, tip.y + 22, gfx::FontSize::Note, gfx::kText);
        app.gfx.text(tr("Press ZL for Settings, turn on Region bypass, then X."),
                     tip.x + 64, tip.y + 74, gfx::FontSize::Note,
                     gfx::kTextDim);
    }
    draw_hints(app, {{"X", "Retry", true},
                     {"ZL", "Settings"},
                     {"−", "Sign out"},
                     {"+", "Exit"}});
}

// ---- input ----------------------------------------------------------------

struct Input {
    bool a = false, b = false, x = false, y = false;
    bool up = false, down = false, left = false, right = false;
    bool plus = false, minus = false, zl = false, zr = false;
    bool l = false, r = false;
    bool stick = false;            // right stick pressed in: next style
    bool lstick = false;           // left stick pressed in: a random game
    bool quit = false;
    bool joystick_reopened = false;  // zombie-handle recovery fired this poll
    bool touch = false;            // a finger tapped this frame
    int touch_x = 0, touch_y = 0;  // tap position in 1920x1080 design space
    int swipe_rows = 0;            // vertical swipe -> grid rows to scroll
    int swipe_cols = 0;            // horizontal swipe -> games to go along
    std::vector<xcloud::TouchEvent> fingers;  // the first finger, as it moves
    bool pointer = false;  // the tap is a click of the pointer
};

// A tap on one of the rows drawn. True: do what the row does; with a finger
// the first tap only goes to it. `step` is -1 on its ‹.
bool tap_row(const App& app, const Input& input, int& cursor, int& step) {
    step = 1;
    if (!input.touch) return false;
    const SDL_Point at = {input.touch_x, input.touch_y};
    for (auto hit = app.row_hits.rbegin(); hit != app.row_hits.rend(); ++hit) {
        if (!SDL_PointInRect(&at, &hit->rect)) continue;
        const bool there = cursor == hit->index;
        cursor = hit->index;
        if (hit->step) step = hit->step;
        return there || input.pointer;
    }
    return false;
}

Input poll_input(SDL_Joystick*& joystick, Pointer& pointer) {
    Input input;
    static float s_touch_down_x = 0, s_touch_down_y = 0;
    static bool s_touching = false;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) input.quit = true;
        pointer.event(event);
        // Controller hotplug. Detaching the Joy-Cons mid-game (or pairing a
        // Pro Controller) re-enumerates the controller: the handle opened at
        // startup goes dead and every button read returns 0 forever -- the
        // app looked frozen to input until an unrelated pairing shuffle
        // happened to revive device 0. On any add/remove, drop the old
        // handle and re-open player 1, which is whatever the console now
        // considers the primary controller.
        if (event.type == SDL_JOYDEVICEADDED ||
            event.type == SDL_JOYDEVICEREMOVED) {
            if (joystick) SDL_JoystickClose(joystick);
            joystick = SDL_JoystickOpen(0);
        }
        if (event.type == SDL_FINGERDOWN || event.type == SDL_FINGERUP ||
            event.type == SDL_FINGERMOTION) {
            using xcloud::TouchEvent;
            static bool s_on = false;  // a finger is followed; others are not
            static SDL_FingerID s_finger = 0;
            const bool down = event.type == SDL_FINGERDOWN;
            if (down ? !s_on : s_on && event.tfinger.fingerId == s_finger) {
                const TouchEvent::Type type =
                    down ? TouchEvent::Down
                    : event.type == SDL_FINGERUP ? TouchEvent::Up
                                                 : TouchEvent::Move;
                input.fingers.push_back(
                    {type, event.tfinger.x, event.tfinger.y});
                s_finger = event.tfinger.fingerId;
                s_on = type != TouchEvent::Up;
            }
        }
        if (event.type == SDL_FINGERDOWN) {  // remember where the touch began
            s_touch_down_x = event.tfinger.x;
            s_touch_down_y = event.tfinger.y;
            s_touching = true;
        }
        if (event.type == SDL_FINGERUP && s_touching) {
            s_touching = false;
            int dx = static_cast<int>((event.tfinger.x - s_touch_down_x) *
                                      gfx::kWidth);
            int dy = static_cast<int>((event.tfinger.y - s_touch_down_y) *
                                      gfx::kHeight);
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            if (ady > 120 && ady > adx) {  // vertical swipe -> scroll the grid
                input.swipe_rows = -dy / (kCardH + kGapY);
                if (input.swipe_rows == 0) input.swipe_rows = dy < 0 ? 1 : -1;
            } else if (adx > 120) {
                input.swipe_cols = -dx / 260;
                if (input.swipe_cols == 0) input.swipe_cols = dx < 0 ? 1 : -1;
            } else {  // a tap
                input.touch = true;
                input.touch_x = static_cast<int>(event.tfinger.x * gfx::kWidth);
                input.touch_y = static_cast<int>(event.tfinger.y * gfx::kHeight);
            }
        }
        if (event.type == SDL_JOYBUTTONDOWN) {
            switch (event.jbutton.button) {
                case kBtnA: input.a = true; break;
                case kBtnB: input.b = true; break;
                case kBtnX: input.x = true; break;
                case kBtnY: input.y = true; break;
                case kBtnUp: input.up = true; break;
                case kBtnDown: input.down = true; break;
                case kBtnLeft: input.left = true; break;
                case kBtnRight: input.right = true; break;
                case kBtnPlus: input.plus = true; break;
                case kBtnMinus: input.minus = true; break;
                case kBtnZL: input.zl = true; break;
                case kBtnZR: input.zr = true; break;
                case kBtnL: input.l = true; break;
                case kBtnR: input.r = true; break;
                case kBtnLStick: input.lstick = true; break;
                case kBtnRStick: input.stick = true; break;
            }
        }
        if (event.type == SDL_KEYDOWN) {  // desktop testing
            switch (event.key.keysym.sym) {
                case SDLK_RETURN: input.a = true; break;
                case SDLK_ESCAPE: input.plus = true; break;
                case SDLK_UP: input.up = true; break;
                case SDLK_DOWN: input.down = true; break;
                case SDLK_LEFT: input.left = true; break;
                case SDLK_RIGHT: input.right = true; break;
                case SDLK_s: input.y = true; break;
                case SDLK_f: input.x = true; break;   // favorite
                case SDLK_b: input.b = true; break;
                case SDLK_MINUS: input.minus = true; break;
                case SDLK_r: input.zr = true; break;  // refresh
                case SDLK_LEFTBRACKET: input.l = true; break;
                case SDLK_RIGHTBRACKET: input.r = true; break;
                case SDLK_z: input.zl = true; break;
                case SDLK_t: input.stick = true; break;
                case SDLK_g: input.lstick = true; break;
            }
        }
    }
    // A dead handle is not always followed by another hotplug event: a brief
    // controller shuffle (seen during heavy lag spikes) can leave the reopen
    // above with nothing to open, and input then stayed dead until the app
    // was restarted (#45). Heal every poll instead: drop a handle SDL no
    // longer considers attached, then keep retrying player 1 until a
    // controller is back.
    if (joystick && !SDL_JoystickGetAttached(joystick)) {
        SDL_JoystickClose(joystick);
        joystick = nullptr;
    }
    if (!joystick && SDL_NumJoysticks() > 0) joystick = SDL_JoystickOpen(0);
#ifdef __SWITCH__
    // Zombie-joystick recovery (ported from the Bergamo build, #67): a
    // disconnect/reconnect can leave SDL holding a handle it still reports
    // as attached but that never updates again -- the heal above cannot see
    // it. libnx's own pad state is an independent hardware reference: if the
    // console sees real button/stick activity while SDL's entire view of the
    // joystick stays bit-identical for 250 ms, the handle is dead. Reopen
    // just the SDL handle; the stream/session is untouched.
    static PadState s_native_pad;
    static bool s_native_ready = false;
    static bool s_have_sdl_signature = false;
    static u64 s_prev_native_buttons = 0;
    static HidAnalogStickState s_prev_native_left = {};
    static HidAnalogStickState s_prev_native_right = {};
    static Uint64 s_last_sdl_signature = 0;
    static Uint64 s_zombie_since = 0;
    static Uint64 s_zombie_signature = 0;

    if (!s_native_ready) {
        padInitializeDefault(&s_native_pad);
        padUpdate(&s_native_pad);
        s_prev_native_buttons = padGetButtons(&s_native_pad);
        s_prev_native_left = padGetStickPos(&s_native_pad, 0);
        s_prev_native_right = padGetStickPos(&s_native_pad, 1);
        s_native_ready = true;
    }

    padUpdate(&s_native_pad);

    if (joystick && padIsConnected(&s_native_pad)) {
        SDL_JoystickUpdate();

        // FNV-1a over every SDL button and axis: any change in what SDL
        // sees for this joystick changes the signature.
        Uint64 sdl_signature = 1469598103934665603ULL;
        auto mix_sdl = [&](Uint64 value) {
            sdl_signature ^= value;
            sdl_signature *= 1099511628211ULL;
        };
        int button_count = SDL_JoystickNumButtons(joystick);
        for (int i = 0; i < button_count; ++i)
            mix_sdl(static_cast<Uint64>(SDL_JoystickGetButton(joystick, i)));
        int axis_count = SDL_JoystickNumAxes(joystick);
        for (int i = 0; i < axis_count; ++i)
            mix_sdl(static_cast<Uint16>(SDL_JoystickGetAxis(joystick, i)));

        u64 native_buttons = padGetButtons(&s_native_pad);
        HidAnalogStickState native_left = padGetStickPos(&s_native_pad, 0);
        HidAnalogStickState native_right = padGetStickPos(&s_native_pad, 1);
        auto stick_delta = [](s32 a, s32 b) {
            s32 d = a - b;
            return d < 0 ? -d : d;
        };
        bool native_button_change = native_buttons != s_prev_native_buttons;
        bool native_stick_change =
            stick_delta(native_left.x, s_prev_native_left.x) > 6000 ||
            stick_delta(native_left.y, s_prev_native_left.y) > 6000 ||
            stick_delta(native_right.x, s_prev_native_right.x) > 6000 ||
            stick_delta(native_right.y, s_prev_native_right.y) > 6000;

        Uint64 now = SDL_GetTicks64();
        if (s_have_sdl_signature &&
            (native_button_change || native_stick_change)) {
            if (sdl_signature == s_last_sdl_signature) {
                if (!s_zombie_since) {
                    s_zombie_since = now;
                    s_zombie_signature = sdl_signature;
                }
            } else {
                s_zombie_since = 0;
            }
        }
        // SDL eventually moved, so this was ordinary scheduling latency.
        if (s_zombie_since && sdl_signature != s_zombie_signature)
            s_zombie_since = 0;

        // libnx saw real input but SDL stayed frozen for 250 ms.
        if (s_zombie_since && now - s_zombie_since >= 250) {
            std::printf("[input] SDL joystick stale -- reopening handle\n");
            std::fflush(stdout);
            input.joystick_reopened = true;  // recorded in the stream log
            SDL_JoystickClose(joystick);
            joystick = nullptr;
            SDL_JoystickUpdate();
            if (SDL_NumJoysticks() > 0) joystick = SDL_JoystickOpen(0);
            s_zombie_since = 0;
            s_have_sdl_signature = false;
        } else {
            s_last_sdl_signature = sdl_signature;
            s_have_sdl_signature = true;
        }

        s_prev_native_buttons = native_buttons;
        s_prev_native_left = native_left;
        s_prev_native_right = native_right;
    }
#endif
    // Left analog stick also drives menu navigation: emit one directional
    // step each time the stick crosses into a deflected zone (matches the
    // one-per-press behaviour of the d-pad).
    if (joystick) {
        static int last_x = 0, last_y = 0;
        constexpr int kThreshold = 16000;
        int ax = SDL_JoystickGetAxis(joystick, 0);
        int ay = SDL_JoystickGetAxis(joystick, 1);
        int dx = ax > kThreshold ? 1 : (ax < -kThreshold ? -1 : 0);
        int dy = ay > kThreshold ? 1 : (ay < -kThreshold ? -1 : 0);
        if (dx > 0 && last_x <= 0) input.right = true;
        if (dx < 0 && last_x >= 0) input.left = true;
        if (dy > 0 && last_y <= 0) input.down = true;
        if (dy < 0 && last_y >= 0) input.up = true;
        last_x = dx;
        last_y = dy;
    }
    return input;
}

// The console's mouse is young: should it ever bring the app down, the app must
// still open the next time, to be updated at least. A file says that the mouse
// was being started; found there later, the mouse is turned off in Settings.
bool pointer_safe(App& app) {
    static enum { Untried, Starting, Fine, Broken } state = Untried;
    static Uint32 since = 0;
    if (state == Fine) return true;
    if (state == Broken) return false;
    const std::string mark = data_path("pointer-starting");
    if (state == Untried) {
        // Not before the library is there: it takes nothing from getting in.
        if (app.scene == Scene::Splash || app.scene == Scene::SignIn ||
            app.scene == Scene::LoadingLibrary)
            return false;
        if (std::ifstream(mark)) {
            std::remove(mark.c_str());
            app.settings.pointer = false;
            app.settings.mouse = 0;
            save_settings(app.settings);
            std::vector<std::string> own;
            for (const auto& game : app.game_settings.items())
                if (game.value().contains("mouse")) own.push_back(game.key());
            for (const std::string& game : own)
                change_game_setting(app, game, "mouse", nullptr);
            state = Broken;
            return false;
        }
        std::ofstream(mark) << "1";
        since = SDL_GetTicks();
        state = Starting;
    } else if (SDL_GetTicks() - since > 1500) {
        std::remove(mark.c_str());
        state = Fine;
    }
    return true;
}

// The pointer's part of a frame's input. While it is out, L, R, ZL and ZR are
// its buttons, and only that; any other one puts it away.
void use_pointer(App& app, Input& input) {
    if (!kHasPointer || !app.settings.pointer || !pointer_safe(app) ||
        (app.scene == Scene::Stream && !app.menu.open)) {
        app.pointer.hide();
        return;
    }
    const Uint32 now = SDL_GetTicks();
    const Pointer::Frame frame = app.pointer.update(now);
    if (!app.pointer.shown()) return;
    if (app.pointer.wheeling(now))  // its stick is the wheel
        input.up = input.down = input.left = input.right = false;
    if (input.a || input.b || input.x || input.y || input.up || input.down ||
        input.left || input.right || input.plus || input.minus ||
        input.stick || input.lstick || input.touch) {
        app.pointer.hide();
        return;
    }
    input.l = input.r = input.zl = input.zr = false;
    if (frame.click) {
        input.touch = input.pointer = true;
        input.touch_x = app.pointer.x();
        input.touch_y = app.pointer.y();
    }
    if (frame.wheel != 0) {
        // Along what is listed: most things go down, some shelves sideways.
        const bool sideways =
            (app.scene == Scene::Library && !app.skin.classic() &&
             !app.skin.vertical()) ||
            (app.scene == Scene::Detail && app.page_view == PageView::Shot);
        (frame.wheel > 0 ? (sideways ? input.right : input.down)
                         : (sideways ? input.left : input.up)) = true;
    }
}

// The outline of what a click would reach, and the arrow over everything.
void draw_pointer(App& app) {
    if (!app.pointer.shown()) return;
    const SDL_Point at = {app.pointer.x(), app.pointer.y()};
    SDL_Rect found = {};
    for (const HintHit& hit : app.hint_hits)
        if (SDL_PointInRect(&at, &hit.rect)) found = hit.rect;
    for (const RowHit& hit : app.row_hits)
        if (SDL_PointInRect(&at, &hit.rect)) found = hit.rect;
    if (app.scene == Scene::Detail)
        for (const App::PageHit& hit : app.page_hits)
            if (SDL_PointInRect(&at, &hit.rect)) found = hit.rect;
    if (app.scene == Scene::Library && !app.skin.classic())
        if (const Skin::Hit* hit = app.skin.hit(at.x, at.y))
            found = {static_cast<int>(hit->x0 * 1.5f),
                     static_cast<int>(hit->y0 * 1.5f),
                     static_cast<int>((hit->x1 - hit->x0) * 1.5f),
                     static_cast<int>((hit->y1 - hit->y0) * 1.5f)};
    if (app.scene == Scene::Styles || app.scene == Scene::Look)
        app.skin.panel_row(at.x, at.y, &found);
    if (found.w > 0)
        app.gfx.frame({found.x - 4, found.y - 4, found.w + 8, found.h + 8},
                      gfx::kFocus, 4);

    constexpr int kUnit = 3;
    auto arrow = [&](int edge, gfx::Color color) {
        auto bar = [&](int left, int row, int width) {
            app.gfx.fill({at.x + (left - edge) * kUnit,
                          at.y + (row - edge) * kUnit,
                          (width + 2 * edge) * kUnit, (1 + 2 * edge) * kUnit},
                         color);
        };
        for (int row = 0; row < 12; ++row) bar(0, row, row + 1);
        for (int row = 10; row < 16; ++row) bar(4 + (row - 10) / 2, row, 3);
    };
    arrow(1, {13, 13, 13});
    arrow(0, {255, 255, 255});
}

// poll_input() reports one step per press; lists and shelves also want
// hold-to-scroll: while a direction is held, this presses it again and again.
void repeat_held(App& app, SDL_Joystick* joystick, Input& input) {
    static int last = 0;
    static Uint32 next = 0;
    int held = 0;  // 1 down, 2 up, 3 right, 4 left
    if (joystick && !app.pointer.shown()) {
        int x = SDL_JoystickGetAxis(joystick, 0);
        int y = SDL_JoystickGetAxis(joystick, 1);
        if (SDL_JoystickGetButton(joystick, kBtnDown) || y > 16000) held = 1;
        else if (SDL_JoystickGetButton(joystick, kBtnUp) || y < -16000) held = 2;
        else if (SDL_JoystickGetButton(joystick, kBtnRight) || x > 16000)
            held = 3;
        else if (SDL_JoystickGetButton(joystick, kBtnLeft) || x < -16000)
            held = 4;
    }
    Uint32 now = SDL_GetTicks();
    if (held != last) {  // fresh press: poll_input() already counted it
        last = held;
        next = now + 400;
        return;
    }
    if (held == 0 || static_cast<Sint32>(now - next) < 0) return;
    next = now + 90;
    (held == 1   ? input.down
     : held == 2 ? input.up
     : held == 3 ? input.right
                 : input.left) = true;
}

// What A does on the page.
void press_page_button(App& app, const Game& game) {
    if (app.detail_cursor == 1) {
        toggle_favorite(app, game.title_id);
        apply_filter(app);
    } else if (app.detail_cursor == 2) {
        // Cycle the preferred source: Ask -> xCloud -> Xbox.
        app.settings.source = (app.settings.source + 1) % 3;
        save_settings(app.settings);
    } else if (game.playable()) {
        app.launch_game = game;
        push_history(app, app.launch_game.title_id);
        // It went to the front of two of the tabs: the cursor goes with it.
        apply_filter(app);
        auto row = std::find(app.visible.begin(), app.visible.end(),
                             app.detail_index);
        if (row != app.visible.end())
            app.cursor = static_cast<int>(row - app.visible.begin());
        if (!app.consoles.empty() && app.settings.source == 0) {
            app.pick_cursor = 0;
            app.pick_pending = false;
            app.scene = Scene::SourcePicker;
        } else {
            launch_stream(app, app.settings.source == 2);
        }
    }
}

void update_servers(App& app, Input input, SDL_Joystick* joystick) {
    repeat_held(app, joystick, input);
    const bool had = !app.servers.empty();
    app.servers_state = app.cloud->servers(app.servers);
    const int count = 1 + static_cast<int>(app.servers.size());
    if (!had && !app.settings.server.empty())  // on the one in use
        for (int i = 1; i < count; ++i)
            if (app.servers[i - 1].server.name == app.settings.server)
                app.servers_cursor = i;
    int& at = app.servers_cursor;
    int step;
    if (tap_row(app, input, at, step)) input.a = true;
    at += input.down - input.up + input.swipe_rows * 4;
    at = std::clamp(at, 0, count - 1);
    if (input.x) app.cloud->ask_servers();
    if (input.a)
        use_server(app, at == 0 ? std::string()
                                   : app.servers[at - 1].server.name);
    if (input.a || input.b) {
        app.cloud->rest();
        app.scene = Scene::Settings;
    }
}

// The same for the captures, all of them or the one being seen.
void update_captures(App& app, const Input& input) {
    int& at = app.capture_cursor;
    const int count = static_cast<int>(app.captures.size());
    const bool one = app.page_view == PageView::Capture;
    const int was = at;
    if (input.b || count == 0) {
        app.capture_armed = false;
        app.page_view = one && count > 0 ? PageView::Captures : PageView::Page;
        return;
    }
    if (input.x) {
        if (!app.capture_armed) {
            app.capture_armed = true;
            return;
        }
        app.capture_armed = false;
        if (remove_capture(app.captures[at]))
            app.captures.erase(app.captures.begin() + at);
        at = std::clamp(at, 0, std::max(0, count - 2));
        if (app.captures.empty()) app.page_view = PageView::Page;
        return;
    }
    if (one) {
        const int step = (input.right || input.r || input.swipe_cols > 0) -
                         (input.left || input.l || input.swipe_cols < 0);
        at = (at + step + count) % count;
        if (input.a || input.touch) app.page_view = PageView::Captures;
    } else {
        at = std::clamp(at + input.right - input.left +
                            (input.down - input.up + input.swipe_rows +
                             (input.r - input.l) * kCaptureRows) *
                                kCaptureColumns,
                        0, count - 1);
        bool open = input.a;
        const SDL_Point finger = {input.touch_x, input.touch_y};
        if (input.touch)
            for (const App::PageHit& hit : app.page_hits)
                if (SDL_PointInRect(&finger, &hit.rect)) {
                    at = std::min(hit.index, count - 1);
                    open = true;
                }
        if (open) app.page_view = PageView::Capture;
    }
    if (at != was || (app.page_view == PageView::Capture) != one)
        app.capture_armed = false;
}

// One frame of input for the page and what opens over it.
void update_detail(App& app, Input input, SDL_Joystick* joystick) {
    repeat_held(app, joystick, input);
    const Game* game = page_game(app);
    if (!game) {
        app.scene = Scene::Library;
        return;
    }
    const StorePage* page = store_page(app, *game);
    const int shots = page ? static_cast<int>(page->screenshots.size()) : 0;
    // After the page itself: the console has few TLS sessions.
    if (game->playable() && !app.store_pages->busy())
        app.queue_state = app.cloud->queue(
            game->title_id, game->needs_ad_offering(), app.queue_seconds);

    app.achievements = app.store_pages->achievements(
        game->product_id, kUiLanguageLocales[ui_language()]);
    if (app.page_view == PageView::Shot) {
        const int step = (input.right || input.r || input.swipe_cols > 0) -
                         (input.left || input.l || input.swipe_cols < 0);
        if (shots > 0) app.shot_cursor = (app.shot_cursor + step + shots) % shots;
        if (input.b || input.a || input.touch) app.page_view = PageView::Page;
        return;
    }
    if (app.page_view == PageView::Achievements) {
        const int count = app.achievements
                              ? static_cast<int>(app.achievements->all.size())
                              : 0;
        if (app.page_code) {
            if (input.a || input.b || input.x || input.touch || count == 0)
                app.page_code = false;
            return;
        }
        int& at = app.achievement_cursor;
        const int was = at;
        if (input.touch)
            for (const App::PageHit& hit : app.page_hits) {
                const SDL_Point finger = {input.touch_x, input.touch_y};
                if (!SDL_PointInRect(&finger, &hit.rect)) continue;
                at = hit.index;
                // With a finger, the first tap only goes to it.
                if (at == was || input.pointer) input.a = true;
            }
        at = std::clamp(at + input.down - input.up + input.swipe_rows * 4 +
                            (input.r - input.l) * (kAchievementsShown - 1),
                        0, std::max(0, count - 1));
        if (input.b || count == 0) app.page_view = PageView::Page;
        else if ((input.a || input.x) && page &&
                 !guide_url(page->xbox_title_id, "").empty())
            app.page_code = true;
        return;
    }
    if (app.page_view == PageView::Captures ||
        app.page_view == PageView::Capture)
        return update_captures(app, input);
    if (app.page_view == PageView::Text) {
        app.page_scroll += input.down - input.up + input.swipe_rows * 8 +
                           (input.r - input.l) * (kTextLines - 2);
        app.page_scroll = std::clamp(app.page_scroll, 0, page_text_bottom(app));
        if (input.b || input.y || input.a) app.page_view = PageView::Page;
        return;
    }

    if (input.touch) {
        for (const App::PageHit& hit : app.page_hits) {
            const SDL_Point at = {input.touch_x, input.touch_y};
            if (!SDL_PointInRect(&at, &hit.rect)) continue;
            app.page_on_shots = hit.shot;
            (hit.shot ? app.shot_cursor : app.detail_cursor) = hit.index;
            input.a = true;
            break;
        }
    }
    if (input.b) {
        app.scene = Scene::Library;
        return;
    }
    if (input.lstick && app.page_random) return open_random_page(app);
    if (input.y && page && !app.page_text.empty()) {
        app.page_scroll = 0;
        app.page_view = PageView::Text;
        return;
    }
    if (input.r && app.achievements && !app.achievements->all.empty()) {
        app.achievement_cursor = 0;
        app.page_code = false;
        app.page_view = PageView::Achievements;
        return;
    }
    if (input.l && !app.captures.empty()) {
        app.capture_cursor = 0;
        app.capture_armed = false;
        app.page_view = PageView::Captures;
        return;
    }
    if (input.minus) return open_settings(app, Scene::Detail, game->title_id);
    if (input.x) {  // as in the library
        toggle_favorite(app, game->title_id);
        apply_filter(app);
        return;
    }
    if (input.down && shots > 0) app.page_on_shots = true;
    if (input.up) app.page_on_shots = false;
    if (app.page_on_shots && shots == 0) app.page_on_shots = false;
    int& cursor = app.page_on_shots ? app.shot_cursor : app.detail_cursor;
    const int last = app.page_on_shots ? shots - 1 : (app.consoles.empty() ? 1 : 2);
    cursor = std::clamp(cursor + input.right - input.left, 0, last);
    if (!input.a) return;
    if (app.page_on_shots) app.page_view = PageView::Shot;
    else press_page_button(app, *game);
}

#ifdef GNX_NATIVE_STREAM
// ---- over a game ---------------------------------------------------------------

bool battery_charging() {
#ifdef __SWITCH__
    static Uint32 next = 0;
    static bool charging = false;
    if (static_cast<Sint32>(SDL_GetTicks() - next) >= 0) {
        next = SDL_GetTicks() + 5000;
        PsmChargerType type = PsmChargerType_Unconnected;
        charging = battery_percent() >= 0 &&  // which opens the service
                   R_SUCCEEDED(psmGetChargerType(&type)) &&
                   type != PsmChargerType_Unconnected;
    }
    return charging;
#else
    return false;
#endif
}

// Something the player did, said for a moment over the game.
void tell(App& app, const std::string& text, layer::Icon icon,
          Uint32 time = 2500) {
    app.menu.note = text;
    app.menu.note_icon = icon;
    app.menu.note_until = SDL_GetTicks() + time;
    app.menu.changed = true;
}

// What the settings of the game say, to the stream that is on.
void apply_play_settings(App& app) {
    const Settings& set = app.play_settings;
    app.engine->change_audio_gain(set.volume);
    app.engine->change_sharpness(set.sharpness);
    app.engine->set_upscale(kUpscaleLines[set.upscale], set.upscale_style == 1);
    app.engine->set_look(set.look);
    app.menu.changed = true;
}

// Keeps a setting changed from the menu where it came from: in the game's own,
// if it has it, or in the general ones.
void keep_play_setting(App& app, const std::string& key) {
    auto own = app.game_settings.find(app.launch_game.title_id);
    if (own != app.game_settings.end() && own->contains(key)) {
        change_game_setting(app, app.launch_game.title_id, key,
                            &app.play_settings);
    } else {
        change_general_setting(app, key, app.play_settings, is_handheld());
    }
}

// The memory there is for the last half minute: an app opened from the album
// has much less.
size_t clip_room() {
    std::uint64_t total = 0;
#ifdef __SWITCH__
    if (R_FAILED(svcGetInfo(&total, InfoType_TotalMemorySize,
                            CUR_PROCESS_HANDLE, 0)))
        total = 0;
#endif
    return (total > (std::uint64_t{2} << 30) ? 160 : 40) * size_t{1024 * 1024};
}

void set_clips(App& app, bool on) {
    app.play_settings.clips = on;
    keep_play_setting(app, "clips");
    if (on) app.engine->keep_clips(30, clip_room());
    else app.engine->drop_clips();
}

void take_screenshot(App& app) {
    auto frame = app.engine->grab_frame();
    if (!frame) return tell(app, tr("There is no picture yet"),
                            layer::Icon::Camera);
    app.capturer->save_picture(app.launch_game.title_id, std::move(frame));
}

void save_clip(App& app) {
    if (!app.engine->keeps_clips()) {
        set_clips(app, true);
        return tell(app, tr("From now on the last 30 seconds are kept: ask again "
                            "to save them"),
                    layer::Icon::Film, 5000);
    }
    if (app.capturer->busy())
        return tell(app, tr("Still saving the last one"), layer::Icon::Film);
    Clip clip = app.engine->take_clip();
    if (clip.video.empty())
        return tell(app, tr("There is nothing to save yet"), layer::Icon::Film);
    app.capturer->save_clip(app.launch_game.title_id, std::move(clip),
                            app.engine->grab_frame());
    tell(app, tr("Saving the last seconds..."), layer::Icon::Film, 8000);
}

void toggle_panel(App& app) {
    app.play_settings.panel = !app.play_settings.panel;
    keep_play_setting(app, "panel");
    app.menu.changed = true;
}

void change_volume(App& app, int step, bool round) {
    float& volume = app.play_settings.volume;
    volume = round && volume >= 4.0f
                 ? 0.5f
                 : std::clamp(volume + step * 0.5f, 0.5f, 4.0f);
    keep_play_setting(app, "volume");
    app.engine->change_audio_gain(volume);
}

std::string volume_text(const Settings& set) {
    return std::to_string(static_cast<int>(set.volume * 100 + 0.5f)) + "%";
}

std::string pinned_id(const App& app) {
    auto found = app.pinned.find(app.launch_game.title_id);
    return found != app.pinned.end() && found->is_string()
               ? found->get<std::string>()
               : "";
}

void pin_achievement(App& app, const std::string& id) {
    if (id.empty()) app.pinned.erase(app.launch_game.title_id);
    else app.pinned[app.launch_game.title_id] = id;
    std::ofstream(user_path("pinned.json"), std::ios::trunc) << app.pinned.dump();
}

// One of them as it is shown. Its picture is only asked for if it is wanted.
AchievementView achievement_view(App& app, const Achievement& one, bool picture) {
    const bool hidden = one.secret && !one.unlocked;
    AchievementView view;
    view.name = hidden ? std::string(tr("Secret achievement")) : one.name;
    view.about = hidden ? std::string(tr("Keep playing to find out"))
                        : one.description;
    view.percent = one.percent;
    view.score = one.score;
    view.unlocked = one.unlocked;
    if (picture && !one.icon.empty())
        view.picture = app.companion->picture(
            "ach." + std::to_string(std::hash<std::string>{}(one.icon)),
            one.icon, 128);
    return view;
}

// Those still to get, the nearest first.
std::vector<const Achievement*> left_to_get(const AchievementList& list) {
    std::vector<const Achievement*> left;
    for (const Achievement& one : list.all)
        if (!one.unlocked) left.push_back(&one);
    std::stable_sort(left.begin(), left.end(),
                     [](const Achievement* a, const Achievement* b) {
                         return a->percent > b->percent;
                     });
    return left;
}

// ---- the menu's rows

enum class PlayRow {
    Resume, Panel, Screenshot, SaveClip, KeepClips, XboxButton, Leave,
    Volume, Upscale, UpscaleStyle, Sharpness, Brightness, Contrast, Saturation,
    Vision,
    Profile, Gyro, Mapping, Vibration, SwapSticks, Mouse, MouseSpeed,
    Clock, Battery, Time, Link, Data, Pinned, WonNotice, Strength, Corner, Stats,
    Achievement
};
enum PlayTab {
    kTabGame, kTabPicture, kTabControls, kTabWidgets, kTabWon, kTabLink, kPlayTabs
};

struct PlayEntry {
    PlayRow id;
    MenuRowView view;
    std::string achievement;  // its id, for those
};

// The game takes a mouse as such, and the player wants it that way.
bool real_mouse(const App& app) {
    const std::vector<std::string>& tags = app.launch_game.tags;
    return app.play_settings.mouse == 2 && !app.launching_home &&
           std::find(tags.begin(), tags.end(), "p:mkb") != tags.end();
}

std::vector<PlayEntry> play_entries(App& app, int tab) {
    using layer::Icon;
    const Settings& set = app.play_settings;
    std::vector<PlayEntry> rows;
    auto add = [&rows](PlayRow id, Icon icon, const std::string& label,
                       const std::string& value, const std::string& help) {
        PlayEntry entry;
        entry.id = id;
        entry.view.icon = icon;
        entry.view.label = label;
        entry.view.value = value;
        entry.view.help = help;
        rows.push_back(std::move(entry));
    };
    auto on_off = [](bool on) { return std::string(tr(on ? "On" : "Off")); };
    auto steps = [](int value) {
        return (value > 0 ? "+" : "") + std::to_string(value);
    };
    switch (tab) {
        case kTabGame:
            add(PlayRow::Resume, Icon::Back, tr("Back to the game"), "",
                tr("Closes this menu."));
            add(PlayRow::Panel, Icon::Panel, tr("Panel"), on_off(set.panel),
                tr("The game gets smaller, with achievements, clock and battery "
                   "around it."));
            add(PlayRow::Screenshot, Icon::Camera, tr("Take a screenshot"), "",
                tr("Saved clean, without menus. It is then on the game's page."));
            add(PlayRow::SaveClip, Icon::Film, tr("Save the last 30 seconds"), "",
                set.clips ? tr("A video with sound, as it came from Xbox, on the "
                               "card.")
                          : tr("It begins to keep them the first time you ask."));
            add(PlayRow::KeepClips, Icon::Timer, tr("Keep the last 30 seconds"),
                on_off(set.clips),
                tr("They are kept in memory only, until you ask to save them."));
            add(PlayRow::XboxButton, Icon::Guide, tr("Press the Xbox button"), "",
                tr("The guide of the Xbox opens over the game."));
            add(PlayRow::Leave, Icon::Exit, tr("Leave the game"), "",
                tr("Back to the library. Holding − and + does it too."));
            break;
        case kTabPicture:
            add(PlayRow::Volume, Icon::Volume, tr("Volume"), volume_text(set),
                tr("Of the game, on top of the console's own."));
            if (kCanUpscale) {
                add(PlayRow::Upscale, Icon::Picture, tr("Upscaling"),
                    tr(kUpscaleLabels[set.upscale]),
                    tr("Redraws the video with more lines (FSR 1) for a 1440p or "
                       "4K TV."));
                if (set.upscale != 0)
                    add(PlayRow::UpscaleStyle, Icon::Picture,
                        tr("Upscaling style"),
                        tr(kUpscaleStyleLabels[set.upscale_style]),
                        tr("Textured keeps the grain of things, and the noise of "
                           "the video."));
            }
            add(PlayRow::Sharpness, Icon::Picture, tr("Sharpness"),
                tr(kSharpnessLabels[set.sharpness]),
                tr("Low is subtle; High can ring on edges."));
            add(PlayRow::Brightness, Icon::Sliders, tr("Brightness"),
                steps(set.look.brightness), tr("Only for this game."));
            add(PlayRow::Contrast, Icon::Sliders, tr("Contrast"),
                steps(set.look.contrast), tr("Only for this game."));
            add(PlayRow::Saturation, Icon::Sliders, tr("Saturation"),
                steps(set.look.saturation), tr("Only for this game."));
            add(PlayRow::Vision, Icon::Person, tr("Colour blindness"),
                tr(kVisionLabels[set.look.vision]),
                tr("Protanopia: red; deuteranopia: green; tritanopia: blue. Only "
                   "for this game."));
            break;
        case kTabControls:
            add(PlayRow::Profile, Icon::Gamepad, tr("Controls profile"),
                profile_name(app, set),
                tr("Buttons, sticks and motion in one go, only for this game. "
                   "Your own ones are made in Settings."));
            add(PlayRow::Gyro, Icon::Gamepad, tr("Aim by moving"),
                tr(kGyroLabels[set.gyro]),
                tr("Turning the controller, or the console, moves the right "
                   "stick."));
            if (kHasPointer) {
                add(PlayRow::Mouse, Icon::Mouse, tr("Mouse in games"),
                    tr(kMouseLabels[set.mouse]),
                    set.mouse == 2 && !real_mouse(app)
                        ? tr("This game is not marked as playable with a mouse: "
                             "it moves the right stick.")
                        : tr("Slide a Joy-Con 2 on its edge over the table to "
                             "look around."));
                if (set.mouse != 0)
                    add(PlayRow::MouseSpeed, Icon::Mouse, tr("Mouse sensitivity"),
                        tr(kGyroSpeedLabels[set.mouse_speed]),
                        tr("How far the view goes for what the mouse moves."));
            }
            add(PlayRow::Mapping, Icon::Gamepad, tr("Button layout"),
                set.mapping == 0 ? "A = B" : "A = A",
                tr("By position, or by the letters on the buttons."));
            add(PlayRow::SwapSticks, Icon::Gamepad, tr("Swap the sticks"),
                on_off(set.swap_sticks),
                tr("Each stick does what the other one would."));
            add(PlayRow::Vibration, Icon::Gamepad, tr("Vibration"),
                tr(kVibrationLabels[set.vibration]),
                tr("Rumble intensity for the game's vibration effects."));
            break;
        case kTabWidgets:
            add(PlayRow::Clock, Icon::Clock, tr("Clock"), on_off(set.show_clock),
                tr("Over the game, small, in a corner."));
            add(PlayRow::Battery, Icon::Battery, tr("Battery"),
                on_off(set.show_battery), tr("Over the game, small, in a corner."));
            add(PlayRow::Time, Icon::Timer, tr("Time played"),
                on_off(set.show_time), tr("Since the game began today."));
            add(PlayRow::Link, Icon::Signal, tr("Connection"),
                on_off(set.show_link), tr("How well the video is arriving."));
            add(PlayRow::Data, Icon::Data, tr("Data used"), on_off(set.show_data),
                tr("What the game has brought from the network this time."));
            add(PlayRow::Pinned, Icon::Pin, tr("Pinned achievement"),
                on_off(set.show_pinned),
                tr("The one you choose in Achievements, with how far it is."));
            add(PlayRow::WonNotice, Icon::Trophy, tr("Achievement notices"),
                on_off(set.won_notice),
                tr("Xbox is asked once a minute: it can come a little late."));
            add(PlayRow::Strength, Icon::Widgets, tr("Widgets' look"),
                tr(kStrengthLabels[set.widget_strength]),
                tr("How much they let the game be seen."));
            add(PlayRow::Corner, Icon::Widgets, tr("Corner"),
                tr(kCornerLabels[set.widget_corner]), tr("Where they are."));
            add(PlayRow::Stats, Icon::Sliders, tr("Debug HUD"),
                on_off(app.settings.debug_hud != 0),
                tr("Resolution, frames, bitrate and loss. Also with ZL + ZR + −."));
            break;
        case kTabWon: {
            const auto list = app.companion->achievements();
            if (!list) break;
            const std::string pinned = pinned_id(app);
            for (const Achievement* one : left_to_get(*list)) {
                const AchievementView view = achievement_view(app, *one, false);
                add(PlayRow::Achievement, Icon::Trophy, view.name, "",
                    view.about);
                MenuRowView& row = rows.back().view;
                rows.back().achievement = one->id;
                if (one->percent > 0) row.percent = one->percent;
                row.marked = !one->id.empty() && one->id == pinned;
            }
            std::stable_partition(rows.begin(), rows.end(),
                                  [](const PlayEntry& one) {
                                      return one.view.marked;
                                  });
            break;
        }
    }
    return rows;
}

// Does what a row does. True: leave the game.
bool use_row(App& app, const PlayEntry& row, int step, bool with_a) {
    StreamMenu& menu = app.menu;
    Settings& set = app.play_settings;
    auto turn = [step](int& value, int count) {
        value = (value + step + count) % count;
    };
    auto flip = [&](bool& value, const char* key) {
        value = !value;
        keep_play_setting(app, key);
    };
    // The picture's colours are each game's: what is dark in one is not in
    // another.
    auto own = [&](const char* key) {
        change_game_setting(app, app.launch_game.title_id, key, &set);
        app.engine->set_look(set.look);
    };
    auto shade = [&](int& value, const char* key) {
        value = with_a && value >= 2 ? -2 : std::clamp(value + step, -2, 2);
        own(key);
    };
    auto close = [&menu] {
        menu.open = false;
        menu.swallow = true;
    };
    menu.changed = true;
    if (row.view.value.empty() && !with_a) return false;
    switch (row.id) {
        case PlayRow::Resume: close(); break;
        case PlayRow::Panel: toggle_panel(app); break;
        case PlayRow::Screenshot: close(); take_screenshot(app); break;
        case PlayRow::SaveClip: close(); save_clip(app); break;
        case PlayRow::KeepClips: set_clips(app, !set.clips); break;
        case PlayRow::XboxButton:
            menu.nexus_until = SDL_GetTicks() + 200;
            close();
            break;
        case PlayRow::Leave: return true;
        case PlayRow::Volume: change_volume(app, step, with_a); break;
        case PlayRow::Upscale:
            turn(set.upscale, kUpscaleLevels);
            keep_play_setting(app, "upscale");
            apply_play_settings(app);
            break;
        case PlayRow::UpscaleStyle:
            turn(set.upscale_style, 2);
            keep_play_setting(app, "upscale_style");
            apply_play_settings(app);
            break;
        case PlayRow::Sharpness:
            turn(set.sharpness, 4);
            keep_play_setting(app, "sharpness");
            apply_play_settings(app);
            break;
        case PlayRow::Brightness: shade(set.look.brightness, "brightness"); break;
        case PlayRow::Contrast: shade(set.look.contrast, "contrast"); break;
        case PlayRow::Saturation: shade(set.look.saturation, "saturation"); break;
        case PlayRow::Vision:
            turn(set.look.vision, kVisions);
            own("vision");
            break;
        case PlayRow::Profile: {
            const auto all = control_profiles(app);
            const ControlProfile& next = next_profile(all, set, step);
            change_settings(app, app.launch_game.title_id, next.set, false);
            set = settings_from(next.set, set);
            break;
        }
        case PlayRow::Gyro:
            turn(set.gyro, kGyroModes);
            keep_play_setting(app, "gyro");
            break;
        case PlayRow::Mouse:
            turn(set.mouse, kMouseModes);
            keep_play_setting(app, "mouse");
            break;
        case PlayRow::MouseSpeed:
            turn(set.mouse_speed, kGyroSpeeds);
            keep_play_setting(app, "mouse_speed");
            break;
        case PlayRow::Mapping:
            turn(set.mapping, 2);
            keep_play_setting(app, "mapping");
            break;
        case PlayRow::SwapSticks: flip(set.swap_sticks, "swap_sticks"); break;
        case PlayRow::Vibration:
            turn(set.vibration, kVibrationLevels);
            keep_play_setting(app, "vibration");
            break;
        case PlayRow::Clock: flip(set.show_clock, "show_clock"); break;
        case PlayRow::Battery: flip(set.show_battery, "show_battery"); break;
        case PlayRow::Time: flip(set.show_time, "show_time"); break;
        case PlayRow::Link: flip(set.show_link, "show_link"); break;
        case PlayRow::Data: flip(set.show_data, "show_data"); break;
        case PlayRow::Pinned: flip(set.show_pinned, "show_pinned"); break;
        case PlayRow::WonNotice: flip(set.won_notice, "won_notice"); break;
        case PlayRow::Strength:
            turn(set.widget_strength, kStrengths);
            keep_play_setting(app, "widget_strength");
            break;
        case PlayRow::Corner:
            turn(set.widget_corner, kCorners);
            keep_play_setting(app, "widget_corner");
            break;
        case PlayRow::Stats:
            app.settings.debug_hud = app.settings.debug_hud ? 0 : 1;
            save_settings(app.settings);
            break;
        case PlayRow::Achievement:
            if (row.achievement.empty()) break;  // it cannot be told apart
            pin_achievement(app, row.view.marked ? "" : row.achievement);
            menu.row = 0;  // the pinned one is the first
            break;
    }
    return false;
}

void open_menu(App& app, int tab, int row) {
    StreamMenu& menu = app.menu;
    menu.open = true;
    menu.tab = tab;
    menu.row = row;
    menu.swallow = menu.changed = true;
    menu.note_until = SDL_GetTicks();
    menu.hits.clear();
    menu.code = {};
    if (app.settings.tips) {  // found: it needs no more telling
        app.settings.tips = false;
        save_settings(app.settings);
    }
}

// The player's finger is not the game's any more.
void lift_finger(App& app) {
    if (!app.finger_in_game) return;
    app.touches.push_back({xcloud::TouchEvent::Up, 0, 0});
    app.finger_in_game = false;
}

// One frame of input for the menu. True: leave the game.
bool update_menu(App& app, Input input) {
    StreamMenu& menu = app.menu;
    auto go_to = [&menu](int tab) {
        menu.tab = (tab + kPlayTabs) % kPlayTabs;
        menu.row = 0;
        menu.changed = true;
    };
    if (menu.code.code) {
        if (input.a || input.b || input.x || input.touch) {
            menu.code = {};
            menu.changed = menu.swallow = true;
        }
        return false;
    }
    int step = (input.right || input.a ? 1 : 0) - (input.left ? 1 : 0);
    bool with_a = input.a;
    if (input.l || input.r || input.swipe_cols)
        go_to(menu.tab + (input.r || input.swipe_cols > 0 ? 1 : -1));
    const std::vector<PlayEntry> rows = play_entries(app, menu.tab);
    const int count = static_cast<int>(rows.size());
    const int was = menu.row;
    if (count > 0)
        menu.row = (menu.row + (input.down ? 1 : 0) - (input.up ? 1 : 0) + count) %
                   count;
    if (input.swipe_rows && count > 0)
        menu.row = std::clamp(menu.row + input.swipe_rows * 4, 0, count - 1);
    if (input.touch) {
        const SDL_Point at = {input.touch_x, input.touch_y};
        for (auto hit = menu.hits.rbegin(); hit != menu.hits.rend(); ++hit) {
            if (!SDL_PointInRect(&at, &hit->rect)) continue;
            if (hit->what == OverlayHit::Tab) {
                go_to(hit->index);
                return false;
            }
            if (hit->what != OverlayHit::Row || hit->index >= count) break;
            // With a finger, the first tap only goes to it.
            if (menu.row == hit->index || input.pointer) {
                step = hit->step ? hit->step : 1;
                with_a = step > 0;
            }
            menu.row = hit->index;
            break;
        }
    }
    if (menu.row != was) menu.changed = true;
    if (input.b) {
        menu.open = false;
        menu.swallow = menu.changed = true;
        return false;
    }
    if (input.x && menu.tab == kTabWon && count > 0) {
        const PlayEntry& one = rows[std::clamp(menu.row, 0, count - 1)];
        // As big as it can be with whole pixels for each of its squares.
        menu.code = {qr_picture(guide_url(menu.xbox_id, one.achievement), 444),
                     tr("Its guide in TrueAchievements"), one.view.label,
                     tr("Scan it with your phone's camera")};
        menu.changed = true;
        return false;
    }
    if (step == 0 || count == 0) return false;
    return use_row(app, rows[std::clamp(menu.row, 0, count - 1)], step, with_a);
}

// ---- the wheel of shortcuts

enum class Shortcut { Panel, Screenshot, Clip, Louder, Menu, Quieter, Xbox, Leave };
constexpr int kShortcuts = 8;  // clockwise from the top

void use_shortcut(App& app, Shortcut what) {
    switch (what) {
        case Shortcut::Panel: toggle_panel(app); break;
        case Shortcut::Screenshot: take_screenshot(app); break;
        case Shortcut::Clip: save_clip(app); break;
        case Shortcut::Louder:
        case Shortcut::Quieter:
            change_volume(app, what == Shortcut::Louder ? 1 : -1, false);
            tell(app, std::string(tr("Volume")) + "  " +
                          volume_text(app.play_settings),
                 layer::Icon::Volume);
            break;
        case Shortcut::Menu: open_menu(app, kTabGame, 0); break;
        case Shortcut::Xbox: app.menu.nexus_until = SDL_GetTicks() + 200; break;
        case Shortcut::Leave: {  // A says that it is meant
            const std::vector<PlayEntry> rows = play_entries(app, kTabGame);
            open_menu(app, kTabGame, static_cast<int>(rows.size()) - 1);
            break;
        }
    }
}

// `held`: what opens it is being pressed.
void update_wheel(App& app, const PadView& pad, bool held) {
    StreamMenu& menu = app.menu;
    const Uint32 now = SDL_GetTicks();
    if (held) {
        if (!menu.wheel) {
            menu.wheel = menu.changed = true;
            menu.choice = -1;
            menu.note_until = now;
            lift_finger(app);
            if (app.settings.tips) {
                app.settings.tips = false;
                save_settings(app.settings);
            }
        }
        const int choice = wheel_choice(pad.axes[2], pad.axes[3], kShortcuts);
        // The stick goes back on its own while the buttons are let go of.
        if (choice >= 0) menu.choice_at = now;
        if (choice >= 0 || now - menu.choice_at > 250) {
            if (menu.choice != choice) menu.changed = true;
            menu.choice = choice;
        }
        return;
    }
    if (!menu.wheel) return;
    menu.wheel = false;
    menu.swallow = menu.changed = true;
    if (menu.choice >= 0) use_shortcut(app, static_cast<Shortcut>(menu.choice));
}

// ---- what is seen

std::string session_text(std::int64_t seconds) {
    const std::string text = played_text(seconds);
    return text.empty() ? "0 min" : text;
}

// "1.2 GB"
std::string data_text(double bytes) {
    char text[24];
    if (bytes < 1e9) std::snprintf(text, sizeof(text), "%.0f MB", bytes / 1e6);
    else std::snprintf(text, sizeof(text), "%.1f GB", bytes / 1e9);
    return text;
}

// The connection's tab.
LinkView link_view(App& app) {
    const stream::Engine::Figures now = app.engine->figures();
    auto with = [](const char* format, double value) {
        char text[32];
        std::snprintf(text, sizeof(text), format, value);
        return std::string(text);
    };
    LinkView view;
    const std::string server = app.engine->server();
    view.figures = {
        {tr("Server"), app.launching_home ? console_label(app)
                                          : server_name(server)},
        {tr("Ping"), now.ping_ms > 0 ? std::to_string(now.ping_ms) + " ms" : "–",
         now.ping_ms > 0 ? ping_level(now.ping_ms) : 3},
        {tr("Speed"), with("%.1f Mbps", now.mbps)},
        {tr("Lost packets"), with("%.1f %%", now.loss),
         now.loss < 1 ? 3 : now.loss < 3 ? 2 : now.loss < 8 ? 1 : 0},
        {tr("Picture"), std::to_string(app.engine->video_height()) +
                            with("p  ·  %.0f fps", app.engine->fps())},
        {tr("Lost frames"), std::to_string(now.lost_frames)},
        {tr("Decoding"), with("%.1f ms", now.decode_ms)},
        {tr("Data used"),
         data_text(static_cast<double>(now.bytes)) +
             (now.seconds >= 60
                  ? " · " + data_text(now.bytes * 3600.0 / now.seconds) + "/h"
                  : std::string())}};
    view.pings = app.menu.pings;
    view.about = tr("Ping: what a button takes to get to the server and back. The "
                    "picture adds its own on top.");
    return view;
}

PlayView play_view(App& app) {
    using layer::Icon;
    const StreamMenu& menu = app.menu;
    const Settings& set = app.play_settings;
    const Game& game = app.launch_game;
    const bool is_game = !game.product_id.empty();
    const Uint32 now = SDL_GetTicks();
    PlayView view;
    view.title = shown_name(game);
    view.source = app.launching_home
                      ? console_label(app)
                      : std::string("xCloud  ·  ") +
                            tr(kQualityLabels[set.quality]);
    view.clock = clock_text();
    const std::int64_t session = (SDL_GetTicks64() - menu.since) / 1000;
    view.session = session_text(session);
    if (is_game) view.total = session_text(menu.played_before + session);
    view.battery = battery_percent();
    view.charging = battery_charging();
    view.link = app.engine->link_level();
    const stream::Engine::Figures figures = app.engine->figures();
    view.ping = figures.ping_ms;
    view.data = data_text(static_cast<double>(figures.bytes));

    view.show_clock = set.show_clock;
    view.show_battery = set.show_battery;
    view.show_time = set.show_time;
    view.show_link = set.show_link;
    view.show_data = set.show_data;
    view.show_pinned = set.show_pinned;
    view.corner = set.widget_corner;
    view.strength = set.widget_strength;
    view.panel = menu.panel >= 1;

    if (is_game && (menu.open || view.panel)) {
        const std::string& url = game.box_art_url;
        const size_t query = url.rfind("?h=300");
        const std::string key = picture_key(app, game);
        view.cover = query == std::string::npos
                         ? app.companion->picture(key, url, 400)
                         : app.companion->picture(key + ".big",
                                                  url.substr(0, query) + "?h=720",
                                                  400);
        if (view.panel && !game.hero_url.empty())
            view.backdrop = app.companion->picture(
                key + ".hero", game.hero_url + "?w=1280", 480,
                PlayCompanion::Kind::Blurred);
    }
    const auto list = app.companion->achievements();
    if (list) {
        const std::string pinned = pinned_id(app);
        const bool pictures = view.panel || set.show_pinned;
        for (const Achievement& one : list->all)
            if (!pinned.empty() && one.id == pinned && !one.unlocked) {
                view.pinned = achievement_view(app, one, pictures);
                view.has_pinned = true;
            }
        if (view.panel) {
            view.has_achievements = true;
            view.unlocked = list->unlocked;
            view.achievements = static_cast<int>(list->all.size());
            view.score = list->score;
            view.max_score = list->max_score;
            for (const Achievement* one : left_to_get(*list))
                if (view.next.size() < 5 &&
                    (pinned.empty() || one->id != pinned))
                    view.next.push_back(achievement_view(app, *one, true));
        }
    }
    if (view.panel)
        view.panel_hint = tr("Hold ZL + ZR + ▶ for the shortcuts, where the panel "
                             "is taken away");

    if (menu.open) {
        view.menu = true;
        view.tabs = {{Icon::Gamepad, tr("Game")},
                     {Icon::Picture, tr("Picture and sound")},
                     {Icon::Sliders, tr("Controls")},
                     {Icon::Widgets, tr("Widgets")},
                     {Icon::Trophy, tr("Achievements")},
                     {Icon::Signal, tr("Connection")}};
        view.tab = menu.tab;
        view.link_tab = menu.tab == kTabLink;
        if (view.link_tab) view.link_view = link_view(app);
        view.code = menu.code;
        for (PlayEntry& entry : play_entries(app, menu.tab))
            view.rows.push_back(std::move(entry.view));
        const int count = static_cast<int>(view.rows.size());
        view.row = std::clamp(menu.row, 0, std::max(0, count - 1));
        if (menu.tab == kTabWon && list) {
            // Their pictures, only of those on screen.
            const auto left = left_to_get(*list);
            const int first = first_menu_row(view.row, count);
            const auto entries = play_entries(app, menu.tab);
            for (int i = first; i < std::min(count, first + kMenuRowsShown); ++i) {
                for (const Achievement* one : left)
                    if (one->id == entries[i].achievement)
                        view.rows[i].picture =
                            achievement_view(app, *one, true).picture;
            }
        }
        if (menu.tab == kTabWon && count > 0) {
            view.keys = {{"A", tr(view.rows[view.row].marked ? "Unpin" : "Pin")}};
            if (!guide_url(menu.xbox_id, "").empty())
                view.keys.push_back({"X", tr("Guide")});
            view.keys.push_back({"B", tr("Back")});
        }
        if (menu.tab == kTabWon)
            view.empty = !list ? tr("Xbox has not told the achievements of this "
                                    "game")
                               : tr("You have them all");
    }
    if (menu.wheel) {
        view.wheel = true;
        view.choice = menu.choice;
        view.choices = {
            {Icon::Panel, set.panel ? tr("Whole screen") : tr("Panel")},
            {Icon::Camera, tr("Take a screenshot")},
            {Icon::Film, tr("Save the last 30 seconds")},
            {Icon::Louder, tr("Louder")},
            {Icon::Menu, tr("Menu")},
            {Icon::Quieter, tr("Quieter")},
            {Icon::Guide, tr("Press the Xbox button")},
            {Icon::Exit, tr("Leave the game")}};
    }

    const std::string back = app.engine->recovering();
    view.notice = !back.empty() ? stream_status(back)
                  : app.settings.link_notice && app.engine->weak_link()
                      ? std::string(tr("Weak connection"))
                      : std::string();
    if (static_cast<Sint32>(menu.note_until - now) > 0 && !menu.note.empty()) {
        view.note = menu.note;
        view.note_icon = menu.note_icon;
    }
    if (menu.toast) {
        view.toast = true;
        view.won = achievement_view(app, menu.won, true);
    }
    if (app.settings.debug_hud) {
        view.stats = app.engine->stats_text();
        char more[64];
        std::snprintf(more, sizeof(more), "\nping %d ms  dec %.1f ms\nlost %u",
                      figures.ping_ms, figures.decode_ms,
                      static_cast<unsigned>(figures.lost_frames));
        view.stats += more + ("  " + view.data);
    }
    return view;
}

// The video from the whole screen to the panel's place, or back.
void move_panel(App& app) {
    StreamMenu& menu = app.menu;
    const Uint32 now = SDL_GetTicks();
    const float to = app.play_settings.panel ? 1 : 0;
    const float passed = std::min<Uint32>(now - menu.panel_at, 50) / 200.0f;
    menu.panel_at = now;
    if (menu.panel == to) return;
    menu.panel = to > menu.panel ? std::min(to, menu.panel + passed)
                                 : std::max(to, menu.panel - passed);
    const float t = menu.panel * menu.panel * (3 - 2 * menu.panel);
    auto between = [t](float a, float b) { return a + (b - a) * t; };
    app.engine->set_place({between(0, kPanelVideo.x), between(0, kPanelVideo.y),
                           between(1920, kPanelVideo.w),
                           between(1080, kPanelVideo.h)});
    menu.changed = true;
}

// Everything there is over a game and around it, once a frame.
void update_play(App& app) {
    StreamMenu& menu = app.menu;
    const Uint32 now = SDL_GetTicks();
    if (!menu.since) {  // its picture has just arrived
        menu.since = SDL_GetTicks64();
        menu.played_before = app.play_log.of(app.launch_game.title_id).seconds;
        menu.panel_at = now;
        if (app.play_settings.clips) app.engine->keep_clips(30, clip_room());
        if (app.settings.tips)
            tell(app, tr("Hold ZL + ZR + ▶ for the shortcuts, or ▼ for the menu"),
                 layer::Icon::Wheel, 8000);
    }
    move_panel(app);

    Capturer::Done done;
    while (app.capturer->take_done(done)) {
        const layer::Icon icon =
            done.clip ? layer::Icon::Film : layer::Icon::Camera;
        if (!done.ok)
            tell(app, tr("It could not be saved: is the card full?"), icon, 5000);
        else if (done.clip)
            tell(app, trf("{} seconds saved",
                          std::to_string(static_cast<int>(done.seconds + 0.5))),
                 icon);
        else
            tell(app, tr("Screenshot saved"), icon);
        if (!done.error.empty()) app.engine->log_note("capture| " + done.error);
    }
    if (menu.toast && static_cast<Sint32>(now - menu.toast_until) >= 0) {
        menu.toast = false;
        menu.changed = true;
    }
    // Without a change it is looked at from time to time: the clock goes on.
    const Uint32 wait = menu.open || menu.wheel || menu.toast ? 100 : 250;
    if (now - menu.laid_at < (menu.changed ? 16 : wait)) return;
    menu.laid_at = now;
    menu.changed = false;

    if (const auto figures = app.engine->figures();
        figures.seconds != menu.pings_at) {
        menu.pings_at = figures.seconds;
        menu.pings.push_back(figures.ping_ms);
        if (static_cast<int>(menu.pings.size()) > kPingsKept)
            menu.pings.erase(menu.pings.begin());
    }
    const Game& game = app.launch_game;
    if (!menu.following && !app.launching_home && !game.product_id.empty()) {
        const char* locale = kUiLanguageLocales[ui_language()];
        const StorePage* page = nullptr;
        app.store_pages->state(game.product_id, locale, &page);
        if (page) {
            menu.following = true;
            menu.xbox_id = page->xbox_title_id;
            app.companion->follow(
                page->xbox_title_id, locale, app.auth->xbox_live_token(),
                app.store_pages->achievements(game.product_id, locale));
        }
    }
    if (Achievement won; !menu.toast && app.companion->take_won(won)) {
        if (won.id == pinned_id(app)) pin_achievement(app, "");
        if (app.play_settings.won_notice) {
            menu.toast = true;
            menu.toast_until = now + 7000;
            menu.won = std::move(won);
        }
    }
    const PlayView view = play_view(app);
    app.layer->show(play_scene(view, menu.style, &menu.hits));
}

// The game is over, or the screen is SDL's again.
void end_play(App& app) {
    app.layer->show({});
    app.companion->stop();
    app.engine->drop_clips();
}
#endif

#ifdef GNX_NATIVE_STREAM
// The controllers of players 2 to 4, asked of the console itself: SDL's port
// says there are always eight.
void send_other_players(App& app) {
#ifdef __SWITCH__
    static PadState pads[stream::Engine::kMaxPads];
    static bool ready = false;
    if (!ready) {
        ready = true;
        for (int i = 1; i < stream::Engine::kMaxPads; ++i)
            padInitialize(&pads[i],
                          static_cast<HidNpadIdType>(HidNpadIdType_No1 + i));
    }
    for (int i = 1; i < stream::Engine::kMaxPads; ++i) {
        padUpdate(&pads[i]);
        if (!app.play_settings.players || !padIsConnected(&pads[i])) {
            app.engine->remove_gamepad(i);
            continue;
        }
        PadView view;
        // libnx numbers the buttons as SDL's port does (kBtnA = bit 0...).
        view.buttons = static_cast<Uint32>(padGetButtons(&pads[i]) & 0xFFFF);
        const HidAnalogStickState left = padGetStickPos(&pads[i], 0);
        const HidAnalogStickState right = padGetStickPos(&pads[i], 1);
        view.axes[0] = left.x / 32767.0f;
        view.axes[1] = -left.y / 32767.0f;
        view.axes[2] = right.x / 32767.0f;
        view.axes[3] = -right.y / 32767.0f;
        app.engine->send_gamepad(read_gamepad(
            view, i, pad_shape(app.play_settings), SDL_GetTicks()));
    }
#else
    (void)app;
#endif
}

// What the mouse has done and the game has not been told yet.
struct MouseToGame {
    MouseAim aim;
    float x = 0, y = 0;       // when it goes as a mouse
    std::uint8_t buttons = 0, told = 0;
    Uint32 at = 0;
} g_mouse;

// A Joy-Con 2 sliding over the table while a game is on. When the game takes it
// as a mouse, its two buttons are no longer those of the controller. False: it
// is not being used.
bool read_mouse(App& app, PadView& view) {
    g_mouse.buttons = 0;
    const Settings& set = app.play_settings;
    if (!kHasPointer || set.mouse == 0 || !pointer_safe(app)) {
        g_mouse.aim.reset();
        return false;
    }
    const bool as_mouse = real_mouse(app);
    const std::uint32_t left = 1u << (app.pointer.left_hand() ? kBtnZL : kBtnZR);
    const std::uint32_t right = 1u << (app.pointer.left_hand() ? kBtnL : kBtnR);
    int dx = 0, dy = 0;
    if (!app.pointer.slide(dx, dy, as_mouse && (view.buttons & (left | right)),
                           SDL_GetTicks())) {
        g_mouse.aim.reset();
        return false;
    }
    if (!as_mouse) {
        g_mouse.aim.move(dx, dy);
        return true;
    }
    g_mouse.x += dx * kMouseScaleValues[set.mouse_speed];
    g_mouse.y += dy * kMouseScaleValues[set.mouse_speed];
    if (view.buttons & left) g_mouse.buttons |= xcloud::MouseEvent::Left;
    if (view.buttons & right) g_mouse.buttons |= xcloud::MouseEvent::Right;
    view.buttons &= ~(left | right);
    return true;
}

// To the right stick of `frame`, or to the game as it is.
void move_mouse(App& app, xcloud::GamepadFrame& frame, bool playing) {
    const Uint32 now = SDL_GetTicks();
    const float ms = static_cast<float>(std::clamp<Uint32>(now - g_mouse.at, 1, 50));
    g_mouse.at = now;
    if (!playing) {  // and what it had pressed is let go of
        g_mouse.aim.reset();
        g_mouse.buttons = 0;
        g_mouse.x = g_mouse.y = 0;
    }
    g_mouse.aim.aim(frame, ms, kMouseSpeedValues[app.play_settings.mouse_speed]);
    xcloud::MouseEvent mouse;
    mouse.x = static_cast<std::int32_t>(g_mouse.x);
    mouse.y = static_cast<std::int32_t>(g_mouse.y);
    mouse.buttons = g_mouse.buttons;
    if (mouse.x == 0 && mouse.y == 0 && mouse.buttons == g_mouse.told) return;
    if (!app.engine->send_mouse(mouse)) {  // with the next one, if it is soon
        g_mouse.x = std::clamp(g_mouse.x, -400.0f, 400.0f);
        g_mouse.y = std::clamp(g_mouse.y, -400.0f, 400.0f);
        return;
    }
    g_mouse.x -= static_cast<float>(mouse.x);
    g_mouse.y -= static_cast<float>(mouse.y);
    g_mouse.told = mouse.buttons;
}

// Everything the players do, to the game.
void send_input(App& app, SDL_Joystick* joystick) {
    PadView view = pad_view(joystick);
    if (!view.buttons) app.menu.swallow = false;
    xcloud::GamepadFrame frame;  // nothing pressed
    const Settings& set = app.play_settings;
    const bool playing =
        !app.menu.open && !app.menu.wheel && !app.menu.swallow;
    const bool sliding = playing && read_mouse(app, view);
    if (playing) {
        frame = read_gamepad(view, 0, pad_shape(set), SDL_GetTicks());
        static GyroAim gyro;
        Motion motion;
        // Not with the mouse: it turns too when it goes round on the table.
        if (set.gyro != 0 && !sliding && read_motion(motion)) {
            // Always followed, to know which way is up when it is needed.
            GyroAim::Aim aim = gyro.update(motion);
            if (set.gyro_invert & 1) aim.up = -aim.up;
            if (set.gyro_invert & 2) aim.right = -aim.right;
            if (set.gyro == 2 || frame.left_trigger > 0)
                add_aim(frame, aim, kGyroSpeedValues[set.gyro_speed]);
        } else {
            gyro.reset();
        }
    }
    move_mouse(app, frame, playing);
    if (static_cast<Sint32>(app.menu.nexus_until - SDL_GetTicks()) > 0 &&
        app.menu.nexus_until)
        frame.nexus = true;
    app.engine->send_gamepad(frame);
    send_other_players(app);
    while (!app.touches.empty() && app.engine->send_touch(app.touches.front()))
        app.touches.pop_front();
}
#endif

// The finger on the screen, kept for the game. Where it was in between does
// not matter: only the last move waits. A finger that came down out of the
// game, as when the menu was open, is not the game's until it does again.
void queue_touches(App& app, const Input& input) {
    for (xcloud::TouchEvent touch : input.fingers) {
        if (touch.type != xcloud::TouchEvent::Down && !app.finger_in_game)
            continue;
        if (app.menu.panel > 0.5f) {  // the game is only a part of the screen
            const VideoPlace& at = kPanelVideo;
            touch.x = (touch.x * 1920 - at.x) / at.w;
            touch.y = (touch.y * 1080 - at.y) / at.h;
            if (touch.type == xcloud::TouchEvent::Down &&
                (touch.x < 0 || touch.x > 1 || touch.y < 0 || touch.y > 1))
                continue;
            touch.x = std::clamp(touch.x, 0.0f, 1.0f);
            touch.y = std::clamp(touch.y, 0.0f, 1.0f);
        }
        app.finger_in_game = touch.type != xcloud::TouchEvent::Up;
        if (touch.type == xcloud::TouchEvent::Move && !app.touches.empty() &&
            app.touches.back().type == xcloud::TouchEvent::Move)
            app.touches.back() = touch;
        else
            app.touches.push_back(touch);
    }
}

// One frame of input for the panel.
void update_filters(App& app, Input input, SDL_Joystick* joystick) {
    repeat_held(app, joystick, input);
    if (input.minus) return close_filters(app);
    if (input.lstick) {  // out of what is picked
        close_filters(app);
        return open_random_page(app);
    }
    if (input.y) return save_filters(app);
    if (input.x && on_saved_filter(app)) return forget_filters(app);
    if (input.x) {
        app.browse.tags.clear();
        app.cursor = 0;
        refresh_filters(app);
        return;
    }

    int groups = static_cast<int>(app.filter_groups.size()) + 1;
    if (input.touch) {
        int row = input.touch_y >= kFilterY
                      ? (input.touch_y - kFilterY) / kFilterPitch
                      : -1;
        int x = input.touch_x;
        if (row >= 0 && x >= kFilterGroupX &&
            x < kFilterGroupX + kFilterGroupW && row < groups) {
            app.filter_in_options = false;
            select_filter_row(app, row);
        } else if (row >= 0 && row < kFilterRows && x >= kFilterOptionX &&
                   x < kFilterOptionX + kFilterOptionW) {
            int option = app.filter_scroll + row;
            if (option < filter_option_count(app)) {
                app.filter_in_options = true;
                app.filter_option = option;
                activate_filter_option(app);
            }
        }
        return;
    }

    if (app.filter_in_options) {
        int count = filter_option_count(app);
        int step = (input.down ? 1 : 0) - (input.up ? 1 : 0);
        if (step != 0)  // wraps: the long lists are quicker from the bottom
            app.filter_option = (app.filter_option + step + count) % count;
        if (input.swipe_rows != 0)
            app.filter_option = std::clamp(
                app.filter_option + input.swipe_rows * 6, 0, count - 1);
        scroll_filter_options(app);
        if (input.b || input.left) app.filter_in_options = false;
        else if (input.a) activate_filter_option(app);
    } else {
        if (input.down) select_filter_row(app, (app.filter_row + 1) % groups);
        if (input.up)
            select_filter_row(app, (app.filter_row - 1 + groups) % groups);
        if (input.swipe_rows != 0) {  // scroll the options without focus
            app.filter_option =
                std::clamp(app.filter_option + input.swipe_rows * 6, 0,
                           filter_option_count(app) - 1);
            scroll_filter_options(app);
        }
        if (input.b) return close_filters(app);
        if (input.a || input.right) app.filter_in_options = true;
    }
}

// ---- styles: presses and taps ------------------------------------------------

void open_look(App& app, Scene back) {
    app.look_return = back;
    app.skin.open_look();
    app.scene = Scene::Look;
}

void open_styles(App& app, Scene back) {
    app.styles_return = back;
    app.skin.open_styles();
    app.scene = Scene::Styles;
}

// A tap on the library as a style draws it: on a game, to choose it, and on
// the chosen one, A; on a button, the button it stands for.
void tap_skin(App& app, Input& input, int& cursor, int count) {
    const Skin::Hit* hit = app.skin.hit(input.touch_x, input.touch_y);
    if (!hit) return;
    if (hit->game >= 0) {
        if (hit->game == cursor || input.pointer) input.a = true;
        if (hit->game != cursor) app.skin.select(*hit, count, cursor);
        return;
    }
    const std::string action = hit->action;
    const int tabs = app.consoles.empty() ? kTabCount - 1 : kTabCount;
    auto go_to_tab = [&app](LibraryTab tab) {
        app.tab = tab;
        app.cursor = 0;
        apply_filter(app);
    };
    if (action == "open") input.a = true;
    else if (action == "favorite") input.x = true;
    else if (action == "search") input.y = true;
    else if (action == "filters") input.minus = true;
    else if (action == "settings") input.zl = true;
    else if (action == "refresh") input.zr = true;
    else if (action == "exit") input.plus = true;
    else if (action == "style") input.stick = true;
    else if (action == "prev_tab") input.l = true;
    else if (action == "next_tab") input.r = true;
    else if (action == "flip") app.skin.flip();
    else if (action == "page_prev") app.skin.page(-1, count, cursor);
    else if (action == "page_next") app.skin.page(1, count, cursor);
    else if (action == "tab_all") go_to_tab(LibraryTab::All);
    else if (action == "tab_favorites") go_to_tab(LibraryTab::Favorites);
    else if (action == "accounts") {
        app.accounts_cursor = 0;
        app.remove_armed = false;
        app.scene = Scene::Accounts;
    } else if (action.rfind("tab_", 0) == 0) {
        int tab = std::atoi(action.c_str() + 4);
        if (tab >= 0 && tab < tabs) go_to_tab(static_cast<LibraryTab>(tab));
    }
}

// The directions, as the style is laid out.
void move_in_skin(App& app, const Input& input, int& cursor, int count) {
    int dx = (input.right ? 1 : 0) - (input.left ? 1 : 0);
    int dy = (input.down ? 1 : 0) - (input.up ? 1 : 0);
    if (dx || dy) app.skin.move(dx, dy, count, cursor);
    if (input.swipe_cols != 0) {
        if (app.skin.paged())
            app.skin.page(input.swipe_cols > 0 ? 1 : -1, count, cursor);
        else
            for (int i = 0; i < std::abs(input.swipe_cols); ++i)
                app.skin.move(input.swipe_cols > 0 ? 1 : -1, 0, count, cursor);
    }
    if (input.swipe_rows != 0 && !app.skin.paged()) {
        int steps = std::abs(input.swipe_rows) * (app.skin.vertical() ? 4 : 1);
        for (int i = 0; i < steps; ++i)
            app.skin.move(0, input.swipe_rows > 0 ? 1 : -1, count, cursor);
    }
}

// The two panels beside the library: Styles, and Colours & fonts.
void update_skin_panel(App& app, Input input, SDL_Joystick* joystick) {
    repeat_held(app, joystick, input);
    const bool styles = app.scene == Scene::Styles;
    if (input.touch) {  // a row: to it, and then whatever its button does
        int before = app.skin.panel_cursor();
        if (!app.skin.tap_panel(input.touch_x, input.touch_y))
            input.b = true;
        else if (app.skin.panel_cursor() == before || input.pointer)
            (styles || app.skin.on_style_row() ? input.a : input.right) = true;
    }
    SkinInput in;
    in.up = input.up, in.down = input.down;
    in.left = input.left, in.right = input.right;
    in.a = input.a, in.b = input.b, in.x = input.x, in.y = input.y;
    if (styles) {
        if (!app.skin.update_styles(in)) app.scene = app.styles_return;
        return;
    }
    if (input.a && app.skin.on_style_row()) return open_styles(app, Scene::Look);
    if (!app.skin.update_look(in, [](const std::string& now) {
            return keyboard_input(now, "Colour as #RRGGBB");
        }))
        app.scene = app.look_return;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string own_nro = find_own_nro(argc, argv);
#ifdef __SWITCH__
    // Downloaded the last time, and the app was closed from the HOME menu.
    if (install_downloaded(own_nro) && envHasNextLoad()) {
        envSetNextLoad(own_nro.c_str(), ("\"" + own_nro + "\"").c_str());
        return 0;
    }
    // The default UDP receive buffer is ~42 KB, too small to absorb a 1080p
    // keyframe burst. Bump only udp_rx_buf_size (to 512 KB) and keep everything
    // else at default so the transfer-memory total stays within the bsd:u
    // service limit -- an oversized config makes socketInitialize() fail. If it
    // still fails, tear down cleanly and fall back to the guaranteed default,
    // otherwise no socket gets created at all (sendto-before-init).
    {
        SocketInitConfig cfg = *socketGetDefaultInitConfig();
        cfg.udp_rx_buf_size = 0x80000;  // 512 KB (default ~42 KB)
        if (R_FAILED(socketInitialize(&cfg))) {
            socketExit();
            socketInitializeDefault();
        }
    }
    plInitialize(PlServiceType_User);
    // No CA bundle: the console's ssl service accepts at most 71 imported
    // ServerPki per context (libnx sslContextImportServerPki), and libcurl
    // imports one per certificate on every connection it opens. Mozilla's
    // 119-root bundle blows the limit on the first HTTPS call -- sign-in --
    // and any smaller bundle only postpones the failure to whichever request
    // happens to cross 71. The firmware's own root store validates every
    // endpoint this app talks to, so let it do the job.
#ifndef __SWITCH2__
    romfsInit();  // shaders
#endif
#endif
    App app;
    app.own_nro = own_nro;
    if (!app.gfx.init()) return 1;
    app.ui_sound.init();  // menu navigation ticks (best-effort; ignored on fail)
    SDL_Joystick* joystick = SDL_JoystickOpen(0);
    app.covers = std::make_unique<Covers>(app.gfx, data_path("covers"));
    app.names = std::make_unique<Names>();
    app.store_pages = std::make_unique<StorePages>();
    load_accounts();  // registry + migration; sets the active account
    app.auth = std::make_unique<XboxAuth>(user_path("tokens.json"));
    app.auth->set_abort_flag(&app.abort_http);
    app.cloud = std::make_unique<CloudInfo>(*app.auth);
    app.settings = load_settings();
    app.auth->set_server(app.settings.server);
    apply_ui_language(app.settings);
    app.skin.load(data_dir());
    app.favorites = load_id_list("favorites.json");
    app.history = load_id_list("history.json");
    read_load_times(app);
    app.play_log.load(user_path("playtime.json"));
    app.saved_filters = load_saved_filters();
    app.game_settings = load_game_settings();
    app.own_profiles = load_own_profiles();
    app.news = load_news();
    app.pinned = load_pinned();
    app.browse = load_browse_state();
    {
        // Surface the previous run's last exit breadcrumb in Settings, so the
        // black-screen-on-exit bug can be diagnosed without pulling the SD.
        std::ifstream in(data_path("exit-log.txt"));
        std::string line;
        while (std::getline(in, line))
            if (!line.empty()) app.last_exit_step = line;
    }
    std::remove(data_path("exit-log.txt").c_str());
    apply_region(app.settings);  // before any network: gate opens on first call
#if defined(__SWITCH__) && defined(GNX_NATIVE_STREAM)
    app.rumble.init();  // HID is up (joystick opened) -> get vibration handles
#endif
    app.scene_started = SDL_GetTicks();
#ifdef GNX_NATIVE_STREAM
    app.companion = std::make_unique<PlayCompanion>(data_path("covers"));
    app.capturer = std::make_unique<Capturer>();
    app.engine = std::make_unique<stream::Engine>(
        *app.auth, app.gfx.renderer(), app.gfx.window());
#endif

    bool running = true;
    while (running) {
        Input input = poll_input(joystick, app.pointer);
        if (input.quit) break;
        use_pointer(app, input);
#ifdef GNX_NATIVE_STREAM
        // A zombie handle is invisible in the stream log otherwise, and a
        // controller that died right then is exactly what gets reported.
        if (input.joystick_reopened && app.engine)
            app.engine->log_note("input| SDL joystick handle was stale, "
                                 "reopened");
#endif

        // A new version comes down only while the network has nothing better to
        // do: not over a game, and the console has few TLS connections.
        if (app.updates)
            app.updates->allow(app.scene != Scene::Stream &&
                               app.scene != Scene::Detail &&
                               app.scene != Scene::Servers &&
                               !app.worker.joinable());

        // A tap on the footer hint bar acts as that button press.
        if (input.touch) {
            for (const HintHit& h : app.hint_hits) {
                if (input.touch_x >= h.rect.x &&
                    input.touch_x <= h.rect.x + h.rect.w &&
                    input.touch_y >= h.rect.y &&
                    input.touch_y <= h.rect.y + h.rect.h) {
                    const std::string& k = h.key;
                    if (k == "A") input.a = true;
                    else if (k == "B") input.b = true;
                    else if (k == "X") input.x = true;
                    else if (k == "Y") input.y = true;
                    else if (k == "L") input.l = true;
                    else if (k == "R") input.r = true;
                    else if (k == "ZL") input.zl = true;
                    else if (k == "ZR") input.zr = true;
                    else if (k == "LS") input.lstick = true;
                    else if (k == "-" || k == "−") input.minus = true;
                    // Out of the app: not with a finger that only brushed it.
                    else if (k == "+" && input.pointer) input.plus = true;
                    input.touch = false;  // consumed by the hint bar
                    break;
                }
            }
        }

        // Snapshot navigation state; a menu tick plays below if it moved this
        // frame (grid cursor, tab, console cursor, settings row).
        int nav_cursor = app.cursor, nav_console = app.console_cursor,
            nav_settings = app.settings_cursor,
            nav_buttons = app.buttons_cursor,
            nav_filter = app.filter_row * 1000 + app.filter_option,
            nav_panel = app.skin.panel_cursor();
        LibraryTab nav_tab = app.tab;

        switch (app.scene) {
            case Scene::Splash:
                if (SDL_GetTicks() - app.scene_started > 1200) {
                    if (app.auth->has_saved_login()) {
                        app.scene = Scene::LoadingLibrary;
                        start_library_load(app, false);
                    } else {
                        app.scene = Scene::SignIn;
                        start_signin(app);
                    }
                }
                break;

            case Scene::SignIn:
                if (input.b || input.plus) {
                    // Reached from the account picker: go back to the account
                    // we came from, and drop the one we were signing into if
                    // it never got that far (an empty account is just clutter
                    // in the picker, and it used to be unremovable).
                    if (!g_signin_return_account.empty()) {
                        std::string back = g_signin_return_account;
                        g_signin_return_account.clear();
                        if (!app.auth->has_saved_login())
                            remove_account(g_active_account);
                        switch_account(app, back);
                        break;
                    }
                    app.signin_state = 4;  // cancel
                    app.abort_http = true;  // unblock an in-flight poll
                    join_worker(app);
                    running = false;
                    break;
                }
                if (input.zl) {  // reach Region bypass before the library loads
                    open_settings(app, Scene::SignIn);
                    break;
                }
                if (app.signin_state == 1) {
                    join_worker(app);
                    app.scene = Scene::LoadingLibrary;
                    start_library_load(app, false);
                } else if (app.signin_state == 2) {
                    join_worker(app);
                    start_signin(app);
                } else if (app.signin_state == 3) {
                    join_worker(app);
                    app.fatal = app.signin_error;
                    log_fatal(app.fatal);
                    app.scene = Scene::Fatal;
                }
                break;

            case Scene::LoadingLibrary:
                if (app.load_state == 1) {
                    join_worker(app);
                    take_library(app);
                    // Preferred source = your Xbox: land on the Consoles tab
                    // (games stay one L-press away).
                    if (app.settings.source == 2 && !app.consoles.empty())
                        app.tab = LibraryTab::Consoles;
                    apply_filter(app);
                    app.scene = Scene::Library;
                    static bool offered = false;  // only when the app opens
                    if (!offered && app.settings.quick_start &&
                        !app.history.empty()) {
                        const int last = find_game(app, app.history.front());
                        if (last >= 0 && app.games[last].playable())
                            app.resume_id = app.history.front();
                    }
                    offered = true;
                    try {
                        app.gamertag = app.auth->fetch_profile().gamertag;
                        remember_gamertag(app.gamertag);
                    } catch (const std::exception&) {}
                } else if (app.load_state == 2) {
                    join_worker(app);
                    app.fatal = app.load_error;
                    log_fatal(app.fatal);
                    app.scene = Scene::Fatal;
                }
                break;

            case Scene::Library: {
                update_library_news(app);
                if (!app.resume_id.empty()) {
                    const SDL_Point at = {input.touch_x, input.touch_y};
                    const bool on_it =
                        input.touch && SDL_PointInRect(&at, &app.resume_box);
                    const int last = find_game(app, app.resume_id);
                    if (last >= 0 && (input.a || on_it)) {
                        app.resume_id.clear();
                        open_page(app, last, false);
                        press_page_button(app, app.games[last]);
                        break;
                    }
                    const bool moved =
                        input.x || input.y || input.up || input.down ||
                        input.left || input.right || input.plus || input.minus ||
                        input.zl || input.zr || input.l || input.r ||
                        input.stick || input.lstick || input.swipe_rows ||
                        input.swipe_cols;
                    if (last < 0 || moved) app.resume_id.clear();
                    if (input.b || input.touch) {  // only to take it away
                        app.resume_id.clear();
                        break;
                    }
                    if (input.plus) break;  // not out of the app yet
                }
                int tabs = app.consoles.empty() ? kTabCount - 1 : kTabCount;
                bool console_tab = app.tab == LibraryTab::Consoles;
                const bool classic = app.skin.classic();
                repeat_held(app, joystick, input);
                app.spin = 0;
                if (joystick) {
                    float x = SDL_JoystickGetAxis(joystick, 2) / 32767.0f;
                    if (std::fabs(x) > 0.25f) app.spin = x;
                }
                if (input.touch && !classic) {
                    if (console_tab)
                        tap_skin(app, input, app.console_cursor,
                                 static_cast<int>(app.consoles.size()));
                    else
                        tap_skin(app, input, app.cursor,
                                 static_cast<int>(app.visible.size()));
                    input.touch = false;
                    if (app.scene != Scene::Library) break;
                    console_tab = app.tab == LibraryTab::Consoles;
                }
                if (input.stick) {
                    app.skin.step(1);
                    break;
                }
                if (input.lstick && !console_tab) {
                    open_random_page(app);
                    break;
                }

                // Touch: tap a tab to switch, or a card to select + open it,
                // reusing the A path (input.a) below. Design-space coords.
                if (input.touch) {
                    if (input.touch_y >= 116 && input.touch_y <= 190) {
                        int tx = kGridX + chip_width(app, "L") + 44;
                        for (int t = 0; t < tabs; ++t) {
                            int w = app.gfx.text_width(tr(kTabNames[t]),
                                                       gfx::FontSize::Body);
                            if (input.touch_x >= tx - 16 &&
                                input.touch_x <= tx + w + 16) {
                                app.tab = static_cast<LibraryTab>(t);
                                app.cursor = 0;
                                apply_filter(app);
                                break;
                            }
                            tx += w + 44;
                        }
                    } else if (console_tab) {
                        int cx = input.touch_x - kGridX;
                        int cy = input.touch_y - 300;
                        if (cx >= 0 && cy >= 0 && cy < 380) {
                            int i = cx / (560 + 56);
                            if (i < static_cast<int>(app.consoles.size()) &&
                                i < 3 && cx - i * (560 + 56) < 560) {
                                app.console_cursor = i;
                                input.a = true;
                            }
                        }
                    } else {
                        int gx = input.touch_x - kGridX;
                        int gy = input.touch_y - kGridY;
                        if (gx >= 0 && gy >= 0) {
                            int col = gx / (kCardW + kGapX);
                            int row = gy / (kCardH + kGapY);
                            if (col < kColumns &&
                                gx - col * (kCardW + kGapX) < kCardW &&
                                gy - row * (kCardH + kGapY) < kCardH) {
                                int first_row = std::max(
                                    0, app.cursor / kColumns - (kRowsVisible - 1));
                                int index = (first_row + row) * kColumns + col;
                                if (index >= 0 &&
                                    index <
                                        static_cast<int>(app.visible.size())) {
                                    app.cursor = index;
                                    input.a = true;
                                }
                            }
                        }
                    }
                }

                if (input.l || input.r) {  // switch tab
                    int t = (static_cast<int>(app.tab) + (input.r ? 1 : -1) +
                             tabs) % tabs;
                    app.tab = static_cast<LibraryTab>(t);
                    app.cursor = 0;
                    apply_filter(app);
                    if (!app.skin.shows_tabs()) app.skin.notice(tr(kTabNames[t]));
                    break;
                }

                if (console_tab) {
                    if (!classic)
                        move_in_skin(app, input, app.console_cursor,
                                     static_cast<int>(app.consoles.size()));
                    int last = static_cast<int>(app.consoles.size()) - 1;
                    if (input.left && classic)
                        app.console_cursor =
                            std::max(0, app.console_cursor - 1);
                    if (input.right && classic)
                        app.console_cursor =
                            std::min(last, app.console_cursor + 1);
                    if (input.a && last >= 0) {
                        const HomeConsole& console = selected_console(app);
                        app.launch_game = Game{};
                        app.launch_game.title_id = console.server_id;
                        app.launch_game.name = console.name.empty()
                                                   ? tr("Your Xbox")
                                                   : console.name;
                        launch_stream(app, true);
                    }
                } else {
                    if (!classic) {
                        move_in_skin(app, input, app.cursor,
                                     static_cast<int>(app.visible.size()));
                        input.up = input.down = input.left = input.right = false;
                        input.swipe_rows = 0;
                    }
                    int step = 0;
                    if (input.right) step = 1;
                    if (input.left) step = -1;
                    if (input.down) step = kColumns;
                    if (input.up) step = -kColumns;
                    if (step != 0 && !app.visible.empty()) {
                        app.cursor = std::clamp(
                            app.cursor + step, 0,
                            static_cast<int>(app.visible.size()) - 1);
                    }
                    if (input.swipe_rows != 0 && !app.visible.empty()) {
                        app.cursor = std::clamp(
                            app.cursor + input.swipe_rows * kColumns, 0,
                            static_cast<int>(app.visible.size()) - 1);
                    }
                    if (input.x && !app.visible.empty()) {  // toggle favorite
                        toggle_favorite(
                            app, app.games[app.visible[app.cursor]].title_id);
                        apply_filter(app);  // Favorites tab updates live
                    }
                    if (input.y) {
                        app.query = keyboard_input(app.query);
                        apply_filter(app);
                    }
                }
                if (input.minus && !console_tab) {
                    if (app.tab != LibraryTab::Browse) {  // where they apply
                        app.tab = LibraryTab::Browse;
                        app.cursor = 0;
                        apply_filter(app);
                    }
                    open_filters(app);
                    break;
                }
                if (input.zr) {  // refresh library from Xbox
                    app.scene = Scene::LoadingLibrary;
                    start_library_load(app, true);
                }
                if (input.zl) open_settings(app, Scene::Library);
                if (input.a && !app.visible.empty()) {
                    // Card 1f: A opens the detail screen with Play focused,
                    // so A-A still launches as fast as direct launch did.
                    open_page(app, app.visible[app.cursor], false);
                }
                if (input.plus) running = false;
                break;
            }

            case Scene::Filters:
                update_filters(app, input, joystick);
                break;

            case Scene::Detail:
                update_detail(app, input, joystick);
                break;

            case Scene::SourcePicker: {
                if (input.left) app.pick_cursor = 0;
                if (input.right) app.pick_cursor = 1;
                if (int step; tap_row(app, input, app.pick_cursor, step))
                    input.a = true;
                if (input.b && !app.pick_pending) app.scene = Scene::Detail;
                if (input.a && !app.pick_pending) {
                    app.pick_pending = true;
                    app.pick_a_since = SDL_GetTicks();
                }
                if (app.pick_pending) {
                    // Tap = play once; hold >= 800 ms = fix as the default
                    // (settings.json) and skip this screen from now on.
                    bool held =
                        joystick && SDL_JoystickGetButton(joystick, kBtnA);
                    if (held &&
                        SDL_GetTicks() - app.pick_a_since >= 800) {
                        app.settings.source = app.pick_cursor == 1 ? 2 : 1;
                        save_settings(app.settings);
                        app.pick_pending = false;
                        launch_stream(app, app.pick_cursor == 1);
                    } else if (!held) {
                        app.pick_pending = false;
                        launch_stream(app, app.pick_cursor == 1);
                    }
                }
                break;
            }

            case Scene::Settings: {
                repeat_held(app, joystick, input);
                const std::vector<SettingRow> rows = setting_rows(app);
                const int last = static_cast<int>(rows.size()) - 1;
                if (input.up)
                    app.settings_cursor = std::max(0, app.settings_cursor - 1);
                if (input.down)
                    app.settings_cursor =
                        std::min(last, app.settings_cursor + 1);
                // Leaving the row (or the screen, below) always disarms.
                if (input.up || input.down || input.left || input.right ||
                    input.b)
                    app.signout_armed = app.profile_armed = false;
                int step;
                const int cursor_was = app.settings_cursor;
                const bool tapped =
                    tap_row(app, input, app.settings_cursor, step);
                if (app.settings_cursor != cursor_was)
                    app.signout_armed = app.profile_armed = false;
                const SettingRow& chosen =
                    rows[std::clamp(app.settings_cursor, 0, last)];
                const SettingId row = chosen.id;
                if (tapped && chosen.opens) input.a = true;
                else if (tapped) (step < 0 ? input.left : input.right) = true;
                if (input.y && app.settings.split) {
                    app.settings_handheld = !app.settings_handheld;
                    break;
                }
                if (input.a && row == SettingId::Buttons) {
                    app.buttons_cursor = 0;
                    app.scene = Scene::Buttons;
                    break;
                }
                if (input.a && row == SettingId::Profile) {
                    keep_profile(app);
                    break;
                }
                if (input.a && row == SettingId::Style) {
                    open_styles(app, Scene::Settings);
                    break;
                }
                if (input.a && row == SettingId::Look) {
                    open_look(app, Scene::Settings);
                    break;
                }
                if (input.a && row == SettingId::Server) {
                    open_servers(app);
                    break;
                }
                if (input.a && row == SettingId::Accounts) {
                    app.accounts_cursor = 0;
                    app.remove_armed = false;
                    app.scene = Scene::Accounts;
                    break;
                }
                if (input.a && row == SettingId::SignOut) {
                    if (!app.signout_armed) {
                        app.signout_armed = true;
                    } else {
                        app.signout_armed = false;
                        cancel_refresh(app);
                        app.abort_http = true;
                        app.auth->logout();  // drops this account's tokens
                        app.abort_http = false;
                        for (const char* leaf : kAccountFiles)
                            std::remove(user_path(leaf).c_str());
                        // Signing out takes the account off the console. If
                        // others remain, hand over to the first of them;
                        // otherwise start fresh with a single empty account,
                        // which is what a single-account install expects.
                        std::string gone = g_active_account;
                        g_accounts.erase(
                            std::remove_if(
                                g_accounts.begin(), g_accounts.end(),
                                [&gone](const Account& account) {
                                    return account.id == gone;
                                }),
                            g_accounts.end());
                        if (g_accounts.empty())
                            g_accounts.push_back({next_account_id(), ""});
                        switch_account(app, g_accounts.front().id);
                        break;
                    }
                }
                int direction = (input.right ? 1 : 0) - (input.left ? 1 : 0);
                if (direction != 0) {
                    Settings set = shown_settings(app);
                    auto turn = [direction](int& value, int count) {
                        value = (value + direction + count) % count;
                    };
                    auto shade = [direction](int& value) {
                        value = std::clamp(value + direction, -2, 2);
                    };
                    switch (row) {
                        case SettingId::Style:
                            app.skin.step(direction);
                            app.skin.notice("");
                            break;
                        case SettingId::UiLanguage: {
                            int choice = set.ui_language + 1;  // 0: automatic
                            turn(choice, kUiLanguages + 1);
                            set.ui_language = choice - 1;
                            apply_ui_language(set);
                            break;
                        }
                        case SettingId::Quality:
                            turn(set.quality, kQualityLevels);
                            break;
                        case SettingId::Pointer: set.pointer = !set.pointer; break;
                        case SettingId::QuickStart:
                            set.quick_start = !set.quick_start;
                            break;
                        case SettingId::Profile:
                            change_settings(
                                app, app.settings_game,
                                next_profile(control_profiles(app), set,
                                             direction).set,
                                app.settings_handheld);
                            break;
                        case SettingId::SwapSticks:
                            set.swap_sticks = !set.swap_sticks;
                            break;
                        case SettingId::Brightness:
                            shade(set.look.brightness);
                            break;
                        case SettingId::Contrast: shade(set.look.contrast); break;
                        case SettingId::Saturation:
                            shade(set.look.saturation);
                            break;
                        case SettingId::Vision:
                            turn(set.look.vision, kVisions);
                            break;
                        case SettingId::Split: set.split = !set.split; break;
                        case SettingId::InvertLeft:
                            turn(set.invert_left, kInvertModes);
                            break;
                        case SettingId::InvertRight:
                            turn(set.invert_right, kInvertModes);
                            break;
                        case SettingId::Curve: turn(set.curve, kCurves); break;
                        case SettingId::Gyro: turn(set.gyro, kGyroModes); break;
                        case SettingId::GyroSpeed:
                            turn(set.gyro_speed, kGyroSpeeds);
                            break;
                        case SettingId::GyroInvert:
                            turn(set.gyro_invert, kInvertModes);
                            break;
                        case SettingId::Mouse: turn(set.mouse, kMouseModes); break;
                        case SettingId::MouseSpeed:
                            turn(set.mouse_speed, kGyroSpeeds);
                            break;
                        case SettingId::UpscaleStyle:
                            turn(set.upscale_style, 2);
                            break;
                        case SettingId::LinkNotice:
                            set.link_notice = !set.link_notice;
                            break;
                        case SettingId::Mapping: turn(set.mapping, 2); break;
                        case SettingId::Vibration:
                            turn(set.vibration, kVibrationLevels);
                            break;
                        case SettingId::Region:
                            cancel_refresh(app);  // it is on its requests
                            turn(set.region, 6);
                            apply_region(set);  // takes effect next request
                            app.auth->forget_streaming_credentials();
                            app.cloud->forget();
                            break;
                        case SettingId::Language:
                            turn(set.language, kLanguageCount);
                            break;
                        case SettingId::Volume:
                            set.volume = std::clamp(
                                set.volume + direction * 0.5f, 0.5f, 4.0f);
                            break;
                        case SettingId::Pacing: set.smooth = !set.smooth; break;
                        case SettingId::Upscale:
                            turn(set.upscale, kUpscaleLevels);
                            break;
                        case SettingId::Sharpness: turn(set.sharpness, 4); break;
                        case SettingId::Deadzone:
                            turn(set.deadzone, kDeadzoneLevels);
                            break;
                        case SettingId::Nexus: turn(set.nexus, kNexusModes); break;
                        case SettingId::Players: set.players = !set.players; break;
                        case SettingId::Touch: set.touch = !set.touch; break;
                        case SettingId::Source: turn(set.source, 3); break;
                        case SettingId::DebugHud: turn(set.debug_hud, 2); break;
                        case SettingId::Look:
                        case SettingId::Server:
                        case SettingId::Buttons:
                        case SettingId::Accounts:
                        case SettingId::SignOut: break;  // A-rows, above
                    }
                    if (*setting_key(row))
                        change_shown_setting(app, setting_key(row), set);
                    if (row == SettingId::Split)
                        app.settings_handheld =
                            app.settings.split && is_handheld();
                }
                if (input.x && has_own_setting(app, row)) {
                    if (row == SettingId::Profile)
                        for (const char* key : kProfileKeys)
                            change_game_setting(app, app.settings_game, key,
                                                nullptr);
                    else
                        change_game_setting(app, app.settings_game,
                                            game_setting_key(row), nullptr);
                }
                if (input.b || input.zl) {
                    app.signout_armed = false;
                    if (!app.settings_game.empty()) app.settings_cursor = 0;
                    app.settings_game.clear();
                    app.scene = app.settings_return;
                }
                break;
            }

            case Scene::Buttons: {
                repeat_held(app, joystick, input);
                int& at = app.buttons_cursor;
                constexpr int kHalf = kPadButtons / 2;
                at = (at + input.down - input.up + kPadButtons) % kPadButtons;
                if (input.l || input.r) at = (at + kHalf) % kPadButtons;
                int step = 1;
                const bool tapped = tap_row(app, input, at, step);
                const int by = tapped ? step : input.right - input.left;
                Settings set = shown_settings(app);
                ButtonMap map = button_map_from(set.buttons);
                const ButtonMap before = map;
                ButtonUse& use = map[at];
                const PadShape shape = pad_shape(set);
                int now = static_cast<int>(xbox_button(shape, at));
                if (by != 0) {
                    now = use.to = (now + by + kXboxButtons) % kXboxButtons;
                    // Round to what it was: not a change any more.
                    PadShape plain = shape;
                    plain.buttons[at] = {};
                    if (now == static_cast<int>(xbox_button(plain, at)))
                        use.to = -1;
                }
                // Those that are no button of the game have no turbo, nor
                // anything to go down with.
                constexpr int kReal = static_cast<int>(XboxButton::Nothing);
                if (now >= kReal) {
                    use.also = -1;
                    use.turbo = false;
                } else {
                    if (input.a && !tapped) use.turbo = !use.turbo;
                    if (const int also = input.zr - input.zl) {
                        // -1, none, is one more of them.
                        do use.also = (use.also + 1 + also + kReal + 1) %
                                          (kReal + 1) - 1;
                        while (use.also == now);
                    }
                    if (use.also == now) use.also = -1;
                }
                if (input.x) use = {};
                if (input.y) map = no_button_changes();
                if (map != before) {
                    set.buttons = button_map_text(map);
                    change_shown_setting(app, "buttons", set);
                }
                if (input.b) app.scene = Scene::Settings;
                break;
            }

            case Scene::Accounts: {
                int add_row = static_cast<int>(g_accounts.size());
                int step;
                const int cursor_was = app.accounts_cursor;
                if (tap_row(app, input, app.accounts_cursor, step))
                    input.a = true;
                if (app.accounts_cursor != cursor_was) app.remove_armed = false;
                if (input.up)
                    app.accounts_cursor = std::max(0, app.accounts_cursor - 1);
                if (input.down)
                    app.accounts_cursor =
                        std::min(add_row, app.accounts_cursor + 1);
                if (input.up || input.down) app.remove_armed = false;
                // X removes another account from this console: its sign-in and
                // cached library go, the console keeps everything else. Two
                // presses, like Sign out. The active account leaves through
                // Sign out instead, which has a token to drop as well.
                if (input.x && app.accounts_cursor < add_row &&
                    g_accounts[app.accounts_cursor].id != g_active_account) {
                    if (!app.remove_armed) {
                        app.remove_armed = true;
                    } else {
                        app.remove_armed = false;
                        remove_account(g_accounts[app.accounts_cursor].id);
                        app.accounts_cursor =
                            std::min(app.accounts_cursor,
                                     static_cast<int>(g_accounts.size()));
                    }
                    break;
                }
                if (input.a) {
                    app.remove_armed = false;
                    if (app.accounts_cursor == add_row)
                        add_account(app);  // lands on the sign-in screen
                    else if (g_accounts[app.accounts_cursor].id !=
                             g_active_account)
                        switch_account(app, g_accounts[app.accounts_cursor].id);
                    else
                        app.scene = Scene::Settings;  // already the active one
                    break;
                }
                if (input.b) {
                    app.remove_armed = false;
                    app.scene = Scene::Settings;
                }
                break;
            }

            case Scene::Servers: update_servers(app, input, joystick); break;

            case Scene::Styles:
            case Scene::Look:
                update_skin_panel(app, input, joystick);
                break;

#ifdef GNX_NATIVE_STREAM
            case Scene::Stream: {
                stream::EngineState stream_state = app.engine->state();
                bool streaming =
                    stream_state == stream::EngineState::Streaming;

                if (streaming) {
                    // Exit combo: - and + held together.
                    bool minus_held =
                        joystick && SDL_JoystickGetButton(joystick, kBtnMinus);
                    bool plus_held =
                        joystick && SDL_JoystickGetButton(joystick, kBtnPlus);
                    if (minus_held && plus_held) {
                        app.engine->stop();
                        app.scene = Scene::Library;
                        break;
                    }
                    // Menu combo: ZL + ZR + d-pad down, with the menu's own
                    // presses kept from the game while it is open.
                    const bool menu_combo =
                        joystick && !minus_held && !plus_held &&
                        SDL_JoystickGetButton(joystick, kBtnZL) &&
                        SDL_JoystickGetButton(joystick, kBtnZR) &&
                        SDL_JoystickGetButton(joystick, kBtnDown);
                    // The wheel of shortcuts: ZL + ZR + d-pad right, or a
                    // button the player gave it, for as long as it is held.
                    const PadView pad = pad_view(joystick);
                    const bool wheel =
                        !app.menu.open && !menu_combo &&
                        (wheel_held(pad, pad_shape(app.play_settings)) ||
                         (joystick && !minus_held && !plus_held &&
                          SDL_JoystickGetButton(joystick, kBtnZL) &&
                          SDL_JoystickGetButton(joystick, kBtnZR) &&
                          SDL_JoystickGetButton(joystick, kBtnRight)));
                    if (menu_combo && !app.menu.latch) {
                        app.menu.latch = true;
                        app.menu.wheel = false;
                        if (app.menu.open) {
                            app.menu.open = false;
                            app.menu.swallow = app.menu.changed = true;
                        } else {
                            open_menu(app, app.menu.tab, 0);
                            lift_finger(app);
                        }
                    } else if (app.menu.open) {
                        app.menu.latch = menu_combo;
                        // Not with the combo still held: its d-pad down would
                        // move along the rows.
                        if (!menu_combo) repeat_held(app, joystick, input);
                        if (!menu_combo && update_menu(app, input)) {
                            app.engine->stop();
                            app.scene = Scene::Library;
                            break;
                        }
                    } else {
                        app.menu.latch = menu_combo;
                        update_wheel(app, pad, wheel);
                        if (app.play_settings.touch && !app.menu.wheel &&
                            !app.menu.open)
                            queue_touches(app, input);
                    }
                    // Onto the TV or off it: the settings for the other one,
                    // but for those the game was started with.
                    if (app.settings.split &&
                        app.play_handheld != is_handheld()) {
                        app.play_handheld = !app.play_handheld;
                        const Settings old = app.play_settings;
                        app.play_settings =
                            settings_for(app, app.launch_game.title_id);
                        app.play_settings.quality = old.quality;
                        app.play_settings.smooth = old.smooth;
                        app.play_settings.touch = old.touch;
                        apply_play_settings(app);
                    }
                    const bool pointing =
                        app.menu.open && app.pointer.shown();
                    app.engine->set_pointer(
                        pointing ? app.pointer.x() / 1920.0f : -1,
                        pointing ? app.pointer.y() / 1080.0f : -1);
                    update_play(app);
                    // Debug HUD combo (#42): ZL + ZR + - toggles the overlay
                    // without leaving the stream. Latched so one hold flips
                    // it once; the setting persists like the Settings row.
                    bool hud_combo =
                        minus_held && !plus_held && joystick &&
                        SDL_JoystickGetButton(joystick, kBtnZL) &&
                        SDL_JoystickGetButton(joystick, kBtnZR);
                    if (hud_combo && !app.hud_combo_latch) {
                        app.settings.debug_hud = app.settings.debug_hud ? 0 : 1;
                        save_settings(app.settings);
                        app.menu.changed = true;
                    }
                    app.hud_combo_latch = hud_combo;
                    // Controller recovery combo (#61): ZL + ZR + d-pad up.
                    // Some input wedges leave no trace in any counter we
                    // keep, so the player needs a way to say "my controller
                    // is dead" -- one press re-announces the pad, a second
                    // within 10 s reconnects the session (a few seconds of
                    // frozen picture, then everything is back).
                    bool revive_combo =
                        joystick && !minus_held && !plus_held &&
                        SDL_JoystickGetButton(joystick, kBtnZL) &&
                        SDL_JoystickGetButton(joystick, kBtnZR) &&
                        SDL_JoystickGetButton(joystick, kBtnUp);
                    if (revive_combo && !app.revive_combo_latch)
                        app.engine->request_input_recovery();
                    app.revive_combo_latch = revive_combo;
                } else if (stream_state == stream::EngineState::Stopped) {
                    // The server ended the session (stream stopped on the
                    // console, console switched off). Nothing to retry and
                    // nothing to show: go straight back to the library.
                    app.engine->stop();
                    app.scene = Scene::Library;
                } else if (stream_state == stream::EngineState::Failed) {
                    if (input.b) {
                        app.engine->stop();
                        app.scene = Scene::Library;
                    }
                    // Retry only once deko3d has handed the display back
                    // (the block below runs later this same iteration): a
                    // launch_stream while deko is still active gets its
                    // fresh engine stop()ed by that very hand-off.
                    if (input.a && !app.deko_active)
                        launch_stream(app, app.launching_home);
                } else if (input.b) {  // cancel while connecting
                    app.engine->stop();
                    app.scene = Scene::Library;
                } else {
                    app.loading.turn(
                        (input.right || input.r || input.swipe_cols > 0) -
                        (input.left || input.l || input.swipe_cols < 0));
                    const SDL_Point at = {input.touch_x, input.touch_y};
                    if (input.touch && app.loading.on_panel(at.x, at.y))
                        app.loading.turn(1);
                }
                break;
            }
#else
            case Scene::Stream:
                app.scene = Scene::Library;
                break;
#endif

            case Scene::Fatal:
                if (input.zl) {  // enable Region bypass, then X to retry
                    open_settings(app, Scene::Fatal);
                    break;
                }
                if (input.x) {
                    app.scene = Scene::LoadingLibrary;
                    start_library_load(app, true);
                }
                if (input.minus) {
                    app.auth->logout();
                    app.scene = Scene::SignIn;
                    start_signin(app);
                }
                if (input.plus || input.b) running = false;
                break;
        }

#ifdef GNX_NATIVE_STREAM
        {
            const stream::EngineState now = app.engine->state();
            const bool in_stream = app.scene == Scene::Stream;
            // From pressing Play on: the queue can be long too.
            keep_awake(in_stream && now != stream::EngineState::Failed &&
                       now != stream::EngineState::Stopped);
            const bool playing = in_stream && !app.launching_home &&
                                 now == stream::EngineState::Streaming;
            app.play_log.tick(playing ? app.launch_game.title_id : "",
                              SDL_GetTicks64(), std::time(nullptr));
        }

        // Hand the single Switch display between SDL (menus/status) and deko3d
        // (zero-copy video). We switch to deko3d once the first frame is ready
        // and switch back when the streaming phase ends.
        bool want_deko =
            app.scene == Scene::Stream &&
            app.engine->state() == stream::EngineState::Streaming;
        if (!want_deko && app.menu.since) {
            end_play(app);
            app.menu.since = 0;
        }
        // A game that is not connecting has the app's own colours: a light
        // style's dark text could not be read over the video.
        static bool plain = false;
        {
            const stream::EngineState now = app.engine->state();
            const bool over_video = app.scene == Scene::Stream &&
                                    (now == stream::EngineState::Streaming ||
                                     now == stream::EngineState::Failed ||
                                     now == stream::EngineState::Stopped);
            if (want_deko && !app.deko_active) {
                note_load_time(app);
                // Gone into black, which is what the video comes out of. Not
                // again if the display could not be handed over.
                const int steps = app.load_shown ? 10 : 0;
                app.load_shown = false;
                for (int step = 1; step <= steps; ++step) {
                    app.covers->pump();
                    app.gfx.begin_frame();
                    draw_connecting(app, stream_status(app.engine->status()),
                                    kLoadingSteps - 1, -1, 0.016f,
                                    step / 10.0f);
                    app.gfx.end_frame();
                }
            }
            if (plain != over_video) {
                plain = over_video;
                if (plain) {
                    // What goes around the game has the style's colours.
                    app.menu.style = gfx::palette;
                    app.menu.changed = true;
                    Skin::plain_palette();
                }
                else app.skin.refresh_palette();
            }
        }
        if (want_deko && !app.deko_active) {
            drop_preview(app);
            app.covers->drop_textures();  // textures die with the renderer
            app.skin.drop_textures();
            app.gfx.suspend();
            if (app.engine->begin_deko_output()) {
                app.deko_active = true;
            } else {
                app.gfx.resume();  // deko3d unavailable -> stay on SDL
            }
        }
        if (!want_deko && app.deko_active) {
            // Quiesce the engine BEFORE releasing the display. Manual exit
            // already stops it first, but when the engine leaves Streaming on
            // its own (server kick, stall watchdog, lost connection) we used
            // to get here with the decode thread still feeding NVDEC while
            // the swapchain and surface mappings were torn down under it --
            // the display hand-off then races a live decoder, and a fatal in
            // that window panics the OS error reporter itself (#33). stop()
            // is idempotent and preserves the Failed state, so the error
            // screen and A-to-retry behave as before.
            const stream::EngineState ended = app.engine->state();
            if (ended != stream::EngineState::Streaming) app.engine->stop();
            // Ended since this turn of the loop looked at it: stop() leaves
            // nothing of that to be seen in the next one.
            if (ended == stream::EngineState::Stopped &&
                app.scene == Scene::Stream)
                app.scene = Scene::Library;
            app.engine->end_deko_output();  // release the swapchain first
            app.gfx.resume();
            app.deko_active = false;
#ifdef __SWITCH__
            app.rumble.stop();  // motors off when the stream ends
#endif
        }
        if (app.deko_active) {
            // pump_video decodes everything queued and presents the freshest
            // frame on its own ~60 Hz software clock (it does NOT block on the
            // GPU/vsync -- deko3d's waitIdle only waits for the GPU, and blocking
            // on acquireImage instead crashed). So this loop must run fast and
            // yield 1 ms per spin, or it busy-waits at 100% CPU. Presentation
            // pacing lives entirely in pump_video, decoupled from this loop rate.
            app.engine->pump_video();
            // Pace input at ~125 Hz. The loop spins far faster than the video
            // rate; sending a gamepad packet every spin floods the SCTP input
            // channel ("sctp sendv error 11").
            Uint32 now = SDL_GetTicks();
            if (now - app.last_input_ms >= 8) {
                send_input(app, joystick);
                apply_rumble(app);
                app.last_input_ms = now;
            }
            SDL_Delay(1);  // yield between spins; present cadence is timer-driven
            continue;      // deko3d owns the frame; no SDL pass this iteration
        }
#endif

        if (app.cursor != nav_cursor || app.tab != nav_tab ||
            app.console_cursor != nav_console ||
            app.settings_cursor != nav_settings ||
            app.buttons_cursor != nav_buttons ||
            app.filter_row * 1000 + app.filter_option != nav_filter ||
            app.skin.panel_cursor() != nav_panel)
            app.ui_sound.play(1.0f);

        app.covers->pump();
        // A resolved name can change what the query matches, so re-filter.
        if (app.names->pump(app.games)) apply_filter(app);
        const Uint32 frame_at = SDL_GetTicks();
        const float dt = std::min(0.1f, (frame_at - app.last_frame) / 1000.0f);
        app.last_frame = frame_at;
        app.frame_time = dt;
        if (app.scene != Scene::Settings) drop_preview(app);
        app.gfx.begin_frame();
        app.row_hits.clear();
        switch (app.scene) {
            case Scene::Splash: draw_splash(app); break;
            case Scene::SignIn: draw_signin(app); break;
            case Scene::LoadingLibrary: draw_loading(app); break;
            case Scene::Library:
                draw_library(app, dt);
                if (!app.resume_id.empty()) draw_resume(app);
                break;
            case Scene::Styles:
                draw_library(app, dt);
                app.hint_hits.clear();
                app.skin.draw_styles(app.gfx);
                break;
            case Scene::Look:
                draw_library(app, dt);
                app.hint_hits.clear();
                app.skin.draw_look(app.gfx);
                break;
            case Scene::Filters: draw_filters(app); break;
            case Scene::Detail: draw_detail(app); break;
            case Scene::SourcePicker: draw_source_picker(app); break;
            case Scene::Settings: draw_settings(app); break;
            case Scene::Buttons: draw_buttons(app); break;
            case Scene::Accounts: draw_accounts(app); break;
            case Scene::Servers: draw_servers(app); break;
            case Scene::Stream:
#ifdef GNX_NATIVE_STREAM
                draw_stream(app, joystick);
#endif
                break;
            case Scene::Fatal: draw_fatal(app); break;
        }
        // Only over the library: elsewhere it would cover what it says.
        if ((app.scene == Scene::Library && app.resume_id.empty()) ||
            app.scene == Scene::Styles || app.scene == Scene::Look)
            app.skin.draw_notice(app.gfx, dt);
        draw_pointer(app);
        app.gfx.end_frame();
    }

    // Exit breadcrumbs: if the screen goes black on exit, this file shows the
    // last step reached (hang) or "done" (clean exit -> black is the title-
    // takeover launch artifact, press HOME).
    auto breadcrumb = [](const char* step) {
#ifdef __SWITCH__
        FILE* f = std::fopen(data_path("exit-log.txt").c_str(), "a");
        if (f) { std::fprintf(f, "%s\n", step); std::fclose(f); }
#else
        (void)step;
#endif
    };
    breadcrumb("--- exit begin");

    keep_awake(false);
    app.play_log.tick("", SDL_GetTicks64(), std::time(nullptr));
    if (app.signin_state == 0) app.signin_state = 4;
    app.abort_http = true;  // unblock any in-flight worker HTTP call
    join_worker(app);
    app.cloud.reset();
    breadcrumb("workers joined");

#ifdef GNX_NATIVE_STREAM
    app.capturer.reset();  // what it was saving is finished first
    app.companion.reset();
    breadcrumb("companions stopped");
    app.engine.reset();
    app.layer.reset();  // its fonts are the console's: before plExit()
    breadcrumb("engine stopped");
    // Stops usrsctp's service threads. They are not ours to join, and if they
    // are still alive when hbloader unmaps the NRO the process crashes on the
    // way back to the menu.
    stream::Engine::global_shutdown();
    breadcrumb("webrtc shut down");
#endif
    app.pointer.shutdown();
    std::remove(data_path("pointer-starting").c_str());
    breadcrumb("pointer stopped");
    drop_preview(app);
    app.covers.reset();
    app.skin.drop_textures();
    app.names.reset();
    app.store_pages.reset();
    app.updates.reset();
    breadcrumb("covers stopped");
    // Every libcurl handle has to be gone before socketExit(). A handle keeps
    // its TLS connections open in its own cache, and socketExit() closes bsd:u
    // and unmaps the socket transfer memory those live sockets are still using
    // -- that is the black screen on the way out. The engine and the cover
    // downloader own handles too, hence the order here; auth's handle survived
    // until App's destructor, which runs after the services are already gone.
    app.auth.reset();
    Http::global_cleanup();
    breadcrumb("network released");
    app.gfx.shutdown();
    breadcrumb("gfx shut down");
#ifdef __SWITCH__
    // One breadcrumb per service: a black screen on exit hangs somewhere in
    // here, and "gfx shut down" alone doesn't say which call never returned.
#ifndef __SWITCH2__
    romfsExit();
    breadcrumb("romfs exit");
#endif
    if (install_downloaded(own_nro)) breadcrumb("new version installed");
    plExit();
    breadcrumb("pl exit");
    socketExit();
    breadcrumb("socket exit");
#endif
    breadcrumb("done");
    return 0;
}
