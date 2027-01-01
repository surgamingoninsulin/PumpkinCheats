// PumpkinCheats - god mode, fly, noclip and speed for Pumpkin Days (PumpkinLoader C++ mod).
//
// Hotkeys (cheats.ini, defaults): F6 god, F7 fly, F8 noclip, F9 speed,
// Space / Left Ctrl = up / down while flying.
// Console commands: god, fly, noclip, speed [multiplier], give <item> [amount], money <amount>, items [text]
//
// How it works (all through the PumpkinLoader API, no game files changed):
//  - finds the local player with GameplayStatics:GetPlayerController(0) -> Controller:K2_GetPawn
//  - fly / noclip: CharacterMovementComponent:SetMovementMode(Flying) every tick while on,
//    noclip also Actor:SetActorEnableCollision(false)
//  - god: keeps Main_Character.Stamina at the highest value seen, bCanBeDamaged = false
//  - speed: multiplies CharacterMovementComponent.MaxWalkSpeed (follows the game's own changes)
//  - give: Main_Character_PC:PickupItemByName (the game's own pickup: stacking, full bag)
//  - money: Main_Character_PC:AddCoinsOnServer / GetCoins
//  - items: the row names of the game's item table (DataTableFunctionLibrary:GetDataTableRowNames)
#include <PumpkinLoader/PumpkinLoader.h>

#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
const PL_API* api = nullptr;
constexpr const char* kName = "PumpkinCheats";

// Engine movement modes (UE 4.10 EMovementMode)
constexpr uint8_t MOVE_Walking = 1, MOVE_Falling = 3, MOVE_Flying = 5;

struct Config {
    int god = VK_F6, fly = VK_F7, noclip = VK_F8, speed = VK_F9;
    int up = VK_SPACE, down = VK_LCONTROL;
    float speedMult = 2.5f, flySpeed = 1500.0f;
} cfg;

bool g_god = false, g_fly = false, g_noclip = false, g_speed = false;
bool g_restoreMove = false;  // fly/noclip just turned off: put the character back on its feet

// Cached objects (looked up once)
PL_Object* g_pcClass = nullptr;         // BP_Main_Character_PC_C
PL_Object* g_statics = nullptr;         // Default__GameplayStatics
PL_Object* g_fnGetPC = nullptr;         // GameplayStatics:GetPlayerController
PL_Object* g_fnGetPawn = nullptr;       // Controller:K2_GetPawn
PL_Object* g_fnSetMode = nullptr;       // CharacterMovementComponent:SetMovementMode
PL_Object* g_fnCollision = nullptr;     // Actor:SetActorEnableCollision
PL_Object* g_fnAddInput = nullptr;      // Pawn:AddMovementInput

// The world context object: any live player controller. Validated through its object index.
PL_Object* g_ctx = nullptr;
int32_t g_ctxIndex = -1;
float g_searchTimer = 0.0f;

// Speed tracking
float g_baseWalk = 0.0f, g_lastSetWalk = -1.0f;
float g_baseFly = 0.0f, g_baseBrakeFly = 0.0f;
float g_maxStamina = 0.0f;

void Logf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    api->Log(kName, buf);
}

void Say(const char* text) {
    Logf("%s", text);
    std::string line = std::string("[Cheats] ") + text;
    api->ChatPrint(line.c_str());
}

// ---- small reflection helpers ----
int32_t IndexOf(PL_Object* o) { return *reinterpret_cast<int32_t*>(reinterpret_cast<char*>(o) + 0x0C); }

// Property lookup cached per (class, name): offsets never change for a class.
const PL_PropertyInfo* Prop(PL_Object* obj, const char* name) {
    static std::unordered_map<std::string, PL_PropertyInfo> cache;
    static std::unordered_map<std::string, bool> missing;
    if (!obj) return nullptr;
    char key[160];
    snprintf(key, sizeof key, "%p|%s", static_cast<void*>(api->GetClass(obj)), name);
    if (auto it = cache.find(key); it != cache.end()) return &it->second;
    if (missing.count(key)) return nullptr;
    PL_PropertyInfo info;
    if (api->GetPropertyInfo(obj, name, &info) != 0) {
        missing[key] = true;
        return nullptr;
    }
    return &(cache[key] = info);
}

