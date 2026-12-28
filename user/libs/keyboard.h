#ifndef STUBID_KEYBOARD_H
#define STUBID_KEYBOARD_H

/*
 * StubidOS special key codes returned by getchar()/getc()/fgetc().
 * Printable ASCII keys return their ASCII value.
 */

enum {
    KEY_EOF = -1,

    KEY_ESCAPE    = -2,
    KEY_BACKSPACE = -3,
    KEY_ENTER     = '\n',
    KEY_TAB       = '\t',

    KEY_F1  = -10,
    KEY_F2  = -11,
    KEY_F3  = -12,
    KEY_F4  = -13,
    KEY_F5  = -14,
    KEY_F6  = -15,
    KEY_F7  = -16,
    KEY_F8  = -17,
    KEY_F9  = -18,
    KEY_F10 = -19,
    KEY_F11 = -20,
    KEY_F12 = -21,

    KEY_UP        = -30,
    KEY_DOWN      = -31,
    KEY_LEFT      = -32,
    KEY_RIGHT     = -33,
    KEY_HOME      = -34,
    KEY_END       = -35,
    KEY_PAGE_UP   = -36,
    KEY_PAGE_DOWN = -37,
    KEY_INSERT    = -38,
    KEY_DELETE    = -39,

    KEY_LEFT_SHIFT  = -40,
    KEY_RIGHT_SHIFT = -41,
    KEY_LEFT_CTRL   = -42,
    KEY_RIGHT_CTRL  = -43,
    KEY_LEFT_ALT    = -44,
    KEY_RIGHT_ALT   = -45,
    KEY_CAPS_LOCK   = -46,
    KEY_NUM_LOCK    = -47,
    KEY_SCROLL_LOCK = -48,

    KEY_KP_0 = -60,
    KEY_KP_1 = -61,
    KEY_KP_2 = -62,
    KEY_KP_3 = -63,
    KEY_KP_4 = -64,
    KEY_KP_5 = -65,
    KEY_KP_6 = -66,
    KEY_KP_7 = -67,
    KEY_KP_8 = -68,
    KEY_KP_9 = -69,
    KEY_KP_DOT   = -70,
    KEY_KP_PLUS  = -71,
    KEY_KP_MINUS = -72,
    KEY_KP_STAR  = -73,
    KEY_KP_SLASH = -74,
    KEY_KP_ENTER = -75
};

#endif /* STUBID_KEYBOARD_H */
