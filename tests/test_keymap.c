#include <assert.h>
#include <stdio.h>
#include "ns_keymap.h"

static uint8_t raw_for(int row, int col, int down)
{
    int r = col / 2;
    int c = row + ((col & 1) ? 4 : 0);
    uint8_t k = (uint8_t)(r * 10 + c + 1);
    return down ? (uint8_t)(k | 0x80) : k;
}

int main(void)
{
    ns_key_state_t st = {0};
    ns_keyev_t ev = {0};

    /* Nav ON: ';' ',' '.' '/' act as arrows */
    ns_key_set_nav(1);
    assert(ns_key_decode(&st, raw_for(2, 11, 1), &ev) && ev.pressed && ev.ch == NS_KEY_UP);
    assert(ns_key_decode(&st, raw_for(3, 10, 1), &ev) && ev.pressed && ev.ch == NS_KEY_LEFT);
    assert(ns_key_decode(&st, raw_for(3, 11, 1), &ev) && ev.pressed && ev.ch == NS_KEY_DOWN);
    assert(ns_key_decode(&st, raw_for(3, 12, 1), &ev) && ev.pressed && ev.ch == NS_KEY_RIGHT);

    /* Nav OFF: literal punctuation for passwords */
    ns_key_set_nav(0);
    assert(ns_key_decode(&st, raw_for(2, 11, 1), &ev) && ev.ch == ';');
    assert(ns_key_decode(&st, raw_for(3, 10, 1), &ev) && ev.ch == ',');
    assert(ns_key_decode(&st, raw_for(3, 11, 1), &ev) && ev.ch == '.');
    assert(ns_key_decode(&st, raw_for(3, 12, 1), &ev) && ev.ch == '/');

    /* Shift + 'a' -> 'A', Shift + '2' -> '@' */
    assert(ns_key_decode(&st, raw_for(2, 1, 1), &ev) && st.shift == 1);
    assert(ns_key_decode(&st, raw_for(2, 2, 1), &ev) && ev.ch == 'A');
    assert(ns_key_decode(&st, raw_for(0, 2, 1), &ev) && ev.ch == '@');
    assert(ns_key_decode(&st, raw_for(2, 1, 0), &ev) && st.shift == 0);

    /* Fn + ';' -> UP even with nav OFF */
    assert(ns_key_decode(&st, raw_for(2, 0, 1), &ev) && st.fn == 1);
    assert(ns_key_decode(&st, raw_for(2, 11, 1), &ev) && ev.ch == NS_KEY_UP);
    assert(ns_key_decode(&st, raw_for(2, 0, 0), &ev) && st.fn == 0);

    /* Ctrl + 'l' -> ctrl==1, ch=='l' */
    assert(ns_key_decode(&st, raw_for(3, 0, 1), &ev) && st.ctrl == 1);
    assert(ns_key_decode(&st, raw_for(2, 10, 1), &ev) && ev.ch == 'l' && st.ctrl == 1);
    assert(ns_key_decode(&st, raw_for(3, 0, 0), &ev) && st.ctrl == 0);

    /* Reject raw 0 and out-of-range matrix codes */
    assert(!ns_key_decode(&st, 0x00, &ev));
    assert(!ns_key_decode(&st, 0x80, &ev));
    assert(!ns_key_decode(&st, 0x7F, &ev));

    /* All 56 positions decode cleanly without crashing */
    int seen = 0;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 14; ++c) {
            assert(ns_key_decode(&st, raw_for(r, c, 1), &ev));
            assert(ns_key_decode(&st, raw_for(r, c, 0), &ev));
            ++seen;
        }
    }
    assert(seen == 56);
    printf("PASS test_keymap (56/56 matrix keys + modifiers + nav toggle)\n");
    return 0;
}