template <class T>
T* Field(PL_Object* obj, const char* name) {
    const PL_PropertyInfo* info = Prop(obj, name);
    return info ? reinterpret_cast<T*>(reinterpret_cast<char*>(obj) + info->offset) : nullptr;
}

bool SetBoolField(PL_Object* obj, const char* name, bool value) {
    const PL_PropertyInfo* pi = Prop(obj, name);
    if (!pi) return false;
    const PL_PropertyInfo& info = *pi;
    uint8_t* p = reinterpret_cast<uint8_t*>(obj) + info.offset;
    uint8_t mask = info.boolMask ? info.boolMask : 0xFF;
    *p = value ? static_cast<uint8_t>(*p | mask) : static_cast<uint8_t>(*p & ~mask);
    return true;
}

// Params block with named fields
struct Params {
    PL_Object* fn;
    char buf[256] = {};
    explicit Params(PL_Object* f) : fn(f) {}
    template <class T>
    void Set(const char* name, T v) {
        int off = api->GetParamOffset(fn, name);
        if (off >= 0 && off + static_cast<int>(sizeof(T)) <= static_cast<int>(sizeof buf)) memcpy(buf + off, &v, sizeof v);
    }
    template <class T>
    T Get(const char* name) {
        T v{};
        int off = api->GetParamOffset(fn, name);
        if (off >= 0 && off + static_cast<int>(sizeof(T)) <= static_cast<int>(sizeof buf)) memcpy(&v, buf + off, sizeof v);
        return v;
    }
    void Call(PL_Object* obj) { api->CallFunction(obj, fn, buf); }
};

bool Resolve() {
    if (g_fnAddInput) return true;
    g_pcClass = api->FindObject("/Game/Blueprints/Main_Character/BP_Main_Character_PC.BP_Main_Character_PC_C");
    g_statics = api->FindObject("/Script/Engine.Default__GameplayStatics");
    g_fnGetPC = api->FindObject("/Script/Engine.GameplayStatics:GetPlayerController");
    g_fnGetPawn = api->FindObject("/Script/Engine.Controller:K2_GetPawn");
    g_fnSetMode = api->FindObject("/Script/Engine.CharacterMovementComponent:SetMovementMode");
    g_fnCollision = api->FindObject("/Script/Engine.Actor:SetActorEnableCollision");
    PL_Object* addInput = api->FindObject("/Script/Engine.Pawn:AddMovementInput");
    if (!g_pcClass || !g_statics || !g_fnGetPC || !g_fnGetPawn || !g_fnSetMode || !g_fnCollision || !addInput) return false;
    g_fnAddInput = addInput;
    Logf("engine functions found");
    return true;
}

bool CtxValid() { return g_ctx && g_ctxIndex >= 0 && api->ObjectAt(g_ctxIndex) == g_ctx && api->GetClass(g_ctx) == g_pcClass; }

// Finds a live (non-default) player controller to use as world context. Throttled.
void FindContext(float dt) {
    if (CtxValid()) return;
    g_ctx = nullptr;
    g_searchTimer -= dt;
    if (g_searchTimer > 0.0f) return;
    g_searchTimer = 1.0f;
    const int32_t n = api->ObjectCount();
    for (int32_t i = 0; i < n; ++i) {
        PL_Object* o = api->ObjectAt(i);
        if (!o || api->GetClass(o) != g_pcClass) continue;
        char name[128];
        api->GetName(o, name, sizeof name);
        if (strncmp(name, "Default__", 9) == 0) continue;
        g_ctx = o;
        g_ctxIndex = i;
        return;
    }
}

