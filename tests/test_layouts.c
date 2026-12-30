#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hid_layouts.h"

int main(void)
{
    /* Verify US maps every printable ASCII 0x20..0x7E */
    hid_stroke_t st;
    for (int c = 0x20; c <= 0x7E; ++c) {
        assert(hid_layout_map(LAYOUT_US, (char)c, &st));
        assert(st.usage != 0);
    }
    assert(hid_layout_map(LAYOUT_US, '\t', &st) && st.usage == NK_HID_KEY_TAB);
    assert(hid_layout_map(LAYOUT_US, '\n', &st) && st.usage == NK_HID_KEY_ENTER);

    /* UK swaps '"' / '@' / '#' / '\\' */
    assert(hid_layout_map(LAYOUT_UK, '@', &st) && st.usage == 0x34 && st.mod == HID_MOD_LSHIFT);
    assert(hid_layout_map(LAYOUT_UK, '"', &st) && st.usage == 0x1F && st.mod == HID_MOD_LSHIFT);
    assert(hid_layout_map(LAYOUT_UK, '\\', &st) && st.usage == 0x64);

    /* DE swaps Y/Z and maps '@' to AltGr+Q, rejects dead-key '^' */
    assert(hid_layout_map(LAYOUT_DE, 'y', &st) && st.usage == 0x1D);
    assert(hid_layout_map(LAYOUT_DE, 'z', &st) && st.usage == 0x1C);
    assert(hid_layout_map(LAYOUT_DE, '@', &st) && st.mod == HID_MOD_RALT && st.usage == 0x14);
    char bad = 0;
    assert(!hid_layout_validate(LAYOUT_DE, "abc^def", &bad) && bad == '^');

    /* FR swaps A/Q, Z/W, shifted digits */
    assert(hid_layout_map(LAYOUT_FR, 'a', &st) && st.usage == 0x14);
    assert(hid_layout_map(LAYOUT_FR, '1', &st) && st.mod == HID_MOD_LSHIFT && st.usage == 0x1E);
    assert(!hid_layout_validate(LAYOUT_FR, "ok~bad", &bad) && bad == '~');

    /* ES maps '@' to AltGr+2 and rejects dead keys */
    assert(hid_layout_map(LAYOUT_ES, '@', &st) && st.mod == HID_MOD_RALT && st.usage == 0x1F);
    assert(!hid_layout_validate(LAYOUT_ES, "no`way", &bad) && bad == '`');

    /* Control chars other than tab/newline rejected everywhere */
    assert(!hid_layout_validate(LAYOUT_US, "bad\x07" "bell", &bad) && bad == 0x07);

    printf("PASS test_layouts (US/UK/DE/FR/ES ASCII + dead-key & ctrl guards)\n");
    return 0;
}
