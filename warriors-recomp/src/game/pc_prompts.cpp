// PC prompt pass: rewrites the game's gamepad wording and button tags to the
// keyboard + mouse controls at draw/measure time. The Lua/localization data on
// disc stays untouched; rewritten strings live in guest system memory copies.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "app/app.h"
#include "common/pc_context.h"
#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "state/exec.h"
#include "state/gamestate.h"
#include "xdk/hle.h"

using namespace kernel;

namespace {

constexpr uint32_t kWhole = 0xFFFFFFFFu;
constexpr uint32_t kText = 0x3C;
constexpr uint32_t kTextBack = 0x40;
constexpr uint32_t kShown = 0x34;
constexpr uint32_t kIconSet = 0x13C;
constexpr uint32_t kProportional = 0x04;

enum class Ctrl {
    X, A, B, Y, Start, Back, Black, White, LT, RT, LThumb, RThumb,
    DUp, DDown, DLeft, DRight, MoveUp, MoveDown, MoveLeft, MoveRight,
};

bool Enabled() { return app::Get().keyboard_controls; }

bool TraceOn() {
    static int v = -1;
    if (v < 0) v = std::getenv("XBE_PROMPT_TRACE") ? 1 : 0;
    return v == 1;
}

// Keycap text for the host's verified PC mapping (src/runtime/core/input.cpp).
// Captured gameplay maps A/B to R/E; cursor-free menus map A/B to LMB/RMB.
const char* KeyFor(Ctrl c) {
    const bool captured = input::MouseCaptured();
    switch (c) {
        case Ctrl::X: return "[LMB]";
        case Ctrl::A: return captured ? "[R]" : "[Enter]";
        case Ctrl::B: return captured ? "[E]" : "[Backspace]";
        case Ctrl::Y: return "[Space]";
        case Ctrl::Start: return "[Enter]";
        case Ctrl::Back: return "[Backspace]";
        case Ctrl::Black: return "[F]";
        case Ctrl::White: return "[Q]";
        case Ctrl::LT: return "[Shift]";
        case Ctrl::RT: return "[RMB]";
        case Ctrl::LThumb: return "[C]";
        case Ctrl::RThumb: return "[V]";
        case Ctrl::DUp: return "[Up]";
        case Ctrl::DDown: return "[Down]";
        case Ctrl::DLeft: return "[Left]";
        case Ctrl::DRight: return "[Right]";
        case Ctrl::MoveUp: return "[W]";
        case Ctrl::MoveDown: return "[S]";
        case Ctrl::MoveLeft: return "[A]";
        case Ctrl::MoveRight: return "[D]";
    }
    return "[?]";
}

// Tags 33..55 in the text parser table at VA 0x45A610. The table keeps the
// PS2-era tag names; the Xbox build draws its pad icons from them.
int ControlForTag(uint32_t index) {
    switch (index) {
        case 33: return int(Ctrl::X);       // <S>  square / X
        case 34: return int(Ctrl::B);       // <O>  circle / B
        case 35: return int(Ctrl::Y);       // <T>  triangle / Y
        case 36: return int(Ctrl::Y);       // <ST> action HUD icon
        case 37: return int(Ctrl::A);       // <X>  cross / A
        case 38: return int(Ctrl::Start);   // <START>
        case 39: return int(Ctrl::Back);    // <SELECT>
        case 40: return int(Ctrl::Black);   // <R1>
        case 41: return int(Ctrl::LThumb);  // <R2>
        case 42: return int(Ctrl::RThumb);  // <R3>
        case 43: return int(Ctrl::RT);      // <L1>
        case 44: return int(Ctrl::LT);      // <L2>
        case 45: return int(Ctrl::White);   // <L3>
        case 46: return int(Ctrl::DUp);     // <DU>
        case 47: return int(Ctrl::DDown);   // <DD>
        case 48: return int(Ctrl::DLeft);   // <DL>
        case 49: return int(Ctrl::DRight);  // <DR>
        case 52: return int(Ctrl::MoveDown);   // <SDD>
        case 53: return int(Ctrl::MoveLeft);   // <SDL>
        case 54: return int(Ctrl::MoveRight);  // <SDR>
        case 55: return int(Ctrl::MoveUp);     // <SDU>
    }
    return -1;
}

int ControlForGlyph(uint8_t glyph) {
    switch (glyph) {
        case 0x9F: return int(Ctrl::X);
        case 0x9D: return int(Ctrl::B);
        case 0x96: return int(Ctrl::Y);
        case 0x9E: return int(Ctrl::A);
        case 0x6E: return int(Ctrl::Y);  // <ST> action icon
        case 0x97: return int(Ctrl::Start);
        case 0x93: return int(Ctrl::Back);
        case 0x9C: return int(Ctrl::Black);
        case 0x94: return int(Ctrl::LThumb);
        case 0x92: return int(Ctrl::RThumb);
        case 0xA0: return int(Ctrl::RT);
        case 0x95: return int(Ctrl::LT);
        case 0x91: return int(Ctrl::White);
        case 0x9B: return int(Ctrl::DUp);
        case 0x99: return int(Ctrl::DDown);
        case 0x9A: return int(Ctrl::DLeft);
        case 0x98: return int(Ctrl::DRight);
    }
    return -1;
}

std::string Printable(const std::string& s, size_t max = 260) {
    std::string out;
    out.reserve(std::min<size_t>(s.size(), max));
    for (size_t i = 0; i < s.size() && i < max; i++) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        out.push_back(c >= 0x20 && c < 0x7F ? char(c) : ' ');
    }
    return out;
}

std::mutex g_log_mu;
std::unordered_set<std::string> g_trace_seen;
std::unordered_set<std::string> g_rewrite_seen;
int g_trace_count = 0;
int g_rewrite_count = 0;

void LogTraceRaw(const char* where, uint32_t va, uint32_t len = kWhole) {
    if (!TraceOn() || !va) return;
    std::string text = ReadCString(va, len == kWhole ? 320u : std::min<uint32_t>(len, 320u));
    if (text.empty()) return;
    std::lock_guard lock(g_log_mu);
    if (g_trace_count >= 600) return;
    if (g_trace_seen.insert(std::string(where) + text).second) {
        g_trace_count++;
        LOGR("pc text %s: %s", where, Printable(text).c_str());
    }
}

void LogRewrite(const std::string& from, const std::string& to) {
    std::lock_guard lock(g_log_mu);
    if (g_rewrite_count >= 400) return;
    const std::string key = to;
    if (g_rewrite_seen.insert(key).second) {
        g_rewrite_count++;
        LOGR("pc prompt: '%s' -> '%s'", Printable(from, 240).c_str(), Printable(to, 240).c_str());
    }
}

std::mutex g_cache_mu;
std::unordered_map<std::string, uint32_t> g_copies;
std::unordered_map<std::string, std::string> g_rewrites;

