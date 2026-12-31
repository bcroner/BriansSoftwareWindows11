// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Brian Croner / Brians Software

#include "keyboard.hpp"
#include "compositor.hpp"
#include "kutil.hpp"

namespace {

using namespace BriansKernel;

constexpr uint32_t QUEUE = 256;
volatile uint8_t  g_queue[QUEUE];
volatile uint32_t g_head = 0, g_tail = 0;

bool g_shift = false, g_ctrl = false, g_alt = false, g_caps = false, g_extended = false;

struct KeyDef { uint8_t vk; char plain; char shifted; };

// Scancode set 1, US layout.
constexpr KeyDef KEYS[0x59] = {
    {0,0,0}, {VK_ESCAPE,27,27}, {'1','1','!'}, {'2','2','@'}, {'3','3','#'}, {'4','4','$'}, {'5','5','%'}, {'6','6','^'},
    {'7','7','&'}, {'8','8','*'}, {'9','9','('}, {'0','0',')'}, {0xBD,'-','_'}, {0xBB,'=','+'}, {VK_BACK,'\b','\b'}, {VK_TAB,'\t','\t'},
    {'Q','q','Q'}, {'W','w','W'}, {'E','e','E'}, {'R','r','R'}, {'T','t','T'}, {'Y','y','Y'}, {'U','u','U'}, {'I','i','I'},
    {'O','o','O'}, {'P','p','P'}, {0xDB,'[','{'}, {0xDD,']','}'}, {VK_RETURN,'\r','\r'}, {VK_CONTROL,0,0}, {'A','a','A'}, {'S','s','S'},
    {'D','d','D'}, {'F','f','F'}, {'G','g','G'}, {'H','h','H'}, {'J','j','J'}, {'K','k','K'}, {'L','l','L'}, {0xBA,';',':'},
    {0xDE,'\'','"'}, {0xC0,'`','~'}, {VK_SHIFT,0,0}, {0xDC,'\\','|'}, {'Z','z','Z'}, {'X','x','X'}, {'C','c','C'}, {'V','v','V'},
    {'B','b','B'}, {'N','n','N'}, {'M','m','M'}, {0xBC,',','<'}, {0xBE,'.','>'}, {0xBF,'/','?'}, {VK_SHIFT,0,0}, {0x6A,'*','*'},
    {VK_MENU,0,0}, {VK_SPACE,' ',' '}, {VK_CAPITAL,0,0}, {VK_F1,0,0}, {0x71,0,0}, {0x72,0,0}, {VK_F4,0,0}, {0x74,0,0},
    {0x75,0,0}, {0x76,0,0}, {0x77,0,0}, {0x78,0,0}, {0x79,0,0}, {0x90,0,0}, {0x91,0,0}, {0x67,'7','7'},
    {0x68,'8','8'}, {0x69,'9','9'}, {0x6D,'-','-'}, {0x64,'4','4'}, {0x65,'5','5'}, {0x66,'6','6'}, {0x6B,'+','+'}, {0x61,'1','1'},
    {0x62,'2','2'}, {0x63,'3','3'}, {0x60,'0','0'}, {0x6E,'.','.'}, {0,0,0}, {0,0,0}, {0,0,0}, {0x7A,0,0},
    {0x7B,0,0}
};

KeyDef extended_key(uint8_t code) {
    switch (code) {
        case 0x1C: return { VK_RETURN, '\r', '\r' };
        case 0x1D: return { VK_CONTROL, 0, 0 };
        case 0x35: return { 0x6F, '/', '/' };
        case 0x38: return { VK_MENU, 0, 0 };
        case 0x47: return { VK_HOME, 0, 0 };
        case 0x48: return { VK_UP, 0, 0 };
        case 0x49: return { VK_PRIOR, 0, 0 };
        case 0x4B: return { VK_LEFT, 0, 0 };
        case 0x4D: return { VK_RIGHT, 0, 0 };
        case 0x4F: return { VK_END, 0, 0 };
        case 0x50: return { VK_DOWN, 0, 0 };
        case 0x51: return { VK_NEXT, 0, 0 };
        case 0x52: return { VK_INSERT, 0, 0 };
        case 0x53: return { VK_DELETE, 0, 0 };
        case 0x5B: case 0x5C: return { VK_LWIN, 0, 0 };
        default:   return { 0, 0, 0 };
    }
}

} // namespace

namespace BriansKernel {

void keyboard_init() {
    for (int i = 0; i < 64 && (inb(0x64) & 0x01); ++i) (void)inb(0x60);
}

void keyboard_handle_irq() {
    uint8_t code = inb(0x60);
    uint32_t next = (g_head + 1) % QUEUE;
    if (next != g_tail) {
        g_queue[g_head] = code;
        g_head = next;
    }
    compositor_wake();
}

bool keyboard_poll(KeyEvent& out) {
    while (g_tail != g_head) {
        uint8_t code = g_queue[g_tail];
        g_tail = (g_tail + 1) % QUEUE;
        if (code == 0xE0) { g_extended = true; continue; }
        bool down = !(code & 0x80);
        code &= 0x7F;
        KeyDef k{};
        if (g_extended) k = extended_key(code);
        else if (code < sizeof(KEYS) / sizeof(KEYS[0])) k = KEYS[code];
        g_extended = false;
        if (!k.vk) continue;

        if (k.vk == VK_SHIFT) g_shift = down;
        if (k.vk == VK_CONTROL) g_ctrl = down;
        if (k.vk == VK_MENU) g_alt = down;
        if (k.vk == VK_CAPITAL && down) g_caps = !g_caps;

        bool letter = k.vk >= 'A' && k.vk <= 'Z';
        char ch = (g_shift != (g_caps && letter)) ? k.shifted : k.plain;
        if (g_ctrl) ch = letter ? static_cast<char>(k.vk - 'A' + 1) : 0;
        if (g_alt) ch = 0;
        out = { k.vk, down ? ch : '\0', down, g_shift, g_ctrl, g_alt };
        return true;
    }
    return false;
}

} // namespace BriansKernel
