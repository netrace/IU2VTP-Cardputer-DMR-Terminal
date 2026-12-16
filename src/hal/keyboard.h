#pragma once

// Cardputer keyboard matrix driver plus the G0 button.
//
// Layout (4 rows x 14 keys), as printed on the device:
//   `  1 2 3 4 5 6 7 8 9 0 - =  BKSP
//   TAB q w e r t y u i o p [ ] \
//   FN SHIFT a s d f g h j k l ; ' ENTER
//   CTRL OPT ALT z x c v b n m , . / SPACE

#include <stdint.h>

namespace hal {

enum class KeySpecial : uint8_t {
    NONE,
    ENTER,
    BACKSPACE,
    TAB,
    FN,
    SHIFT,
    CTRL,
    OPT,
    ALT,
};

struct KeyEvent {
    char base;          // unshifted character of the key, 0 for special keys
    char ch;            // character with SHIFT applied, 0 for special keys
    KeySpecial special;
    bool fn;
    bool shift;
    bool ctrl;
    bool alt;
};

void keyboardBegin();
void keyboardPoll();                 // scan + debounce, call every few ms
bool keyboardNext(KeyEvent& out);    // pops queued key press events
bool keyboardHeld(char base);        // is the key with this base char down?

bool buttonG0Held();

} // namespace hal