uint32_t CopyToGuest(const std::string& text) {
    std::lock_guard lock(g_cache_mu);
    auto it = g_copies.find(text);
    if (it != g_copies.end()) return it->second;
    const uint32_t va = mem::AllocSystem(uint32_t(text.size() + 1));
    if (!va) return 0;
    std::memcpy(HostPtr(va), text.c_str(), text.size() + 1);
    g_copies.emplace(text, va);
    return va;
}

std::string ToLatin1(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (size_t i = 0; i < utf8.size();) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        if (c < 0x80) {
            out.push_back(char(c));
            i++;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            const uint32_t cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu);
            out.push_back(cp <= 0xFF ? char(cp) : '?');
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            const uint32_t cp = ((c & 0x0Fu) << 12) |
                                ((static_cast<unsigned char>(utf8[i + 1]) & 0x3Fu) << 6) |
                                (static_cast<unsigned char>(utf8[i + 2]) & 0x3Fu);
            out.push_back(cp <= 0xFF ? char(cp) : '?');
            i += 3;
        } else {
            out.push_back('?');
            i++;
        }
    }
    return out;
}

size_t FindCI(const std::string& s, std::string_view needle, size_t start) {
    if (needle.empty() || needle.size() > s.size()) return std::string::npos;
    for (size_t i = start; i + needle.size() <= s.size(); i++) {
        size_t j = 0;
        for (; j < needle.size(); j++) {
            const unsigned char a = static_cast<unsigned char>(s[i + j]);
            const unsigned char b = static_cast<unsigned char>(needle[j]);
            if (std::tolower(a) != std::tolower(b)) break;
        }
        if (j == needle.size()) return i;
    }
    return std::string::npos;
}

bool ReplaceAll(std::string& s, std::string_view from, std::string_view to) {
    if (from.empty()) return false;
    bool any = false;
    size_t pos = s.find(from);
    while (pos != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos = s.find(from, pos + to.size());
        any = true;
    }
    return any;
}

// Case-insensitive replace; when keep_case is set, an upper-case match gets an
// upper-case first letter in the replacement.
bool ReplaceSmart(std::string& s, std::string_view from, std::string_view to, bool keep_case = true) {
    if (from.empty()) return false;
    bool any = false;
    size_t pos = 0;
    while (true) {
        const size_t at = FindCI(s, from, pos);
        if (at == std::string::npos) break;
        std::string rep(to);
        if (keep_case && at < s.size() && std::isupper(static_cast<unsigned char>(s[at])) && !rep.empty() &&
            std::islower(static_cast<unsigned char>(rep[0])))
            rep[0] = char(std::toupper(static_cast<unsigned char>(rep[0])));
        s.replace(at, from.size(), rep);
        pos = at + rep.size();
        any = true;
    }
    return any;
}

bool ReplaceL1(std::string& s, std::string_view from_utf8, std::string_view to_utf8, bool smart = true) {
    const std::string from = ToLatin1(from_utf8);
    const std::string to = ToLatin1(to_utf8);
    if (smart) return ReplaceSmart(s, from, to);
    return ReplaceAll(s, from, to);
}

// Replaces "Click the [format tags] left thumbstick" with "Press C".
void ClickStick(std::string& s, std::string_view stick, std::string_view key) {
    size_t pos = 0;
    while (true) {
        const size_t at = FindCI(s, "click the ", pos);
        if (at == std::string::npos) break;
        size_t i = at + 10;
        while (i < s.size()) {
            if (s[i] == '<') {
                const size_t close = s.find('>', i);
                if (close == std::string::npos) break;
                i = close + 1;
            } else if (s[i] == ' ') {
                i++;
            } else {
                break;
            }
        }
        if (i + stick.size() <= s.size()) {
            bool match = true;
            for (size_t j = 0; j < stick.size(); j++)
                if (std::tolower(static_cast<unsigned char>(s[i + j])) !=
                    std::tolower(static_cast<unsigned char>(stick[j]))) {
                    match = false;
                    break;
                }
            if (match) {
                const std::string rep = (s[at] == 'C' ? "Press " : "press ") + std::string(key);
                s.replace(at, i + stick.size() - at, rep);
                pos = at + rep.size();
                continue;
            }
        }
        pos = at + 10;
    }
}

// Word boundary token replacement: optional all-caps preservation.
void ReplaceToken(std::string& s, std::string_view from, std::string_view to, bool keep_upper = true) {
    if (from.empty()) return;
    size_t pos = 0;
    while (true) {
        const size_t at = FindCI(s, from, pos);
        if (at == std::string::npos) break;
        const bool left_ok = at == 0 || !std::isalnum(static_cast<unsigned char>(s[at - 1]));
        const size_t end = at + from.size();
        const bool right_ok = end >= s.size() || !std::isalnum(static_cast<unsigned char>(s[end]));
        if (!left_ok || !right_ok) {
            pos = at + 1;
            continue;
        }
        std::string rep(to);
        if (keep_upper) {
            bool all_upper = true;
            for (char c : from)
                if (std::islower(static_cast<unsigned char>(c))) all_upper = false;
            if (all_upper)
                for (char& c : rep) c = char(std::toupper(static_cast<unsigned char>(c)));
        }
        s.replace(at, from.size(), rep);
        pos = at + rep.size();
    }
}

void DropButtonAfterTag(std::string& s) {
    static const char* kTags[] = {"<S>", "<O>", "<T>", "<X>", "<ST>", "<START>", "<SELECT>", "<R1>", "<R2>", "<R3>",
                                  "<L1>", "<L2>", "<L3>", "<DU>", "<DD>", "<DL>", "<DR>"};
    for (const char* tag : kTags) {
        const std::string t(tag);
        ReplaceAll(s, t + " button", t);
        ReplaceAll(s, t + " Button", t);
        ReplaceAll(s, t + " BUTTON", t);
        ReplaceSmart(s, "press the " + t, "press " + t);
        ReplaceSmart(s, "press " + t + " button", "press " + t);
        ReplaceSmart(s, "holding down the " + t + " button", "pressing " + t);
        ReplaceSmart(s, "hold down the " + t + " button", "press " + t);
    }
}