// Local player's character, or null (main menu, loading, ...)
PL_Object* LocalCharacter() {
    if (!CtxValid()) return nullptr;
    Params gp(g_fnGetPC);
    gp.Set<PL_Object*>("WorldContextObject", g_ctx);
    gp.Set<int32_t>("PlayerIndex", 0);
    gp.Call(g_statics);
    PL_Object* pc = gp.Get<PL_Object*>("ReturnValue");
    if (!pc) return nullptr;
    // Prefer the real local controller as the context from now on
    if (pc != g_ctx && api->GetClass(pc) == g_pcClass) {
        g_ctx = pc;
        g_ctxIndex = IndexOf(pc);
    }
    Params pp(g_fnGetPawn);
    pp.Call(pc);
    return pp.Get<PL_Object*>("ReturnValue");
}

PL_Object* Movement(PL_Object* ch) {
    PL_Object** p = Field<PL_Object*>(ch, "CharacterMovement");
    return p ? *p : nullptr;
}

void SetMode(PL_Object* move, uint8_t mode) {
    Params p(g_fnSetMode);
    p.Set<uint8_t>("NewMovementMode", mode);
    p.Set<uint8_t>("NewCustomMode", 0);
    p.Call(move);
}

void SetCollision(PL_Object* ch, bool on) {
    Params p(g_fnCollision);
    p.Set<bool>("bNewActorEnableCollision", on);
    p.Call(ch);
}

void AddInput(PL_Object* ch, float z) {
    struct Vec { float x, y, z; };
    Params p(g_fnAddInput);
    p.Set<Vec>("WorldDirection", Vec{0.0f, 0.0f, 1.0f});
    p.Set<float>("ScaleValue", z);
    p.Set<bool>("bForce", true);
    p.Call(ch);
}

// Key went down since the last check (edge detection), only while the game window is in front.
bool GameFocused() {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == GetConsoleWindow()) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

bool Pressed(int vk) {
    static bool down[256] = {};
    if (vk <= 0 || vk > 255) return false;
    bool now = (GetAsyncKeyState(vk) & 0x8000) != 0;
    bool edge = now && !down[vk];
    down[vk] = now;
    return edge;
}

bool Held(int vk) { return vk > 0 && vk < 256 && (GetAsyncKeyState(vk) & 0x8000) != 0; }

// ---- toggles ----
void ToggleGod() {
    g_god = !g_god;
    Say(g_god ? "God mode ON (stamina stays full, no damage)" : "God mode OFF");
}
void ToggleFly() {
    g_fly = !g_fly;
    if (!g_fly && !g_noclip) g_restoreMove = true;
    Say(g_fly ? "Fly ON (Space up, Ctrl down)" : "Fly OFF");
}
void ToggleNoclip() {
    g_noclip = !g_noclip;
    g_restoreMove = true;
    Say(g_noclip ? "Noclip ON (fly through everything)" : "Noclip OFF");
}
void ToggleSpeed() {
    g_speed = !g_speed;
    char line[96];
    snprintf(line, sizeof line, g_speed ? "Speed ON (x%.1f)" : "Speed OFF", cfg.speedMult);
    Say(line);
}

