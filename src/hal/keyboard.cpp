#include "keyboard.h"

#include <driver/gpio.h>
#include <rom/ets_sys.h>
#include <soc/gpio_reg.h>

#include "board.h"

namespace hal {

namespace {

constexpr int ROWS = 4;
constexpr int COLS = 14;
constexpr char SP = 0;   // special key marker in the char tables

// Unshifted / shifted characters per key. Special keys are resolved below.
constexpr char NORMAL[ROWS][COLS + 1] = {
    "`1234567890-=\0",
    "\0qwertyuiop[]\\",
    "\0\0asdfghjkl;'\0",
    "\0\0\0zxcvbnm,./ ",
};
constexpr char SHIFTED[ROWS][COLS + 1] = {
    "~!@#$%^&*()_+\0",
    "\0QWERTYUIOP{}|",
    "\0\0ASDFGHJKL:\"\0",
    "\0\0\0ZXCVBNM<>? ",
};

KeySpecial specialAt(int row, int col)
{
    if (row == 0 && col == 13) return KeySpecial::BACKSPACE;
    if (row == 1 && col == 0) return KeySpecial::TAB;
    if (row == 2 && col == 0) return KeySpecial::FN;
    if (row == 2 && col == 1) return KeySpecial::SHIFT;
    if (row == 2 && col == 13) return KeySpecial::ENTER;
    if (row == 3 && col == 0) return KeySpecial::CTRL;
    if (row == 3 && col == 1) return KeySpecial::OPT;
    if (row == 3 && col == 2) return KeySpecial::ALT;
    return KeySpecial::NONE;
}

inline int bitIndex(int row, int col) { return row * COLS + col; }

uint32_t s_addrMask[8][2];   // [row address][0=set mask, 1=clear mask]
uint32_t s_colMask[7];
uint64_t s_stable = 0;
uint64_t s_candidate = 0;

constexpr int QUEUE_LEN = 16;
KeyEvent s_queue[QUEUE_LEN];
uint8_t s_head = 0, s_tail = 0;

uint64_t scanRaw()
{
    uint64_t state = 0;
    for (int addr = 0; addr < 8; ++addr) {
        REG_WRITE(GPIO_OUT_W1TS_REG, s_addrMask[addr][0]);
        REG_WRITE(GPIO_OUT_W1TC_REG, s_addrMask[addr][1]);
        ets_delay_us(3);   // decoder + pull up settle
        const uint32_t in = REG_READ(GPIO_IN_REG);

        // Decoder output 0..3 and 4..7 share a physical row; columns map to
        // even (outputs 4..7) or odd (outputs 0..3) key positions.
        const int row = 3 - (addr & 3);
        for (int c = 0; c < 7; ++c) {
            if (in & s_colMask[c]) continue;   // pulled up: not pressed
            const int col = (addr > 3) ? 2 * c : 2 * c + 1;
            state |= 1ULL << bitIndex(row, col);
        }
    }
    return state;
}

bool isDown(uint64_t state, int row, int col) { return state & (1ULL << bitIndex(row, col)); }

void push(const KeyEvent& e)
{
    const uint8_t next = (s_head + 1) % QUEUE_LEN;
    if (next == s_tail) return;   // full: drop
    s_queue[s_head] = e;
    s_head = next;
}

} // namespace

void keyboardBegin()
{
    uint64_t outMask = 0;
    for (gpio_num_t p : board::KB_ADDR) outMask |= 1ULL << p;
    gpio_config_t out = {};
    out.pin_bit_mask = outMask;
    out.mode = GPIO_MODE_OUTPUT;
    gpio_config(&out);

    uint64_t inMask = 0;
    for (gpio_num_t p : board::KB_COL) inMask |= 1ULL << p;
    inMask |= 1ULL << board::BUTTON_G0;
    gpio_config_t in = {};
    in.pin_bit_mask = inMask;
    in.mode = GPIO_MODE_INPUT;
    in.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&in);

    // Precompute register masks: all keyboard pins are below GPIO32.
    for (int addr = 0; addr < 8; ++addr) {
        uint32_t set = 0, clr = 0;
        for (int b = 0; b < 3; ++b) {
            const uint32_t m = 1u << board::KB_ADDR[b];
            if (addr & (1 << b)) set |= m; else clr |= m;
        }
        s_addrMask[addr][0] = set;
        s_addrMask[addr][1] = clr;
    }
    for (int c = 0; c < 7; ++c) s_colMask[c] = 1u << board::KB_COL[c];
}

void keyboardPoll()
{
    const uint64_t raw = scanRaw();

    // Accept a new state only after two identical consecutive scans.
    if (raw != s_candidate) {
        s_candidate = raw;
        return;
    }
    const uint64_t pressed = raw & ~s_stable;
    s_stable = raw;
    if (!pressed) return;

    const bool fn = isDown(raw, 2, 0);
    const bool shift = isDown(raw, 2, 1);
    const bool ctrl = isDown(raw, 3, 0);
    const bool alt = isDown(raw, 3, 2);

    for (int row = 0; row < ROWS; ++row) {
        for (int col = 0; col < COLS; ++col) {
            if (!(pressed & (1ULL << bitIndex(row, col)))) continue;
            const KeySpecial sp = specialAt(row, col);
            // Modifiers alone are not events.
            if (sp == KeySpecial::FN || sp == KeySpecial::SHIFT || sp == KeySpecial::CTRL ||
                sp == KeySpecial::OPT || sp == KeySpecial::ALT) continue;

            KeyEvent e = {};
            e.special = sp;
            e.fn = fn;
            e.shift = shift;
            e.ctrl = ctrl;
            e.alt = alt;
            if (sp == KeySpecial::NONE) {
                e.base = NORMAL[row][col];
                e.ch = shift ? SHIFTED[row][col] : e.base;
                if (e.base == SP) continue;
            }
            push(e);
        }
    }
}

bool keyboardNext(KeyEvent& out)
{
    if (s_tail == s_head) return false;
    out = s_queue[s_tail];
    s_tail = (s_tail + 1) % QUEUE_LEN;
    return true;
}

bool keyboardHeld(char base)
{
    for (int row = 0; row < ROWS; ++row)
        for (int col = 0; col < COLS; ++col)
            if (NORMAL[row][col] == base && isDown(s_stable, row, col)) return true;
    return false;
}

bool buttonG0Held()
{
    return gpio_get_level(board::BUTTON_G0) == 0;
}

} // namespace hal