// The game injects <COLOR ...> spans around pad words ("The <COLOR..>left thumbstick<COLOR..>
// controls movement."). Match the plain wording without those spans first.
std::string StripColorTags(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '<' && i + 6 <= s.size()) {
            size_t j = i + 1;
            const char* kColor = "color";
            bool match = true;
            for (size_t k = 0; k < 5; k++) {
                if (j + k >= s.size() || std::tolower(static_cast<unsigned char>(s[j + k])) != kColor[k]) {
                    match = false;
                    break;
                }
            }
            if (match && j + 5 < s.size() && (s[j + 5] == ' ' || s[j + 5] == '>')) {
                const size_t close = s.find('>', i);
                if (close != std::string::npos) {
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(s[i++]);
    }
    return out;
}

thread_local bool tl_e_action = false;

// Flash use is D-pad Right (VK_RIGHT in input.cpp). The disc strings splice "right on the
// D-pad"/"right directional button" together with a stale <DL> (left) tag, which showed
// "Press Right Arrow ([Left])". Fix every localized variant before tag substitution.
void FixFlashPrompts(std::string& s) {
    // English
    ReplaceAll(s, "Press right on the D-pad (<DL>) to take Flash and heal yourself.",
               "Press Right Arrow to take Flash and heal yourself.");
    ReplaceAll(s, "Press the  right directional button (<DL>) to take Flash and heal yourself.",
               "Press Right Arrow to take Flash and heal yourself.");
    ReplaceAll(s, "Press the right directional button (<DL>) to take Flash and heal yourself.",
               "Press Right Arrow to take Flash and heal yourself.");
    ReplaceAll(s, "Press the right directional button (<DL>)", "Press Right Arrow");
    ReplaceAll(s, "Press the right directional button to use the flash and heal yourself.",
               "Press Right Arrow to use the flash and heal yourself.");
    ReplaceSmart(s, "Press the Right Arrow", "Press Right Arrow");
    // Spanish
    ReplaceL1(s, "Presionar a la derecha en el mando de dirección¬(<DL>) para tomar flash y curarte.",
              "Presionar la flecha derecha para tomar flash y curarte.");
    ReplaceL1(s, "Presionar a la izquierda en el mando de dirección para usar el flash y curarte.",
              "Presionar la flecha derecha para usar el flash y curarte.");
    ReplaceL1(s, "Presionar a la derecha en el mando de dirección para usar el flash y curarte.",
              "Presionar la flecha derecha para usar el flash y curarte.");
    ReplaceL1(s, "Pulsa el botón de dirección derecho¬(<DL>) para tomar flash y curarte.",
              "Pulsa la flecha derecha para tomar flash y curarte.");
    ReplaceL1(s, "Pulsa el botón de dirección derecho (<DL>) para tomar flash y curarte.",
              "Pulsa la flecha derecha para tomar flash y curarte.");
    ReplaceL1(s, "Pulsa elbotón de dirección derecho para usar la flash y curarte.",
              "Pulsa la flecha derecha para usar el flash y curarte.");
    ReplaceL1(s, "Pulsa el botón de dirección derecho para usar la flash y curarte.",
              "Pulsa la flecha derecha para usar el flash y curarte.");
    ReplaceL1(s, "Has conseguido flash. Pulsa el botón de dirección derecho",
              "Has conseguido flash. Pulsa la flecha derecha");
    ReplaceL1(s, "Has conseguido flash. Pulsa elbotón de dirección derecho",
              "Has conseguido flash. Pulsa la flecha derecha");
    // German
    ReplaceL1(s, "Drücke Rechts auf dem Steuerkreuz (<DL>)", "Drücke die rechte Pfeiltaste");
    ReplaceL1(s, "Drücke Rechts auf dem Steuerkreuz", "Drücke die rechte Pfeiltaste");
    ReplaceL1(s, "Drücke die rechte Richtungstaste (<DL>)", "Drücke die rechte Pfeiltaste");
    ReplaceL1(s, "Drücke die rechte Richtungstaste", "Drücke die rechte Pfeiltaste");
    ReplaceL1(s, "Drücke die Richtungstaste Rechts", "Drücke die rechte Pfeiltaste");
    ReplaceL1(s, "Richtungstaste Rechts", "rechte Pfeiltaste");
    ReplaceL1(s, " (<DL>), um Flash zu nehmen und dich zu heilen.", ", um Flash zu nehmen und dich zu heilen.");
    // French
    ReplaceL1(s, "bouton multidirectionnel à droite (<DL>)", "flèche droite");
    ReplaceL1(s, "bouton multidirectionnel à droite", "flèche droite");
    ReplaceL1(s, "touche directionnelle droite (<DL>)", "flèche droite");
    ReplaceL1(s, "touche directionnelle droite", "flèche droite");
    ReplaceSmart(s, "Appuie sur le flèche droite", "Appuie sur la flèche droite");
    ReplaceL1(s, " (<DL>) pour prendre du Flash et te soigner.", " pour prendre du Flash et te soigner.");
    // Italian
    ReplaceL1(s, "Premi destra sul tasto direzionale (<DL>)", "Premi la freccia destra");
    ReplaceL1(s, "Premi destra sul tasto direzionale", "Premi la freccia destra");
    ReplaceL1(s, "tasto direzionale destra (<DL>)", "freccia destra");
    ReplaceL1(s, "tasto direzionale destra", "freccia destra");
    ReplaceL1(s, "tasto direzionale destro", "freccia destra");
    ReplaceL1(s, "Premi il tasto direzionale destro", "Premi la freccia destra");
    ReplaceL1(s, "Premi il freccia destra", "Premi la freccia destra");
    ReplaceL1(s, " (<DL>) per utilizzare la dose di flash e curarti.", " per utilizzare la dose di flash e curarti.");
    // Safety net: any remaining Flash-use sentence must never show the left key.
    if (FindCI(s, "flash", 0) != std::string::npos || FindCI(s, "curarti", 0) != std::string::npos ||
        FindCI(s, "curarte", 0) != std::string::npos) {
        ReplaceAll(s, " (<DL>)", " ");
        ReplaceAll(s, "¬(<DL>)", " ");
        if (s.find("<DL>") != std::string::npos)
            ReplaceAll(s, "<DL>", "<DR>");
    }
}

// Pickup/steal tutorial lines that still name the Y button (<T>) should name E.
void FixPickupKeys(std::string& s) {
    if (s.find("<T>") == std::string::npos) return;
    static const char* kPhrases[] = {
        "Press <T> to pick up a bottle.",
        "Smash the cabinets and press <T> to grab the items.",
        "Smash the car window and press <T> to start stealing the car radio.",
        "Move over to the bats and press <T> to pick one up.",
        "Tienes que romper los armarios y presionar <T> para coger los objetos.",
        "Rompe los armarios y pulsa <T> para coger los objetos.",
        "Tienes que romper la ventana del coche y presionar <T> para robar la radio.",
        "Rompe la ventana del coche y pulsa <T> para robar la radio.",
        "Presionar <T> sobre el bate para recogerlo.",
        "Ponte sobre el bate y pulsa <T> para recogerlo.",
        "Schlag die Schaukästen ein und drücke <T>, um die Objekte aufzunehmen.",
        "Schlag das Autofenster ein und drücke <T>, um mit dem Stehlen des Radios zu beginnen.",
        "Brise la fenêtre de la voiture et appuie sur <T> pour commencer à démonter l'autoradio.",
        "Avance vers les battes et appuie sur <T> pour en prendre une.",
        "Rompi il finestrino dell'auto e premi <T> per iniziare a rubare l'autoradio.",
    };
    for (const char* p : kPhrases) {
        const std::string phrase(p);
        if (FindCI(s, phrase, 0) != std::string::npos) {
            ReplaceAll(s, "<T>", "[E]");
            return;
        }
    }
}

// Strip every <...> formatting tag (not just <COLOR>) and trim; used to recognize the
// engine's live HUD action labels ("<CENTER>...<ST>... Get Weapon" -> "Get Weapon").
std::string BareActionText(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '<') {
            const size_t close = s.find('>', i + 1);
            if (close != std::string::npos) {
                i = close + 1;
                continue;
            }
        }
        out.push_back(s[i++]);
    }
    std::string trimmed;
    trimmed.reserve(out.size());
    bool space = false;
    for (unsigned char c : out) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0xAC) {
            space = !trimmed.empty();
            continue;
        }
        if (space) {
            trimmed.push_back(' ');
            space = false;
        }
        trimmed.push_back(char(c));
    }
    return trimmed;
}