void ApplyCheats(PL_Object* ch) {
    PL_Object* move = Movement(ch);
    if (!move) return;
    uint8_t* mode = Field<uint8_t>(move, "MovementMode");
    float* walk = Field<float>(move, "MaxWalkSpeed");
    float* flySpeed = Field<float>(move, "MaxFlySpeed");
    float* brakeFly = Field<float>(move, "BrakingDecelerationFlying");

    // --- fly / noclip ---
    const bool flying = g_fly || g_noclip;
    if (flying) {
        if (flySpeed && g_baseFly == 0.0f) {
            g_baseFly = *flySpeed;
            if (brakeFly) g_baseBrakeFly = *brakeFly;
        }
        if (mode && *mode != MOVE_Flying) SetMode(move, MOVE_Flying);
        if (flySpeed) *flySpeed = cfg.flySpeed;
        if (brakeFly) *brakeFly = 4096.0f;  // stop quickly when keys are released
        if (GameFocused()) {
            if (Held(cfg.up)) AddInput(ch, 1.0f);
            if (Held(cfg.down)) AddInput(ch, -1.0f);
        }
    }
    if (g_restoreMove) {
        g_restoreMove = false;
        SetCollision(ch, !g_noclip);
        if (g_noclip) {
            if (mode && *mode != MOVE_Flying) SetMode(move, MOVE_Flying);
        } else if (!g_fly) {
            if (flySpeed && g_baseFly > 0.0f) *flySpeed = g_baseFly;
            if (brakeFly) *brakeFly = g_baseBrakeFly;
            g_baseFly = 0.0f;
            SetMode(move, MOVE_Falling);  // drops to the ground, then walks
        }
    }

    // --- god ---
    if (float* st = Field<float>(ch, "Stamina")) {
        if (*st > g_maxStamina) g_maxStamina = *st;
        if (g_god && *st < g_maxStamina) *st = g_maxStamina;
    }
    SetBoolField(ch, "bCanBeDamaged", !g_god);

    // --- speed (follows the game's own speed changes, never stacks) ---
    if (walk) {
        if (*walk != g_lastSetWalk) g_baseWalk = *walk;  // the game changed it (or first time)
        float want = g_speed ? g_baseWalk * cfg.speedMult : g_baseWalk;
        if (*walk != want) *walk = want;
        g_lastSetWalk = *walk;
    }
    (void)MOVE_Walking;
}

void OnTick(void*, float dt) {
    if (!Resolve()) return;
    if (GameFocused()) {
        if (Pressed(cfg.god)) ToggleGod();
        if (Pressed(cfg.fly)) ToggleFly();
        if (Pressed(cfg.noclip)) ToggleNoclip();
        if (Pressed(cfg.speed)) ToggleSpeed();
    }
    FindContext(dt);
    PL_Object* ch = LocalCharacter();
    if (!ch) {
        g_lastSetWalk = -1.0f;  // new character after loading: re-read its speed
        return;
    }
    ApplyCheats(ch);
}

// ---- give items / money ----
struct FNameRaw { int32_t index, number; };
struct FStr { const wchar_t* data; int32_t num, max; };
template <class T> struct TArr { T* data; int32_t num, max; };

PL_Object* Fn(const char* path) { return api->FindObject(path); }

std::string ToLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
    return s;
}

FNameRaw ToName(const std::string& text) {
    std::wstring w(text.begin(), text.end());
    Params c(Fn("/Script/Engine.KismetStringLibrary:Conv_StringToName"));
    c.Set<FStr>("InString", FStr{w.c_str(), static_cast<int32_t>(w.size() + 1), static_cast<int32_t>(w.size() + 1)});
    c.Call(Fn("/Script/Engine.Default__KismetStringLibrary"));
    return c.Get<FNameRaw>("ReturnValue");
}

std::string NameText(FNameRaw n) {
    Params c(Fn("/Script/Engine.KismetStringLibrary:Conv_NameToString"));
    c.Set<FNameRaw>("InName", n);
    c.Call(Fn("/Script/Engine.Default__KismetStringLibrary"));
    FStr r = c.Get<FStr>("ReturnValue");  // engine memory; a few bytes per item, read once and cached below
    std::string out;
    for (int i = 0; r.data && i < r.num && r.data[i]; ++i) out += static_cast<char>(r.data[i] < 128 ? r.data[i] : '?');
    return out;
}

