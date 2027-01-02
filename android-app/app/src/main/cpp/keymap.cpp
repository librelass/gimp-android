#include "keymap.h"
#include "gimp_log.h"

#include <android/keycodes.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace gimp_android {

uint32_t androidKeyCodeToEvdev(int key) {
    switch (key) {
        case AKEYCODE_ESCAPE: return 1;
        case AKEYCODE_1: return 2;
        case AKEYCODE_2: return 3;
        case AKEYCODE_3: return 4;
        case AKEYCODE_4: return 5;
        case AKEYCODE_5: return 6;
        case AKEYCODE_6: return 7;
        case AKEYCODE_7: return 8;
        case AKEYCODE_8: return 9;
        case AKEYCODE_9: return 10;
        case AKEYCODE_0: return 11;
        case AKEYCODE_MINUS: return 12;
        case AKEYCODE_EQUALS: return 13;
        case AKEYCODE_DEL: return 14;         // BackSpace
        case AKEYCODE_TAB: return 15;
        case AKEYCODE_Q: return 16;
        case AKEYCODE_W: return 17;
        case AKEYCODE_E: return 18;
        case AKEYCODE_R: return 19;
        case AKEYCODE_T: return 20;
        case AKEYCODE_Y: return 21;
        case AKEYCODE_U: return 22;
        case AKEYCODE_I: return 23;
        case AKEYCODE_O: return 24;
        case AKEYCODE_P: return 25;
        case AKEYCODE_LEFT_BRACKET: return 26;
        case AKEYCODE_RIGHT_BRACKET: return 27;
        case AKEYCODE_ENTER: return 28;
        case AKEYCODE_CTRL_LEFT: return 29;
        case AKEYCODE_A: return 30;
        case AKEYCODE_S: return 31;
        case AKEYCODE_D: return 32;
        case AKEYCODE_F: return 33;
        case AKEYCODE_G: return 34;
        case AKEYCODE_H: return 35;
        case AKEYCODE_J: return 36;
        case AKEYCODE_K: return 37;
        case AKEYCODE_L: return 38;
        case AKEYCODE_SEMICOLON: return 39;
        case AKEYCODE_APOSTROPHE: return 40;
        case AKEYCODE_GRAVE: return 41;
        case AKEYCODE_SHIFT_LEFT: return 42;
        case AKEYCODE_BACKSLASH: return 43;
        case AKEYCODE_Z: return 44;
        case AKEYCODE_X: return 45;
        case AKEYCODE_C: return 46;
        case AKEYCODE_V: return 47;
        case AKEYCODE_B: return 48;
        case AKEYCODE_N: return 49;
        case AKEYCODE_M: return 50;
        case AKEYCODE_COMMA: return 51;
        case AKEYCODE_PERIOD: return 52;
        case AKEYCODE_SLASH: return 53;
        case AKEYCODE_SHIFT_RIGHT: return 54;
        case AKEYCODE_ALT_LEFT: return 56;
        case AKEYCODE_SPACE: return 57;
        case AKEYCODE_CAPS_LOCK: return 58;
        case AKEYCODE_F1: return 59;
        case AKEYCODE_F2: return 60;
        case AKEYCODE_F3: return 61;
        case AKEYCODE_F4: return 62;
        case AKEYCODE_F5: return 63;
        case AKEYCODE_F6: return 64;
        case AKEYCODE_F7: return 65;
        case AKEYCODE_F8: return 66;
        case AKEYCODE_F9: return 67;
        case AKEYCODE_F10: return 68;
        case AKEYCODE_F11: return 87;
        case AKEYCODE_F12: return 88;
        case AKEYCODE_CTRL_RIGHT: return 97;
        case AKEYCODE_ALT_RIGHT: return 100;
        case AKEYCODE_MOVE_HOME: return 102;
        case AKEYCODE_DPAD_UP: return 103;
        case AKEYCODE_PAGE_UP: return 104;
        case AKEYCODE_DPAD_LEFT: return 105;
        case AKEYCODE_DPAD_RIGHT: return 106;
        case AKEYCODE_MOVE_END: return 107;
        case AKEYCODE_DPAD_DOWN: return 108;
        case AKEYCODE_PAGE_DOWN: return 109;
        case AKEYCODE_INSERT: return 110;
        case AKEYCODE_FORWARD_DEL: return 111;
        case AKEYCODE_META_LEFT: return 125;
        case AKEYCODE_META_RIGHT: return 126;
        // Numpad & symbol keycodes sent by Android soft/Bluetooth keyboards
        case AKEYCODE_NUMPAD_0: return 11;
        case AKEYCODE_NUMPAD_1: return 2;
        case AKEYCODE_NUMPAD_2: return 3;
        case AKEYCODE_NUMPAD_3: return 4;
        case AKEYCODE_NUMPAD_4: return 5;
        case AKEYCODE_NUMPAD_5: return 6;
        case AKEYCODE_NUMPAD_6: return 7;
        case AKEYCODE_NUMPAD_7: return 8;
        case AKEYCODE_NUMPAD_8: return 9;
        case AKEYCODE_NUMPAD_9: return 10;
        case AKEYCODE_NUMPAD_ENTER: return 28;
        case AKEYCODE_NUMPAD_SUBTRACT: return 12;
        case AKEYCODE_NUMPAD_DOT: return 52;
        case AKEYCODE_NUMPAD_COMMA: return 51;
        case AKEYCODE_NUMPAD_DIVIDE: return 53;
        case AKEYCODE_NUMPAD_EQUALS: return 13;
        default: return 0;
    }
}