bool EqualsCI(const std::string& a, const char* b) {
    const size_t n = std::strlen(b);
    if (a.size() != n) return false;
    for (size_t i = 0; i < n; i++)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

bool IsEActionLabelRaw(const std::string& raw) {
    const std::string bare = BareActionText(raw);
    if (bare.empty() || bare.size() > 64) return false;
    static const char* kLabels[] = {
        "Get Weapon", "Swap Weapons", "Steal", "$20 For Flash",
        "Coger arma", "Cambiar armas", "Robar", "20 $ por flash",
        "Waffe nehmen", "Waffen tauschen", "Stehlen", "$20 für Flash",
        "Prendre une arme", "Echanger les armes", "Voler", "20$ pour du Flash",
        "Prendi arma", "Cambia armi", "Ruba", "$20 per flash",
    };
    for (const char* l : kLabels) {
        if (EqualsCI(bare, l)) return true;
        // Non-ASCII localized labels are kept in Latin-1 by GuestString.
        const std::string latin = ToLatin1(l);
        if (bare == latin) return true;
    }
    return false;
}

std::string RewriteCore(std::string s) {
    FixFlashPrompts(s);
    FixPickupKeys(s);
    // --- Full tutorial sentences -------------------------------------------------
    ReplaceAll(s, "The left thumbstick controls movement. Move it to move into the yellow marker.",
               "Use WASD to move. Move into the yellow marker.");
    ReplaceAll(s, "The left analog stick controls movement. Use it to move into the yellow marker.",
               "Use WASD to move. Move into the yellow marker.");
    ReplaceAll(s, "The right thumbstick controls the camera. Move it to look around for the next marker and move into it.",
               "Press F1 to capture the mouse, then move it to look around for the next marker.");
    ReplaceAll(s, "The right analog stick controls the camera. Look around for the next marker and move into it.",
               "Press F1 to capture the mouse, then move it to look around for the next marker.");
    ReplaceSmart(s, "left thumbstick controls movement", "WASD controls movement");
    ReplaceSmart(s, "left analog stick controls movement", "WASD controls movement");
    ReplaceSmart(s, "right thumbstick controls the camera", "use the mouse to look around");
    ReplaceSmart(s, "right analog stick controls the camera", "use the mouse to look around");

    // --- Controller disconnect / no-controller prompts ---------------------------
    // English
    ReplaceAll(s, "A controller has been disconnected from controller port ", "Input device disconnected from player port ");
    ReplaceAll(s, ". Please reconnect a controller to controller port ", ". Reconnect the input device to player port ");
    ReplaceAll(s, "No controllers are connected. Please connect a controller to any controller port and press START to continue.",
               "No input device is connected. Connect a keyboard or controller and press Enter to continue.");
    ReplaceAll(s, "No controllers are connected. Please connect a controller and press the START button to continue.",
               "No input device is connected. Connect a keyboard or controller and press Enter to continue.");
    ReplaceAll(s, " and press START to continue.", " and press Enter to continue.");
    ReplaceAll(s, " and press the START button to continue.", " and press Enter to continue.");
    ReplaceAll(s, "This mode requires 2 players. Please connect another controller to continue.",
               "This mode requires 2 players. Connect a second controller to continue.");
    // German
    ReplaceL1(s, "Ein Controller wurde aus Controller-Anschluss ", "Ein Eingabegerät wurde von Player-Port ");
    ReplaceL1(s, " entfernt. Bitte einen Controller wieder an den Controller-Anschluss ",
              " getrennt. Bitte ein Eingabegerät wieder mit Player-Port ");
    ReplaceL1(s, "Es sind keine Controller angeschlossen. Bitte einen Controller an einen Controller-Anschluss anschließen und START drücken.",
              "Kein Eingabegerät erkannt. Bitte Tastatur oder Controller anschließen und Enter drücken.");
    ReplaceL1(s, "Es sind keine Controller angeschlossen. Bitte einen Controller anschließen und START-Taste drücken, um fortzufahren.",
              "Kein Eingabegerät erkannt. Bitte Tastatur oder Controller anschließen und Enter drücken.");
    ReplaceL1(s, "Für diesen Modus werden zwei Spieler benötigt. Schließe bitte einen weiteren Controller an, um fortzufahren.",
              "Für diesen Modus werden zwei Spieler benötigt. Schließe bitte einen zweiten Controller an, um fortzufahren.");
    // Spanish
    ReplaceL1(s, "Se ha desconectado un controlador del puerto de controlador ", "Dispositivo de entrada desconectado del puerto ");
    ReplaceL1(s, ". Volver a conectar un controlador al puerto de controlador ", ". Vuelve a conectar un dispositivo al puerto ");
    ReplaceL1(s, "Se ha desconectado un mando del puerto de mando ", "Dispositivo de entrada desconectado del puerto ");
    ReplaceL1(s, ". Vuelve a conectar un mando al puerto de mando ", ". Vuelve a conectar un dispositivo al puerto ");
    ReplaceL1(s, "No hay controladores conectados. Volver a conectar un controlador a cualquier puerto de controlador y presionar START para continuar.",
              "No hay dispositivo de entrada conectado. Conecta un teclado o controller y pulsa Enter para continuar.");
    ReplaceL1(s, "No hay mandos conectados. Conecta un mando y pulsa el botón START para continuar.",
              "No hay dispositivo de entrada conectado. Conecta un teclado o controller y pulsa Enter para continuar.");
    ReplaceL1(s, "Este modo requiere 2 jugadores. Conecta otro mando para continuar.",
              "Este modo requiere 2 jugadores. Conecta un segundo mando para continuar.");
    // French
    ReplaceL1(s, "Une manette a été déconnectée du port de manette Nª ", "Périphérique d'entrée déconnecté du port Nª ");
    ReplaceL1(s, "Une manette a été déconnectée du port de manette ", "Périphérique d'entrée déconnecté du port ");
    ReplaceL1(s, ". Pour continuer, reconnecter une manette au port de manette Nª ", ". Pour continuer, reconnecte un périphérique au port Nª ");
    ReplaceL1(s, ". Pour continuer, reconnecter une manette au port de manette ", ". Pour continuer, reconnecte un périphérique au port ");
    ReplaceL1(s, "Pas de manette connectée. Pour continuer, reconnecter une manette à l'un des ports de manette et appuyer sur START.",
              "Aucun périphérique d'entrée connecté. Connecte un clavier ou une manette et appuie sur Entrée pour continuer.");
    ReplaceL1(s, "Pas manette connectée. Pour continuer, reconnecter une manette et appuyer sur la touche START.",
              "Aucun périphérique d'entrée connecté. Connecte un clavier ou une manette et appuie sur Entrée pour continuer.");
    ReplaceL1(s, "Ce mode requiert 2 joueurs. Pour continuer, insérer une autre manette.",
              "Ce mode requiert 2 joueurs. Pour continuer, branche une deuxième manette.");
    // Italian
    ReplaceL1(s, "Un controller è stato scollegato dalla porta del controller ", "Dispositivo di input scollegato dalla porta ");
    ReplaceL1(s, ". Ricollega il controller alla porta del controller ", ". Ricollega il dispositivo alla porta ");
    ReplaceL1(s, "Un controller è stato scollegato dall'ingresso controller ", "Dispositivo di input scollegato dall'ingresso ");
    ReplaceL1(s, ". Ricollegare un controller all'ingresso controller ", ". Ricollegare il dispositivo all'ingresso ");
    ReplaceL1(s, "Nessun controller collegato. Collega un controller a una qualsiasi porta del controller e premi START per continuare.",
              "Nessun dispositivo di input collegato. Collega una tastiera o un controller e premi Invio per continuare.");
    ReplaceL1(s, "Nessun controller connesso. Collegare un controller e premere il tasto START per continuare.",
              "Nessun dispositivo di input collegato. Collegare una tastiera o un controller e premere Invio per continuare.");
    ReplaceL1(s, "Questa modalità richiede 2 giocatori. Inserisci un altro controller per continuare.",
              "Questa modalità richiede 2 giocatori. Collega un secondo controller per continuare.");

    // --- START / BACK prompts -----------------------------------------------------
    // English
    ReplaceAll(s, "PRESS THE START<CR>BUTTON TO JOIN", "PRESS ENTER<CR>TO JOIN");
    ReplaceAll(s, "PRESS START<CR>   TO JOIN", "PRESS ENTER<CR>   TO JOIN");
    ReplaceAll(s, "PRESS THE START BUTTON", "PRESS ENTER");
    ReplaceAll(s, "PRESS START", "PRESS ENTER");
    ReplaceAll(s, "Press the START button", "Press Enter");
    ReplaceAll(s, "press the START button", "press Enter");
    ReplaceAll(s, "Press Start", "Press Enter");
    ReplaceAll(s, "press START", "press Enter");
    ReplaceAll(s, "the START button", "Enter");
    ReplaceAll(s, "START button", "Enter");
    // German
    ReplaceL1(s, "START-TASTE DRÜCKEN", "ENTER DRÜCKEN");
    ReplaceL1(s, "START-TASTE drücken", "Enter drücken");
    ReplaceL1(s, "START-Taste drücken", "Enter drücken");
    ReplaceL1(s, "START drücken", "Enter drücken");
    ReplaceL1(s, "START-TASTE", "ENTER");
    ReplaceL1(s, "START-Taste", "Enter");
    // Spanish
    ReplaceL1(s, "PRESIONAR START", "PULSA ENTER");
    ReplaceL1(s, "Presionar START", "Pulsa Enter");
    ReplaceL1(s, "presionar START", "pulsar Enter");
    ReplaceL1(s, "Pulsa el botón START", "Pulsa Enter");
    ReplaceL1(s, "pulsa el botón START", "pulsa Enter");
    ReplaceL1(s, "Jugador 2 presiona START", "Jugador 2 pulsa Enter");
    ReplaceL1(s, "Jugador 2 pulsa el botón START", "Jugador 2 pulsa Enter");
    ReplaceL1(s, "PULSA EL BOTÓN START", "PULSA ENTER");
    // French
    ReplaceL1(s, "APPUIE SUR LA TOUCHE<CR>   START", "APPUIE SUR<CR>   ENTRÉE");
    ReplaceL1(s, "APPUYER SUR LA TOUCHE START", "APPUYER SUR ENTRÉE");
    ReplaceL1(s, "Appuie sur la touche START", "Appuie sur Entrée");
    ReplaceL1(s, "appuyer sur la touche START", "appuyer sur Entrée");
    ReplaceL1(s, "APPUIE SUR START", "APPUIE SUR ENTRÉE");
    ReplaceL1(s, "Appuie sur START", "Appuie sur Entrée");
    ReplaceL1(s, "appuyer sur START", "appuyer sur Entrée");
    ReplaceL1(s, "APPUYER SUR START", "APPUYER SUR ENTRÉE");
    ReplaceL1(s, "Joueur 2, appuyer sur la touche START", "Joueur 2, appuyer sur Entrée");
    ReplaceL1(s, "Joueur 2, appuyer sur START", "Joueur 2, appuyer sur Entrée");
    // Italian
    ReplaceL1(s, "Premere il tasto START", "Premere Invio");
    ReplaceL1(s, "Premi il tasto START", "Premi Invio");
    ReplaceL1(s, "Premi START", "Premi Invio");
    ReplaceL1(s, "premi START", "premi Invio");
    ReplaceL1(s, "PREMI IL TASTO START", "PREMI INVIO");
    // Remaining all-caps START tokens (Press START<CR>, START DRÜCKEN, ...)
    ReplaceToken(s, "START", "ENTER");
    ReplaceToken(s, "Start", "Enter", false);

    // --- Config labels ------------------------------------------------------------
    if (s == "P1 Controller") s = "P1 Input";
    else if (s == "P2 Controller") s = "P2 Input";
    else if (s == "Controller") s = "Controls";
    else if (s == "SP1 Controller") s = "SP1 Input";
    else if (s == "SP2 Controller") s = "SP2 Input";
    else if (s == "Mando J1") s = "Jugador 1";
    else if (s == "Mando J2") s = "Jugador 2";
    else if (s == "Mando") s = "Controles";
    else if (s == "Manette J1") s = "Joueur 1";
    else if (s == "Manette J2") s = "Joueur 2";
    else if (s == "Manette") s = "Contrôles";
    else if (s == "Controller G1") s = "Giocatore 1";
    else if (s == "Controller G2") s = "Giocatore 2";

    // --- Command menu labels ------------------------------------------------------
    ReplaceAll(s, "Click to bring<CR>up commands", "Press C for<CR>commands");
    ReplaceAll(s, "Click to bring up commands", "Press C for commands");
    ReplaceAll(s, "L3 click brings<CR>up commands", "Press C for<CR>commands");
    ReplaceAll(s, "L3 click brings up commands", "Press C for commands");
    ReplaceL1(s, "Klicken für<CR>Befehlsmenü", "C drücken für<CR>Befehlsmenü");
    ReplaceL1(s, "L3-Taste drücken, um<CR>Befehlsmenü aufzurufen", "C drücken für<CR>Befehlsmenü");
    ReplaceL1(s, "Clic stick anlg.<CR>izq. para órdenes", "C para<CR>órdenes");
    ReplaceL1(s, "Pulsa L3 para <CR>dar órdenes", "Pulsa C para <CR>dar órdenes");
    ReplaceL1(s, "Appuyer:<CR>afficher commandes", "Appuie sur C :<CR>afficher commandes");
    ReplaceL1(s, "Tieni premuto <R2> e seleziona ", "Premi <R2> e seleziona ");
    ReplaceL1(s, "Tenere premuto <R2> e selezionare ", "Premere <R2> e selezionare ");

    // --- Stick clicks / stick movement / camera -----------------------------------
    ClickStick(s, "left thumbstick", "C");
    ClickStick(s, "left analog stick", "C");
    ClickStick(s, "right thumbstick", "V");
    ClickStick(s, "right analog stick", "V");
    ReplaceSmart(s, "Move the left thumbstick", "Use WASD");
    ReplaceSmart(s, "Move the left analog stick", "Use WASD");
    ReplaceSmart(s, "Use the left thumbstick", "Use WASD");
    ReplaceSmart(s, "Use the left analog stick", "Use WASD");
    ReplaceSmart(s, "Move the right thumbstick", "Move the mouse");
    ReplaceSmart(s, "Move the right analog stick", "Move the mouse");
    ReplaceSmart(s, "Use the right thumbstick", "Use the mouse");
    ReplaceSmart(s, "Use the right analog stick", "Use the mouse");
    ReplaceSmart(s, "with the right thumbstick", "with the mouse");
    ReplaceSmart(s, "with the right analog stick", "with the mouse");
    ReplaceSmart(s, "the right thumbstick", "the mouse");
    ReplaceSmart(s, "the right analog stick", "the mouse");
    ReplaceSmart(s, "right thumbstick", "mouse");
    ReplaceSmart(s, "right analog stick", "mouse");
    ReplaceSmart(s, "the left thumbstick", "WASD");
    ReplaceSmart(s, "the left analog stick", "WASD");
    ReplaceSmart(s, "left thumbstick", "WASD");
    ReplaceSmart(s, "left analog stick", "WASD");
    // German
    ReplaceL1(s, "Linken Ministick klicken", "C drücken");
    ReplaceL1(s, "linken Ministick klicken", "C drücken");
    ReplaceL1(s, "Der Ministick links steuert die Bewegung. Benutze ihn, um dich in die gelbe Markierung zu begeben.",
              "Mit WASD bewegst du dich. Geh in die gelbe Markierung.");
    ReplaceL1(s, "Der linke Analog-Stick steuert die Bewegung. Benutze ihn, um dich in die gelbe Markierung zu begeben.",
              "Mit WASD bewegst du dich. Geh in die gelbe Markierung.");
    ReplaceL1(s, "Der Ministick rechts steuert die Kamera. Sieh dich nach der nächsten Markierung um und geh hinein.",
              "Drücke F1 und dreh die Kamera mit der Maus. Sieh dich nach der nächsten Markierung um und geh hinein.");
    ReplaceL1(s, "Der rechte Analog-Stick steuert die Kamera. Sieh dich nach der nächsten Markierung um und geh hinein.",
              "Drücke F1 und dreh die Kamera mit der Maus. Sieh dich nach der nächsten Markierung um und geh hinein.");
    ReplaceL1(s, "Ministick links", "WASD");
    ReplaceL1(s, "linken Ministick", "WASD");
    ReplaceL1(s, "linken Analog-Stick", "WASD");
    ReplaceL1(s, "linke Analog-Stick", "WASD");
    ReplaceL1(s, "Ministick rechts", "Maus");
    ReplaceL1(s, "rechten Ministick", "Maus");
    ReplaceL1(s, "rechten Analog-Stick", "Maus");
    ReplaceL1(s, "rechte Analog-Stick", "Maus");
    ReplaceL1(s, "Richtungstaste Rechts", "Pfeiltaste rechts");
    ReplaceL1(s, "rechte Richtungstaste", "Pfeiltaste rechts");
    // Spanish
    ReplaceL1(s, "El joystick analógico izquierdo controla el movimiento. Úsalo para moverte hacia el marcador amarillo.",
              "Usa WASD para moverte. Ve hacia el marcador amarillo.");
    ReplaceL1(s, "El stick analógico izquierdo controla el movimiento. Muévelo para moverte hacia el marcador amarillo.",
              "Usa WASD para moverte. Ve hacia el marcador amarillo.");
    ReplaceL1(s, "El joystick analógico derecho controla la cámara. Mira a tu alrededor y ve al siguiente marcador.",
              "Mueve el ratón para mirar alrededor. Pulsa F1 para capturarlo y ve al siguiente marcador.");
    ReplaceL1(s, "El stick analógico derecho controla la cámara. Mira a tu alrededor y ve al siguiente marcador.",
              "Mueve el ratón para mirar alrededor. Pulsa F1 para capturarlo y ve al siguiente marcador.");
    ReplaceL1(s, "joystick analógico izquierdo", "WASD");
    ReplaceL1(s, "stick analógico izquierdo", "WASD");
    ReplaceL1(s, "joystick analógico derecho", "mouse");
    ReplaceL1(s, "stick analógico derecho", "mouse");
    ReplaceL1(s, "stick anlg.", "WASD");
    ReplaceL1(s, "mando de dirección", "flecha derecha");
    // French
    ReplaceL1(s, "Le joystick analogique gauche contrôle les mouvements. Utilise-le pour te placer sur le repère jaune.",
              "Utilise WASD pour te déplacer. Place-toi sur le repère jaune.");
    ReplaceL1(s, "Le stick analogique gauche contrôle les mouvements. Oriente-le pour te placer sur le repère jaune.",
              "Utilise WASD pour te déplacer. Place-toi sur le repère jaune.");
    ReplaceL1(s, "Le joystick analogique droit contrôle la caméra. Cherche l'autre repère dans les environs et place-toi dessus.",
              "Appuie sur F1 puis bouge la souris pour regarder autour. Cherche l'autre repère et place-toi dessus.");
    ReplaceL1(s, "Le stick analogique droit contrôle la caméra. Cherche l'autre repère dans les environs et place-toi dessus.",
              "Appuie sur F1 puis bouge la souris pour regarder autour. Cherche l'autre repère et place-toi dessus.");
    ReplaceL1(s, "joystick analogique gauche", "WASD");
    ReplaceL1(s, "stick analogique gauche", "WASD");
    ReplaceL1(s, "joystick analogique droit", "souris");
    ReplaceL1(s, "stick analogique droit", "souris");
    ReplaceL1(s, "touche directionnelle droite", "flèche droite");
    // Italian
    ReplaceL1(s, "La levetta analogica sinistra comanda i movimenti. Usala per raggiungere l'indicatore giallo.",
              "Usa WASD per muoverti. Raggiungi l'indicatore giallo.");
    ReplaceL1(s, "La levetta sinistra comanda i movimenti. Usala per raggiungere l'indicatore giallo.",
              "Usa WASD per muoverti. Raggiungi l'indicatore giallo.");
    ReplaceL1(s, "La levetta analogica destra comanda la visuale. Guardati intorno alla ricerca del prossimo indicatore e raggiungilo.",
              "Premi F1 e muovi il mouse per guardarti intorno. Cerca il prossimo indicatore e raggiungilo.");
    ReplaceL1(s, "La levetta destra comanda la visuale. Guardati intorno alla ricerca del prossimo indicatore e raggiungilo.",
              "Premi F1 e muovi il mouse per guardarti intorno. Cerca il prossimo indicatore e raggiungilo.");
    ReplaceL1(s, "levetta analogica sinistra", "WASD");
    ReplaceL1(s, "levetta sinistra", "WASD");
    ReplaceL1(s, "levetta analogica destra", "mouse");
    ReplaceL1(s, "levetta destra", "mouse");
    ReplaceL1(s, "Premere il grilletto destro", "Tenere premuto RMB");
    ReplaceL1(s, "Premi il grilletto destro", "Tieni premuto RMB");
    ReplaceL1(s, "grilletto destro", "RMB");
    ReplaceL1(s, "Premi il tasto direzionale (<DL>)", "Premi <DL>");
    ReplaceL1(s, "tasto direzionale destra", "freccia destra");
    ReplaceL1(s, "tasto direzionale destro", "freccia destra");
    ReplaceL1(s, "tasto direzionale", "freccia");

    // --- Directional pad ----------------------------------------------------------
    ReplaceSmart(s, "Press right on the D-pad", "Press Right Arrow");
    ReplaceSmart(s, "right on the D-pad", "Right Arrow");
    ReplaceSmart(s, "press the right directional button", "press Right Arrow");
    ReplaceSmart(s, "right directional button", "Right Arrow");
    ReplaceSmart(s, "D-pad", "Arrow keys");

    // --- Triggers and rage --------------------------------------------------------
    ReplaceSmart(s, "Quickly alternate pulling the right and left trigger", "Quickly alternate pressing RMB and Shift");
    ReplaceSmart(s, "alternate pulling the right and left trigger", "alternate pressing RMB and Shift");
    ReplaceSmart(s, "the right and left triggers", "RMB and Shift");
    ReplaceSmart(s, "the right and left trigger", "RMB and Shift");
    ReplaceSmart(s, "right and left triggers", "RMB and Shift");
    ReplaceSmart(s, "right and left trigger", "RMB and Shift");
    ReplaceSmart(s, "pull and release both triggers at the same time to enter Rage Mode", "press Z to enter Rage Mode");
    ReplaceSmart(s, "pull and release both triggers at the same time", "press Z");
    ReplaceSmart(s, "pull and release both triggers", "press Z");
    ReplaceSmart(s, "both triggers", "Z");
    ReplaceSmart(s, "Pull the right trigger", "Hold RMB");
    ReplaceSmart(s, "Pull the left trigger", "Hold Shift");
    ReplaceSmart(s, "right trigger", "RMB");
    ReplaceSmart(s, "left trigger", "Shift");

    // --- Button / trigger verbs and "button" wording ------------------------------
    ReplaceSmart(s, "Pull and hold <", "Hold <");
    ReplaceSmart(s, "Pull and release <", "Press <");
    ReplaceSmart(s, "Pull <L2> and run", "Hold <L2> and run");
    ReplaceSmart(s, "Pull <", "Press <");
    ReplaceSmart(s, "Hold down <R2>", "Press <R2>");
    ReplaceSmart(s, "hold down the <R2> button", "press <R2>");
    ReplaceSmart(s, "holding down the <R2> button", "pressing <R2>");
    ReplaceSmart(s, "Hold down <", "Hold <");
    ReplaceSmart(s, "hold down <", "hold <");
    ReplaceL1(s, "Halte <R2> gedrückt und wähle ", "Drücke <R2> und wähle ");
    ReplaceL1(s, "Mantén pulsado <R2> y selecciona ", "Pulsa <R2> y selecciona ");
    ReplaceL1(s, "Maintiens <R2> et choisis ", "Appuie sur <R2> et choisis ");
    ReplaceSmart(s, "hit <", "press <");
    ReplaceSmart(s, "tap <", "press <");
    ReplaceSmart(s, "tapping <", "pressing <");
    DropButtonAfterTag(s);
    ReplaceSmart(s, "any attack button", "any attack key");
    ReplaceSmart(s, "attack button", "attack key");
    ReplaceSmart(s, "any button", "any key");

    // A few generic key labels still written as words in the string table.
    ReplaceL1(s, "rotate<CR>camera", "mouse look");
    ReplaceSmart(s, "click the right thumbstick", "press V");
    ReplaceSmart(s, "click the left thumbstick", "press C");

    // Alternate-config back labels use <T>; normalize to <O> (menu B / RMB).
    ReplaceAll(s, "<T> back", "<O> back");
    ReplaceAll(s, "<T> Back", "<O> Back");
    return s;
}

std::string RewriteText(std::string s) {
    const std::string bare = StripColorTags(s);
    if (bare != s) {
        std::string out = RewriteCore(bare);
        if (out != bare) return out;
    }
    return RewriteCore(std::move(s));
}

std::string RewriteCached(const std::string& text, bool captured) {
    if (IsEActionLabelRaw(text)) pcx::NoteActionPrompt();
    std::string key;
    key.reserve(text.size() + 1);
    key.push_back(captured ? '1' : '0');
    key += text;
    {
        std::lock_guard lock(g_cache_mu);
        auto it = g_rewrites.find(key);
        if (it != g_rewrites.end()) return it->second;
    }
    std::string out = RewriteText(text);
    {
        std::lock_guard lock(g_cache_mu);
        g_rewrites.emplace(std::move(key), out);
    }
    return out;
}

std::string GuestString(uint32_t va, uint32_t len = kWhole, size_t max = 4096) {
    std::string out;
    if (!va) return out;
    const char* p = reinterpret_cast<const char*>(HostPtr(va));
    if (len == kWhole) {
        for (size_t i = 0; i < max; i++) {
            const char c = p[i];
            if (!c) break;
            out.push_back(c);
        }
    } else {
        const size_t n = std::min<size_t>(len, max);
        out.reserve(n);
        for (size_t i = 0; i < n; i++) {
            const char c = p[i];
            if (!c) break;
            out.push_back(c);
        }
    }
    return out;
}

void RewriteObjectField(uint32_t obj, uint32_t field, uint32_t& original, bool& changed) {
    const uint32_t va = R32(obj + field);
    original = va;
    if (!va || !Enabled()) return;
    LogTraceRaw("object", va);
    const std::string text = GuestString(va);
    if (text.empty()) return;
    if (IsEActionLabelRaw(text)) tl_e_action = true;
    std::string out = RewriteCached(text, input::MouseCaptured());
    if (out == text) return;
    const uint32_t copy = CopyToGuest(out);
    if (!copy) return;
    W32(obj + field, copy);
    changed = true;
    LogRewrite(text, out);
}

struct EActionReset {
    bool prev;
    EActionReset() : prev(tl_e_action) { tl_e_action = false; }
    ~EActionReset() { tl_e_action = prev; }
    EActionReset(const EActionReset&) = delete;
    EActionReset& operator=(const EActionReset&) = delete;
};

template <void (*Original)(X86Context&, uint8_t*)>
void TextWithPrompts(X86Context& ctx, uint8_t* base) {
    state::HostOverrideScope host_override(ctx);
    if (!Enabled()) {
        Original(ctx, base);
        return;
    }
    const uint32_t obj = ctx.ecx;
    uint32_t orig[3] = {};
    bool changed = false;
    EActionReset e_action;
    RewriteObjectField(obj, kText, orig[0], changed);
    RewriteObjectField(obj, kTextBack, orig[1], changed);
    RewriteObjectField(obj, kShown, orig[2], changed);
    Original(ctx, base);
    if (changed) {
        W32(obj + kText, orig[0]);
        W32(obj + kTextBack, orig[1]);
        W32(obj + kShown, orig[2]);
    }
}

// Front-end draw/measure runs: (string, length, ..., flags at the mapped slot).
template <void (*Original)(X86Context&, uint8_t*), uint32_t kString, uint32_t kLength, uint32_t kFlags>
void RunWithPrompts(X86Context& ctx, uint8_t* base) {
    state::HostOverrideScope host_override(ctx);
    if (!Enabled()) {
        Original(ctx, base);
        return;
    }
    const uint32_t esp = ctx.esp;
    const uint32_t str = R32(esp + kString);
    const uint32_t len = R32(esp + kLength);
    const uint32_t flags = R32(esp + kFlags);
    uint32_t new_str = 0, new_len = 0, new_flags = flags;
    bool changed = false;
    EActionReset e_action;
    if (str) {
        LogTraceRaw("run", str, len);
        const std::string raw_run = GuestString(str, len, 256);
        if (IsEActionLabelRaw(raw_run)) {
            tl_e_action = true;
            pcx::NoteActionPrompt();
        }
        const bool one_glyph = len == 1 || (len == kWhole && G<uint8_t>(str) != 0 && G<uint8_t>(str + 1) == 0);
        if (one_glyph) {
            const uint8_t glyph = G<uint8_t>(str);
            const int control = ControlForGlyph(glyph);
            if (control >= 0) {
                const std::string key = (tl_e_action && control == int(Ctrl::Y)) ? std::string("[E]")
                                                                                  : KeyFor(static_cast<Ctrl>(control));
                if (!key.empty()) {
                    new_str = CopyToGuest(key);
                    if (new_str) {
                        new_len = uint32_t(key.size());
                        new_flags = flags | kProportional;
                        changed = true;
                        LogRewrite(std::string(1, char(glyph)), key);
                    }
                }
            }
        }
        if (!changed) {
            const std::string text = GuestString(str, len);
            if (!text.empty()) {
                std::string out = RewriteCached(text, input::MouseCaptured());
                if (out != text) {
                    new_str = CopyToGuest(out);
                    if (new_str) {
                        new_len = uint32_t(out.size());
                        changed = true;
                        LogRewrite(text, out);
                    }
                }
            }
        }
    }
    if (!changed) {
        Original(ctx, base);
        return;
    }
    W32(esp + kString, new_str);
    if (len != kWhole) W32(esp + kLength, new_len);
    if (new_flags != flags) W32(esp + kFlags, new_flags);
    Original(ctx, base);
    W32(esp + kString, str);
    if (len != kWhole) W32(esp + kLength, len);
    if (new_flags != flags) W32(esp + kFlags, flags);
}

}  // namespace

