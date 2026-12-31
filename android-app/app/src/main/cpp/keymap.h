#pragma once

#include <cstdint>
#include <string>

namespace gimp_android {

// Maps Android KeyEvent.KEYCODE_* to Linux evdev scancodes (input-event-codes.h)
uint32_t androidKeyCodeToEvdev(int androidKeyCode);

// Maps an ASCII character to (evdev scancode, needsShift)
bool asciiToEvdev(char ch, uint32_t &evdevOut, bool &shiftOut);

// Returns a complete, valid US-QWERTY XKB keymap string for wl_keyboard.keymap
const std::string &getMinimalXkbKeymap();

// Creates an anonymous shared-memory fd (memfd_create or tmpfile fallback) containing data
int createAnonymousShmFd(const void *data, size_t size, const char *runtimeDir);

} // namespace gimp_android