// Every row name of the game's item table (read once).
const std::vector<std::string>& ItemNames() {
    static std::vector<std::string> names;
    if (!names.empty()) return names;
    PL_Object* table = api->FindObject("/Game/Blueprints/Data_Tables/Inventory_Items_Data.Inventory_Items_Data");
    PL_Object* fn = Fn("/Script/Engine.DataTableFunctionLibrary:GetDataTableRowNames");
    if (!table || !fn) return names;
    Params c(fn);
    c.Set<PL_Object*>("Table", table);
    c.Call(Fn("/Script/Engine.Default__DataTableFunctionLibrary"));
    TArr<FNameRaw> rows = c.Get<TArr<FNameRaw>>("OutRowNames");
    for (int i = 0; rows.data && i < rows.num; ++i) names.push_back(NameText(rows.data[i]));
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return ToLower(a) < ToLower(b); });
    return names;
}

// The item the player means: an exact name (any case), or the only name that contains the text.
std::string FindItem(const std::string& text, std::vector<std::string>& matches) {
    const std::string want = ToLower(text);
    for (const auto& n : ItemNames())
        if (ToLower(n) == want) return n;
    for (const auto& n : ItemNames())
        if (ToLower(n).find(want) != std::string::npos) matches.push_back(n);
    return matches.size() == 1 ? matches[0] : std::string();
}

PL_Object* Player() {
    if (!Resolve() || !LocalCharacter()) return nullptr;  // LocalCharacter also picks the real controller
    return g_ctx;
}

int Coins(PL_Object* pc) {
    Params c(Fn("/Script/PumpkinOnline.Main_Character_PC:GetCoins"));
    if (!c.fn) return -1;
    c.Call(pc);
    return c.Get<int32_t>("ReturnValue");
}

void CmdGive(void*, const char* args) {
    char item[128] = {};
    int amount = 1;
    if (!args || sscanf(args, "%127s %d", item, &amount) < 1) return Say("Use: give <item> [amount]   (items <text> lists item names)");
    PL_Object* pc = Player();
    if (!pc) return Say("Load a save first.");
    if (ItemNames().empty()) return Say("The game's item list was not found.");
    std::vector<std::string> matches;
    std::string name = FindItem(item, matches);
    if (name.empty()) {
        if (matches.empty()) return Say((std::string("No item called '") + item + "'. Try: items " + item).c_str());
        std::string line = std::to_string(matches.size()) + " items match '" + item + "':";
        for (size_t i = 0; i < matches.size() && i < 8; ++i) line += " " + matches[i];
        if (matches.size() > 8) line += " ...";
        return Say(line.c_str());
    }
    amount = std::clamp(amount, 1, 999);
    Params c(Fn("/Script/PumpkinOnline.Main_Character_PC:PickupItemByName"));
    if (!c.fn) return Say("The game's pickup function was not found.");
    c.Set<FNameRaw>("Item", ToName(name));
    c.Set<int32_t>("Amount", amount);
    c.Call(pc);
    const int given = amount - std::max(0, c.Get<int32_t>("AmountNotPickedUp"));
    std::string line = given <= 0 ? "No room in your bag for " + name + "."
                     : "Gave " + std::to_string(given) + " x " + name + (given < amount ? " (the bag is full)" : "");
    Say(line.c_str());
}

void CmdMoney(void*, const char* args) {
    PL_Object* pc = Player();
    if (!pc) return Say("Load a save first.");
    const int amount = args ? atoi(args) : 0;
    Params c(Fn("/Script/PumpkinOnline.Main_Character_PC:AddCoinsOnServer"));
    if (amount != 0 && c.fn) {
        c.Set<int32_t>("Add", amount);
        c.Call(pc);
    }
    std::string line = amount == 0 ? "You have " + std::to_string(Coins(pc)) + " coins. Use: money <amount> (negative takes coins)"
                                   : std::string(amount > 0 ? "Added " : "Took ") + std::to_string(abs(amount)) + " coins: you have " +
                                         std::to_string(Coins(pc)) + " now";
    Say(line.c_str());
}