// Hook at 0xE2F05, directly after the text parser's sprintf(word, "%c", glyph).
X86_HOST_EXPORT void PcPromptTagGlyph(X86Context& ctx, uint8_t* base) {
    (void)base;
    const uint32_t word = R32(ctx.esp);
    const uint32_t glyph = R32(ctx.esp + 8) & 0xFFu;
    if (TraceOn() && word) {
        static std::mutex mu;
        static std::unordered_set<uint64_t> seen;
        const uint64_t key = (uint64_t(ctx.edi) << 8) | glyph;
        std::lock_guard lock(mu);
        if (seen.size() < 120 && seen.insert(key).second)
            LOGR("pc tag: index=%u glyph=%02X word='%s'", uint32_t(ctx.edi), glyph,
                 Printable(GuestString(word, kWhole, 80)).c_str());
    }
    if (!Enabled() || !word) return;
    const int control = ControlForTag(ctx.edi);
    if (control < 0) return;
    const std::string key = (tl_e_action && control == int(Ctrl::Y)) ? std::string("[E]")
                                                                      : KeyFor(static_cast<Ctrl>(control));
    if (key.empty() || key.size() > 64) return;
    std::memcpy(HostPtr(word), key.c_str(), key.size() + 1);
    W32(ctx.esi + kIconSet, 0xFFFFFFFFu);
    LogRewrite("<tag " + std::to_string(ctx.edi) + ">", key);
}

