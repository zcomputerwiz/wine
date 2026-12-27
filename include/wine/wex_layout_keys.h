/*
 * WineExplorer Desktop Environment - wex_layout_keys.h
 *
 * Which virtual key a key has in the keyboard layouts of Windows, for winex11.drv and winewayland.drv. Linux says which
 * character a key has; the virtual key depends on the country's layout too, above all for the signs: + is VK_OEM_PLUS on the
 * key right of P in Germany and left of Backspace in France. Measured on Windows 11 with MapVirtualKeyEx; Bosnia and
 * Montenegro, which it did not have, are taken to be as Croatia and Serbia.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
#ifndef __WINE_WEX_LAYOUT_KEYS_H
#define __WINE_WEX_LAYOUT_KEYS_H

#define WEX_LAYOUT_SCANS 0x57  /* the scan codes that can have another virtual key in another layout are below this */

/* the place of a scan code in the tables, -1 if it has none */
static inline int wex_layout_key_index( unsigned int scan )
{
    if (scan >= 0x02 && scan <= 0x0d) return scan - 0x02;       /* 1 to the key before Backspace */
    if (scan >= 0x10 && scan <= 0x1b) return scan - 0x10 + 12;  /* the row of Q */
    if (scan >= 0x1e && scan <= 0x29) return scan - 0x1e + 24;  /* the row of A, and the key before 1 */
    if (scan >= 0x2b && scan <= 0x35) return scan - 0x2b + 36;  /* the key beside Return, and the row of Z */
    if (scan == 0x56) return 47;                                /* the key beside the left Shift key */
    return -1;
}

/* The virtual key of a scan code; 0 if the layout does not say. */
static inline unsigned short wex_layout_vkey( const char *keys, unsigned int scan )
{
    int index = wex_layout_key_index( scan );

    if (scan == 0x73) return VK_ABNT_C1;
    if (index == -1) return 0;
    switch (keys[index])  /* letters and digits are their own virtual keys, a sign is the key that has it in the US layout */
    {
    case ';':  return VK_OEM_1;
    case '=':  return VK_OEM_PLUS;
    case ',':  return VK_OEM_COMMA;
    case '-':  return VK_OEM_MINUS;
    case '.':  return VK_OEM_PERIOD;
    case '/':  return VK_OEM_2;
    case '`':  return VK_OEM_3;
    case '[':  return VK_OEM_4;
    case '\\': return VK_OEM_5;
    case ']':  return VK_OEM_6;
    case '\'': return VK_OEM_7;
    case '!':  return VK_OEM_8;
    case '<':  return VK_OEM_102;
    }
    return keys[index];
}

/* The virtual keys of a layout of xkb, "de" or "de:nodeadkeys"; NULL if Windows has none like it. letters has the letter
 * 'A' to 'Z' that a key types, by scan code, and 0 for other keys. A country can have several layouts: the one counts whose
 * letters are where the keyboard has them. */