bool asciiToEvdev(char ch, uint32_t &evdevOut, bool &shiftOut) {
    shiftOut = false;
    if (ch >= 'a' && ch <= 'z') {
        static const uint32_t map[26] = {
            30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50,
            49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44
        };
        evdevOut = map[ch - 'a'];
        return true;
    }
    if (ch >= 'A' && ch <= 'Z') {
        static const uint32_t map[26] = {
            30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50,
            49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44
        };
        evdevOut = map[ch - 'A'];
        shiftOut = true;
        return true;
    }
    if (ch >= '1' && ch <= '9') { evdevOut = 2 + (ch - '1'); return true; }
    switch (ch) {
        case '0': evdevOut = 11; return true;
        case ' ': evdevOut = 57; return true;
        case '\n': case '\r': evdevOut = 28; return true;
        case '\t': evdevOut = 15; return true;
        case '-': evdevOut = 12; return true;
        case '_': evdevOut = 12; shiftOut = true; return true;
        case '=': evdevOut = 13; return true;
        case '+': evdevOut = 13; shiftOut = true; return true;
        case '[': evdevOut = 26; return true;
        case '{': evdevOut = 26; shiftOut = true; return true;
        case ']': evdevOut = 27; return true;
        case '}': evdevOut = 27; shiftOut = true; return true;
        case ';': evdevOut = 39; return true;
        case ':': evdevOut = 39; shiftOut = true; return true;
        case '\'': evdevOut = 40; return true;
        case '"': evdevOut = 40; shiftOut = true; return true;
        case '`': evdevOut = 41; return true;
        case '~': evdevOut = 41; shiftOut = true; return true;
        case '\\': evdevOut = 43; return true;
        case '|': evdevOut = 43; shiftOut = true; return true;
        case ',': evdevOut = 51; return true;
        case '<': evdevOut = 51; shiftOut = true; return true;
        case '.': evdevOut = 52; return true;
        case '>': evdevOut = 52; shiftOut = true; return true;
        case '/': evdevOut = 53; return true;
        case '?': evdevOut = 53; shiftOut = true; return true;
        case '!': evdevOut = 2; shiftOut = true; return true;
        case '@': evdevOut = 3; shiftOut = true; return true;
        case '#': evdevOut = 4; shiftOut = true; return true;
        case '$': evdevOut = 5; shiftOut = true; return true;
        case '%': evdevOut = 6; shiftOut = true; return true;
        case '^': evdevOut = 7; shiftOut = true; return true;
        case '&': evdevOut = 8; shiftOut = true; return true;
        case '*': evdevOut = 9; shiftOut = true; return true;
        case '(': evdevOut = 10; shiftOut = true; return true;
        case ')': evdevOut = 11; shiftOut = true; return true;
        default: return false;
    }
}