X86_EXTERN_FUNC(__imp__sub_000E3B50);
X86_FUNC(sub_000E3B50) { TextWithPrompts<__imp__sub_000E3B50>(ctx, base); }  // text object draw

X86_EXTERN_FUNC(__imp__sub_000E3CD0);
X86_FUNC(sub_000E3CD0) { TextWithPrompts<__imp__sub_000E3CD0>(ctx, base); }  // text object measure

X86_EXTERN_FUNC(__imp__sub_00096660);
X86_FUNC(sub_00096660) { RunWithPrompts<__imp__sub_00096660, 8, 0x2C, 0x18>(ctx, base); }  // run draw

X86_EXTERN_FUNC(__imp__sub_000964A0);
X86_FUNC(sub_000964A0) { RunWithPrompts<__imp__sub_000964A0, 4, 8, 0x10>(ctx, base); }  // run measure

// M2 host state: guest VA copies (g_copies) become stale when guest memory rolls back, so clear them on load; the
// pure text->text rewrite cache (g_rewrites) is memory-independent and kept. tl_e_action is per-thread transient.
namespace {
constexpr uint32_t kPromptModule = state::SnapshotChunkId('P', 'R', 'M', 'T');
bool SavePrompts(std::vector<uint8_t>& out, std::string* error) {
    return state::SaveHostModulePayload(kPromptModule, [](state::SnapshotWriter&) {}, out, error);
}
bool ValidatePrompts(const uint8_t* data, size_t size, const mem::GuestMemoryMap*, std::string* error) {
    (void)data;
    if (size != 0) {
        if (error) *error = "pc_prompts module must be empty";
        return false;
    }
    return true;
}
bool PreparePrompts(const uint8_t* data, size_t size, const mem::GuestMemoryMap*, std::string* error) {
    return ValidatePrompts(data, size, nullptr, error);
}
bool RestorePrompts(const uint8_t* data, size_t size, std::string* error) {
    if (!ValidatePrompts(data, size, nullptr, error)) return false;
    {
        std::lock_guard lock(g_cache_mu);
        g_copies.clear();
    }
    tl_e_action = false;
    return true;
}
const state::HostStateModule kPromptState = {kPromptModule, "pc-prompts", SavePrompts, ValidatePrompts, RestorePrompts,
                                             nullptr, PreparePrompts, RestorePrompts};
const bool kPromptRegistered = state::RegisterHostStateModule(&kPromptState);
}  // namespace