static inline const char *wex_layout_keys( const char *layout, const unsigned char letters[WEX_LAYOUT_SCANS] )
{
    static const struct
    {
        const char *names;    /* layouts of xkb */
        const char *variant;  /* only this one, if not NULL */
        const char *keys;
    } layouts[] =
    {
        { "us lt lv ro mt cn tw mao", NULL,  "1234567890-=" "QWERTYUIOP[]" "ASDFGHJKL;'`" "\\ZXCVBNM,./" "<" }, /* 00000409 */
        { "us", NULL,                        "1234567890[]" "',.PYFGCRL/=" "AOEUIDHTNS-`" "\\;QJKXBMWVZ" "<" }, /* 00010409 */
        { "us", NULL,                        "1234567890-=" "QWFPGJLUY;[]" "ARSTDHNEIO'`" "\\ZXCVBKM,./" "<" }, /* 00060409 */
        { "gb ie az", NULL,                  "1234567890-=" "QWERTYUIOP[]" "ASDFGHJKL;`!" "'ZXCVBNM,./" "\\" }, /* 00000809 */
        { "de at", NULL,                     "1234567890[]" "QWERTZUIOP;=" "ASDFGHJKL`'\\" "/YXCVBNM,.-" "<" }, /* 00000407 */
        { "ch", NULL,                        "1234567890[]" "QWERTZUIOP;`" "ASDFGHJKL'\\/" "!YXCVBNM,.-" "<" }, /* 00000807 */
        { "fr", NULL,                        "1234567890[=" "AZERTYUIOP];" "QSDFGHJKLM`'" "\\WXCVBN,./!" "<" }, /* 0000040c */
        { "be", NULL,                        "1234567890[-" "AZERTYUIOP];" "QSDFGHJKLM`'" "\\WXCVBN,./=" "<" }, /* 0000080c */
        { "es latam it", NULL,               "1234567890[]" "QWERTYUIOP;=" "ASDFGHJKL`'\\" "/ZXCVBNM,.-" "<" }, /* 0000040a */
        { "dk no se fi is fo", NULL,         "1234567890=[" "QWERTYUIOP];" "ASDFGHJKL`'\\" "/ZXCVBNM,.-" "<" }, /* 00000406 */
        { "nl am", NULL,                     "1234567890[/" "QWERTYUIOP];" "ASDFGHJKL=`'" "\\ZXCVBNM,.-" "<" }, /* 00000413 */
        { "pt", NULL,                        "1234567890[]" "QWERTYUIOP=;" "ASDFGHJKL`'\\" "/ZXCVBNM,.-" "<" }, /* 00000816 */
        { "br", NULL,                        "1234567890-=" "QWERTYUIOP[]" "ASDFGHJKL;'`" "\\ZXCVBNM,./" "<" }, /* 00010416 */
        { "cz", NULL,                        "1234567890=/" "QWERTZUIOP[]" "ASDFGHJKL;'`" "\\YXCVBNM,.-" "<" }, /* 00000405 */
        { "cz sk", NULL,                     "1234567890-=" "QWERTYUIOP[]" "ASDFGHJKL;'`" "\\ZXCVBNM,./" "<" }, /* 00010405 */
        { "sk", NULL,                        "1234567890/!" "QWERTZUIOP[]" "ASDFGHJKL;'`" "\\YXCVBNM,.-" "<" }, /* 0000041b */
        { "hu", NULL,                        "123456789`/=" "QWERTZUIOP[]" "ASDFGHJKL;'0" "\\YXCVBNM,.-" "<" }, /* 0000040e */
        { "hu", NULL,                        "123456789`-=" "QWERTYUIOP[]" "ASDFGHJKL;'0" "\\ZXCVBNM,./" "<" }, /* 0001040e */
        { "rs", NULL,                        "1234567890-=" "QWERTYUIOP[]" "ASDFGHJKL;'`" "\\ZXCVBNM,./" "<" }, /* 00000c1a */
        { "si hr ba rs me", NULL,            "1234567890/=" "QWERTZUIOP[]" "ASDFGHJKL;'`" "\\YXCVBNM,.-" "<" }, /* 00000424 */
        { "al", NULL,                        "1234567890-=" "QWERTZUIOP[]" "ASDFGHJKL;'`" "\\YXCVBNM,./" "<" }, /* 0000041c */
        { "pl", NULL,                        "1234567890-=" "QWERTYUIOP[]" "ASDFGHJKL;'`" "\\ZXCVBNM,./" "<" }, /* 00000415 */
        { "pl", NULL,                        "1234567890=/" "QWERTZUIOP[]" "ASDFGHJKL;'`" "\\YXCVBNM,.-" "<" }, /* 00010415 */
        { "tr", NULL,                        "1234567890!-" "QWERTYUIOP[]" "ASDFGHJKL;'`" ",ZXCVBNM/\\." "<" }, /* 0000041f */
        { "tr", NULL,                        "1234567890=-" "FG;IODRNHPQW" "U[EA]TKMLY'`" "XJ\\VC/ZSB.," "<" }, /* 0001041f */
        { "ee", NULL,                        "1234567890-=" "QWERTYUIOP`[" "ASDFGHJKL;/'" "\\ZXCVBNM,.]" "<" }, /* 00000425 */
        { "bg", "phonetic",                  "1234567890/=" "QWERTYUIOP[]" "ASDFGHJKL;'`" "\\ZXCVBNM,.-" "<" }, /* 00020402 */
        { "bg", "bds",                       "1234567890-." ",WERTYUIOP[]" "ASDFGHJKL;'`" "\\ZXCVBNM!Q/" "<" }, /* 00000402 */
        { "ca", "eng",                       "1234567890-=" "QWERTYUIOP[]" "ASDFGHJKL;'`" "\\ZXCVBNM,./" "<" }, /* 00000409 */
        { "ca", NULL,                        "1234567890-=" "QWERTYUIOP[]" "ASDFGHJKL;`'" "\\ZXCVBNM,./" "<" }, /* 00000c0c */
    };
    const char *variant = strchr( layout, ':' ), *name;
    size_t len = variant ? variant - layout : strlen( layout );
    unsigned int i, scan;
    int index;

    if (!variant++ || !*variant || !strcmp( variant, "(null)" )) variant = !strncmp( layout, "bg", len ) ? "bds" : "";
    if (!strcmp( variant, "us" ))  /* the US layout with a few characters of the country */
    {
        layout = "us";
        len = 2;
    }

    for (i = 0; i < sizeof(layouts) / sizeof(layouts[0]); i++)
    {
        for (name = layouts[i].names; name; name = strchr( name, ' ' ))
        {
            if (*name == ' ') name++;
            if (!strncmp( name, layout, len ) && (!name[len] || name[len] == ' ')) break;
        }
        if (!name || (layouts[i].variant && strcmp( layouts[i].variant, variant ))) continue;

        for (scan = 0; scan < WEX_LAYOUT_SCANS; scan++)
        {
            if (!letters[scan] || (index = wex_layout_key_index( scan )) == -1) continue;
            /* a letter on a key that is a sign on Windows does not count: that is so with i in Turkey */
            if (layouts[i].keys[index] >= 'A' && layouts[i].keys[index] <= 'Z' && layouts[i].keys[index] != letters[scan]) break;
        }
        if (scan == WEX_LAYOUT_SCANS) return layouts[i].keys;
    }
    return NULL;
}

#endif /* __WINE_WEX_LAYOUT_KEYS_H */