void CmdItems(void*, const char* args) {
    if (!Player()) return Say("Load a save first.");
    const std::string want = ToLower(args ? args : "");
    std::string line;
    int n = 0;
    for (const auto& name : ItemNames())
        if (want.empty() || ToLower(name).find(want) != std::string::npos) {
            line += (n ? ", " : "") + name;
            ++n;
        }
    Logf("items%s%s (%d): %s", want.empty() ? "" : " matching ", want.c_str(), n, line.c_str());  // full list in the console/log
    std::string chat = std::to_string(n) + " items" + (want.empty() ? "" : " match '" + want + "'") + (n ? ": " + line.substr(0, 300) : "");
    if (line.size() > 300) chat += " ... (the full list is in the console)";
    Say(chat.c_str());
}

// ---- console commands ----
void CmdGod(void*, const char*) { ToggleGod(); }
void CmdFly(void*, const char*) { ToggleFly(); }
void CmdNoclip(void*, const char*) { ToggleNoclip(); }
void CmdSpeed(void*, const char* args) {
    float v = args ? static_cast<float>(atof(args)) : 0.0f;
    if (v > 0.0f) {
        cfg.speedMult = v;
        if (!g_speed) ToggleSpeed();
        else {
            char line[64];
            snprintf(line, sizeof line, "Speed x%.1f", v);
            Say(line);
        }
    } else {
        ToggleSpeed();
    }
}

int ReadKey(const char* ini, const char* key, int def) {
    char buf[64];
    GetPrivateProfileStringA("Keys", key, "", buf, sizeof buf, ini);
    if (!buf[0]) return def;
    return static_cast<int>(strtol(buf, nullptr, 0));
}
float ReadFloat(const char* ini, const char* key, float def) {
    char buf[64];
    GetPrivateProfileStringA("Settings", key, "", buf, sizeof buf, ini);
    return buf[0] ? static_cast<float>(atof(buf)) : def;
}
}  // namespace

extern "C" __declspec(dllexport) int PL_ModInit(const PL_API* a, const char* modDir) {
    api = a;
    if (api->version < 3) return 1;  // needs ChatPrint + console commands
    std::string ini = std::string(modDir) + "\\cheats.ini";
    cfg.god = ReadKey(ini.c_str(), "God", cfg.god);
    cfg.fly = ReadKey(ini.c_str(), "Fly", cfg.fly);
    cfg.noclip = ReadKey(ini.c_str(), "Noclip", cfg.noclip);
    cfg.speed = ReadKey(ini.c_str(), "Speed", cfg.speed);
    cfg.up = ReadKey(ini.c_str(), "FlyUp", cfg.up);
    cfg.down = ReadKey(ini.c_str(), "FlyDown", cfg.down);
    cfg.speedMult = ReadFloat(ini.c_str(), "SpeedMultiplier", cfg.speedMult);
    cfg.flySpeed = ReadFloat(ini.c_str(), "FlySpeed", cfg.flySpeed);

    api->AddConsoleCommand(kName, "god", "toggle god mode (stamina stays full, no damage)", CmdGod, nullptr);
    api->AddConsoleCommand(kName, "fly", "toggle flying (Space up, Ctrl down)", CmdFly, nullptr);
    api->AddConsoleCommand(kName, "noclip", "toggle noclip (fly through walls)", CmdNoclip, nullptr);
    api->AddConsoleCommand(kName, "speed", "toggle fast walking, or 'speed 3' to set the multiplier", CmdSpeed, nullptr);
    api->AddConsoleCommand(kName, "give", "give <item> [amount]: put items in your bag", CmdGive, nullptr);
    api->AddConsoleCommand(kName, "money", "money <amount>: add coins (negative takes them)", CmdMoney, nullptr);
    api->AddConsoleCommand(kName, "items", "items [text]: list item names for give", CmdItems, nullptr);
    api->OnTick(OnTick, nullptr);
    Logf("ready: F6 god, F7 fly, F8 noclip, F9 speed (keys in cheats.ini)");
    return 0;
}