const std::string &getMinimalXkbKeymap() {
    // Standard self-contained US-QWERTY evdev XKB keymap parsed directly by libxkbcommon.
    // Note: XKB keycodes = Linux evdev scancode + 8.
    static const std::string kKeymap = R"XKB(xkb_keymap {
xkb_keycodes "evdev_android" {
    minimum = 8;
    maximum = 255;
    <ESC>  = 9;
    <AE01> = 10; <AE02> = 11; <AE03> = 12; <AE04> = 13; <AE05> = 14;
    <AE06> = 15; <AE07> = 16; <AE08> = 17; <AE09> = 18; <AE10> = 19;
    <AE11> = 20; <AE12> = 21; <BKSP> = 22;
    <TAB>  = 23;
    <AD01> = 24; <AD02> = 25; <AD03> = 26; <AD04> = 27; <AD05> = 28;
    <AD06> = 29; <AD07> = 30; <AD08> = 31; <AD09> = 32; <AD10> = 33;
    <AD11> = 34; <AD12> = 35; <RTRN> = 36;
    <LCTL> = 37;
    <AC01> = 38; <AC02> = 39; <AC03> = 40; <AC04> = 41; <AC05> = 42;
    <AC06> = 43; <AC07> = 44; <AC08> = 45; <AC09> = 46; <AC10> = 47;
    <AC11> = 48; <TLDE> = 49;
    <LFSH> = 50; <BKSL> = 51;
    <AB01> = 52; <AB02> = 53; <AB03> = 54; <AB04> = 55; <AB05> = 56;
    <AB06> = 57; <AB07> = 58; <AB08> = 59; <AB09> = 60; <AB10> = 61;
    <RTSH> = 62;
    <LALT> = 64; <SPCE> = 65; <CAPS> = 66;
    <FK01> = 67; <FK02> = 68; <FK03> = 69; <FK04> = 70; <FK05> = 71;
    <FK06> = 72; <FK07> = 73; <FK08> = 74; <FK09> = 75; <FK10> = 76;
    <FK11> = 95; <FK12> = 96;
    <RCTL> = 105; <RALT> = 108;
    <HOME> = 110; <UP>   = 111; <PGUP> = 112;
    <LEFT> = 113; <RGHT> = 114; <END>  = 115;
    <DOWN> = 116; <PGDN> = 117; <INS>  = 118; <DELE> = 119;
    <LWIN> = 133; <RWIN> = 134;
};

xkb_types "minimal" {
    virtual_modifiers Alt, Super;
    type "ONE_LEVEL" {
        modifiers = none;
        level_name[Level1] = "Any";
    };
    type "TWO_LEVEL" {
        modifiers = Shift;
        map[Shift] = Level2;
        level_name[Level1] = "Base";
        level_name[Level2] = "Shift";
    };
    type "ALPHABETIC" {
        modifiers = Shift + Lock;
        map[Shift] = Level2;
        map[Lock] = Level2;
        level_name[Level1] = "Base";
        level_name[Level2] = "Caps";
    };
};

xkb_compatibility "minimal" {
    interpret Any+AnyOf(all) { action = SetMods(modifiers=modMapMods,clearLocks); };
};

xkb_symbols "us_android" {
    name[group1] = "English (US)";
    key <ESC>  { [ Escape ] };
    key <AE01> { [ 1, exclam ] };
    key <AE02> { [ 2, at ] };
    key <AE03> { [ 3, numbersign ] };
    key <AE04> { [ 4, dollar ] };
    key <AE05> { [ 5, percent ] };
    key <AE06> { [ 6, asciicircum ] };
    key <AE07> { [ 7, ampersand ] };
    key <AE08> { [ 8, asterisk ] };
    key <AE09> { [ 9, parenleft ] };
    key <AE10> { [ 0, parenright ] };
    key <AE11> { [ minus, underscore ] };
    key <AE12> { [ equal, plus ] };
    key <BKSP> { [ BackSpace ] };
    key <TAB>  { [ Tab, ISO_Left_Tab ] };
    key <AD01> { [ q, Q ] };
    key <AD02> { [ w, W ] };
    key <AD03> { [ e, E ] };
    key <AD04> { [ r, R ] };
    key <AD05> { [ t, T ] };
    key <AD06> { [ y, Y ] };
    key <AD07> { [ u, U ] };
    key <AD08> { [ i, I ] };
    key <AD09> { [ o, O ] };
    key <AD10> { [ p, P ] };
    key <AD11> { [ bracketleft, braceleft ] };
    key <AD12> { [ bracketright, braceright ] };
    key <RTRN> { [ Return ] };
    key <LCTL> { [ Control_L ] };
    key <AC01> { [ a, A ] };
    key <AC02> { [ s, S ] };
    key <AC03> { [ d, D ] };
    key <AC04> { [ f, F ] };
    key <AC05> { [ g, G ] };
    key <AC06> { [ h, H ] };
    key <AC07> { [ j, J ] };
    key <AC08> { [ k, K ] };
    key <AC09> { [ l, L ] };
    key <AC10> { [ semicolon, colon ] };
    key <AC11> { [ apostrophe, quotedbl ] };
    key <TLDE> { [ grave, asciitilde ] };
    key <LFSH> { [ Shift_L ] };
    key <BKSL> { [ backslash, bar ] };
    key <AB01> { [ z, Z ] };
    key <AB02> { [ x, X ] };
    key <AB03> { [ c, C ] };
    key <AB04> { [ v, V ] };
    key <AB05> { [ b, B ] };
    key <AB06> { [ n, N ] };
    key <AB07> { [ m, M ] };
    key <AB08> { [ comma, less ] };
    key <AB09> { [ period, greater ] };
    key <AB10> { [ slash, question ] };
    key <RTSH> { [ Shift_R ] };
    key <LALT> { [ Alt_L ] };
    key <SPCE> { [ space ] };
    key <CAPS> { [ Caps_Lock ] };
    key <FK01> { [ F1 ] }; key <FK02> { [ F2 ] }; key <FK03> { [ F3 ] };
    key <FK04> { [ F4 ] }; key <FK05> { [ F5 ] }; key <FK06> { [ F6 ] };
    key <FK07> { [ F7 ] }; key <FK08> { [ F8 ] }; key <FK09> { [ F9 ] };
    key <FK10> { [ F10 ] }; key <FK11> { [ F11 ] }; key <FK12> { [ F12 ] };
    key <RCTL> { [ Control_R ] };
    key <RALT> { [ Alt_R ] };
    key <HOME> { [ Home ] }; key <UP> { [ Up ] }; key <PGUP> { [ Prior ] };
    key <LEFT> { [ Left ] }; key <RGHT> { [ Right ] }; key <END> { [ End ] };
    key <DOWN> { [ Down ] }; key <PGDN> { [ Next ] };
    key <INS>  { [ Insert ] }; key <DELE> { [ Delete ] };
    key <LWIN> { [ Super_L ] }; key <RWIN> { [ Super_R ] };

    modifier_map Shift   { <LFSH>, <RTSH> };
    modifier_map Lock    { <CAPS> };
    modifier_map Control { <LCTL>, <RCTL> };
    modifier_map Mod1    { <LALT>, <RALT> };
    modifier_map Mod4    { <LWIN>, <RWIN> };
};
};
)XKB";
    return kKeymap;
}

int createAnonymousShmFd(const void *data, size_t size, const char *runtimeDir) {
    int fd = -1;
#ifdef __NR_memfd_create
    fd = static_cast<int>(syscall(__NR_memfd_create, "gimp_keymap", MFD_CLOEXEC));
#endif
    if (fd < 0 && runtimeDir && runtimeDir[0]) {
        std::string path = std::string(runtimeDir) + "/kmXXXXXX";
        std::string mutablePath = path;
        fd = mkstemp(&mutablePath[0]);
        if (fd >= 0) {
            unlink(mutablePath.c_str());
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
    }
    if (fd < 0) {
        LOGE("createAnonymousShmFd failed: %s", strerror(errno));
        return -1;
    }
    if (ftruncate(fd, static_cast<off_t>(size)) < 0) {
        close(fd);
        return -1;
    }
    void *ptr = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        return -1;
    }
    memcpy(ptr, data, size);
    munmap(ptr, size);
    return fd;
}

} // namespace gimp_android
