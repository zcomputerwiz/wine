/* WinRT Windows.Globalization.Collation Implementation
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "private.h"

#include "initguid.h"
#define WIDL_using_Windows_Globalization_Collation
#include "windows.globalization.collation.h"

WINE_DEFAULT_DEBUG_CHANNEL(locale);

/*
 * The headings of an alphabetical list: "&" for what comes before the digits, "#" for digits, then the letters of the language.
 * A group begins with its first string and goes on to that of the next one, in the language's sort order; the last group of an
 * alphabet has an empty label. As Windows 11 gives them for the languages below; for some of their regions Windows has only the
 * Latin letters (es-US, sv-AX, ru-UA and others), here they get their language's list. Not done: the East Asian lists (kana, Hangul,
 * Pinyin, strokes), Serbian and Bosnian in Cyrillic, and the other alphabets, whose languages get the Latin letters; Lookup() knows
 * most of them.
 */
struct group
{
    const WCHAR *first;
    const WCHAR *label;
};

static const struct group common_groups[] = { {L"\x0001", L"&"}, {L"\x0f33", L"#"} };

static const struct group latin_groups[] =
{
    {L"a", L"A"}, {L"b", L"B"}, {L"c", L"C"}, {L"d", L"D"}, {L"e", L"E"}, {L"f", L"F"}, {L"g", L"G"}, {L"h", L"H"},
    {L"i", L"I"}, {L"j", L"J"}, {L"k", L"K"}, {L"l", L"L"}, {L"m", L"M"}, {L"n", L"N"}, {L"o", L"O"}, {L"p", L"P"},
    {L"q", L"Q"}, {L"r", L"R"}, {L"s", L"S"}, {L"t", L"T"}, {L"u", L"U"}, {L"v", L"V"}, {L"w", L"W"}, {L"x", L"X"},
    {L"y", L"Y"}, {L"z", L"Z"}, {L"\x0292", L""},
};

static const struct group danish_groups[] =
{
    {L"a", L"A"}, {L"b", L"B"}, {L"c", L"C"}, {L"d", L"D"}, {L"e", L"E"}, {L"f", L"F"}, {L"g", L"G"}, {L"h", L"H"},
    {L"i", L"I"}, {L"j", L"J"}, {L"k", L"K"}, {L"l", L"L"}, {L"m", L"M"}, {L"n", L"N"}, {L"o", L"O"}, {L"p", L"P"},
    {L"q", L"Q"}, {L"r", L"R"}, {L"s", L"S"}, {L"t", L"T"}, {L"u", L"U"}, {L"v", L"V"}, {L"w", L"W"}, {L"x", L"X"},
    {L"y", L"Y"}, {L"z", L"Z"}, {L"\x00e6", L"\x00c6"}, {L"\x00f8", L"\x00d8"}, {L"\x00e5", L"\x00c5"},
    {L"\x01be", L""},
};

static const struct group swedish_groups[] =
{
    {L"a", L"A"}, {L"b", L"B"}, {L"c", L"C"}, {L"d", L"D"}, {L"e", L"E"}, {L"f", L"F"}, {L"g", L"G"}, {L"h", L"H"},
    {L"i", L"I"}, {L"j", L"J"}, {L"k", L"K"}, {L"l", L"L"}, {L"m", L"M"}, {L"n", L"N"}, {L"o", L"O"}, {L"p", L"P"},
    {L"q", L"Q"}, {L"r", L"R"}, {L"s", L"S"}, {L"t", L"T"}, {L"u", L"U"}, {L"v", L"V"}, {L"w", L"W"}, {L"x", L"X"},
    {L"y", L"Y"}, {L"z", L"Z"}, {L"\x00e5", L"\x00c5"}, {L"\x00e4", L"\x00c4"}, {L"\x00f6", L"\x00d6"},
    {L"\x01be", L""},
};

static const struct group spanish_groups[] =
{
    {L"a", L"A"}, {L"b", L"B"}, {L"c", L"C"}, {L"d", L"D"}, {L"e", L"E"}, {L"f", L"F"}, {L"g", L"G"}, {L"h", L"H"},
    {L"i", L"I"}, {L"j", L"J"}, {L"k", L"K"}, {L"l", L"L"}, {L"m", L"M"}, {L"n", L"N"}, {L"\x00f1", L"\x00d1"},
    {L"o", L"O"}, {L"p", L"P"}, {L"q", L"Q"}, {L"r", L"R"}, {L"s", L"S"}, {L"t", L"T"}, {L"u", L"U"}, {L"v", L"V"},
    {L"w", L"W"}, {L"x", L"X"}, {L"y", L"Y"}, {L"z", L"Z"}, {L"\x0292", L""},
};

static const struct group polish_groups[] =
{
    {L"a", L"A"}, {L"\x0105", L"\x0104"}, {L"b", L"B"}, {L"c", L"C"}, {L"\x0107", L"\x0106"}, {L"d", L"D"},
    {L"e", L"E"}, {L"\x0119", L"\x0118"}, {L"f", L"F"}, {L"g", L"G"}, {L"h", L"H"}, {L"i", L"I"}, {L"j", L"J"},
    {L"k", L"K"}, {L"l", L"L"}, {L"\x0142", L"\x0141"}, {L"m", L"M"}, {L"n", L"N"}, {L"\x0144", L"\x0143"},
    {L"o", L"O"}, {L"\x00f3", L"\x00d3"}, {L"p", L"P"}, {L"q", L"Q"}, {L"r", L"R"}, {L"s", L"S"},
    {L"\x015b", L"\x015a"}, {L"t", L"T"}, {L"u", L"U"}, {L"v", L"V"}, {L"w", L"W"}, {L"x", L"X"}, {L"y", L"Y"},
    {L"z", L"Z"}, {L"\x017a", L"\x0179"}, {L"\x017c", L"\x017b"}, {L"\x01be", L""},
};

static const struct group czech_groups[] =
{
    {L"a", L"A"}, {L"b", L"B"}, {L"c", L"C"}, {L"\x010d", L"\x010c"}, {L"d", L"D"}, {L"e", L"E"}, {L"f", L"F"},
    {L"g", L"G"}, {L"h", L"H"}, {L"ch", L"Ch"}, {L"i", L"I"}, {L"j", L"J"}, {L"k", L"K"}, {L"l", L"L"}, {L"m", L"M"},
    {L"n", L"N"}, {L"o", L"O"}, {L"p", L"P"}, {L"q", L"Q"}, {L"r", L"R"}, {L"\x0159", L"\x0158"}, {L"s", L"S"},
    {L"\x0161", L"\x0160"}, {L"t", L"T"}, {L"u", L"U"}, {L"v", L"V"}, {L"w", L"W"}, {L"x", L"X"}, {L"y", L"Y"},
    {L"z", L"Z"}, {L"\x017e", L"\x017d"}, {L"\x01be", L""},
};

static const struct group turkish_groups[] =
{
    {L"a", L"A"}, {L"b", L"B"}, {L"c", L"C"}, {L"\x00e7", L"\x00c7"}, {L"d", L"D"}, {L"e", L"E"}, {L"f", L"F"},
    {L"g", L"G"}, {L"\x011f", L"\x011e"}, {L"h", L"H"}, {L"\x0131", L"I"}, {L"i", L"\x0130"}, {L"j", L"J"},
    {L"k", L"K"}, {L"l", L"L"}, {L"m", L"M"}, {L"n", L"N"}, {L"o", L"O"}, {L"\x00f6", L"\x00d6"}, {L"p", L"P"},
    {L"r", L"R"}, {L"s", L"S"}, {L"\x015f", L"\x015e"}, {L"t", L"T"}, {L"u", L"U"}, {L"\x00fc", L"\x00dc"},
    {L"v", L"V"}, {L"y", L"Y"}, {L"z", L"Z"}, {L"\x0292", L""},
};

static const struct group croatian_groups[] =
{
    {L"a", L"A"}, {L"b", L"B"}, {L"c", L"C"}, {L"\x010d", L"\x010c"}, {L"\x0107", L"\x0106"}, {L"d", L"D"},
    {L"\x01c6", L"\x01c5"}, {L"\x0111", L"\x0110"}, {L"e", L"E"}, {L"f", L"F"}, {L"g", L"G"}, {L"h", L"H"},
    {L"i", L"I"}, {L"j", L"J"}, {L"k", L"K"}, {L"l", L"L"}, {L"\x01c9", L"\x01c8"}, {L"m", L"M"}, {L"n", L"N"},
    {L"\x01cc", L"\x01cb"}, {L"o", L"O"}, {L"p", L"P"}, {L"r", L"R"}, {L"s", L"S"}, {L"\x0161", L"\x0160"},
    {L"t", L"T"}, {L"u", L"U"}, {L"v", L"V"}, {L"z", L"Z"}, {L"\x017e", L"\x017d"}, {L"\x01be", L""},
};

static const struct group russian_groups[] =
{
    {L"\x0430", L"\x0410"}, {L"\x0431", L"\x0411"}, {L"\x0432", L"\x0412"}, {L"\x0433", L"\x0413"},
    {L"\x0434", L"\x0414"}, {L"\x0435", L"\x0415, \x0401"}, {L"\x0436", L"\x0416"}, {L"\x0437", L"\x0417"},
    {L"\x0438", L"\x0418"}, {L"\x0439", L"\x0419"}, {L"\x043a", L"\x041a"}, {L"\x043b", L"\x041b"},
    {L"\x043c", L"\x041c"}, {L"\x043d", L"\x041d"}, {L"\x043e", L"\x041e"}, {L"\x043f", L"\x041f"},
    {L"\x0440", L"\x0420"}, {L"\x0441", L"\x0421"}, {L"\x0442", L"\x0422"}, {L"\x0443", L"\x0423"},
    {L"\x0444", L"\x0424"}, {L"\x0445", L"\x0425"}, {L"\x0446", L"\x0426"}, {L"\x0447", L"\x0427"},
    {L"\x0448", L"\x0428"}, {L"\x0449", L"\x0429"}, {L"\x044a", L"\x042a"}, {L"\x044b", L"\x042b"},
    {L"\x044c", L"\x042c"}, {L"\x044d", L"\x042d"}, {L"\x044e", L"\x042e"}, {L"\x044f", L"\x042f"}, {L"\x0519", L""},
};

static const struct group ukrainian_groups[] =
{
    {L"\x0430", L"\x0410"}, {L"\x0431", L"\x0411"}, {L"\x0432", L"\x0412"}, {L"\x0433", L"\x0413"},
    {L"\x0491", L"\x0490"}, {L"\x0434", L"\x0414"}, {L"\x0435", L"\x0415"}, {L"\x0454", L"\x0404"},
    {L"\x0436", L"\x0416"}, {L"\x0437", L"\x0417"}, {L"\x0438", L"\x0418"}, {L"\x0456", L"\x0406"},
    {L"\x0457", L"\x0407"}, {L"\x0439", L"\x0419"}, {L"\x043a", L"\x041a"}, {L"\x043b", L"\x041b"},
    {L"\x043c", L"\x041c"}, {L"\x043d", L"\x041d"}, {L"\x043e", L"\x041e"}, {L"\x043f", L"\x041f"},
    {L"\x0440", L"\x0420"}, {L"\x0441", L"\x0421"}, {L"\x0442", L"\x0422"}, {L"\x0443", L"\x0423"},
    {L"\x0444", L"\x0424"}, {L"\x0445", L"\x0425"}, {L"\x0446", L"\x0426"}, {L"\x0447", L"\x0427"},
    {L"\x0448", L"\x0428"}, {L"\x0449", L"\x0429"}, {L"\x044c", L"\x042c"}, {L"\x044e", L"\x042e"},
    {L"\x044f", L"\x042f"}, {L"\x0519", L""},
};

static const struct group bulgarian_groups[] =
{
    {L"\x0430", L"\x0410"}, {L"\x0431", L"\x0411"}, {L"\x0432", L"\x0412"}, {L"\x0433", L"\x0413"},
    {L"\x0434", L"\x0414"}, {L"\x0435", L"\x0415"}, {L"\x0436", L"\x0416"}, {L"\x0437", L"\x0417"},
    {L"\x0438", L"\x0418"}, {L"\x0439", L"\x0419"}, {L"\x043a", L"\x041a"}, {L"\x043b", L"\x041b"},
    {L"\x043c", L"\x041c"}, {L"\x043d", L"\x041d"}, {L"\x043e", L"\x041e"}, {L"\x043f", L"\x041f"},
    {L"\x0440", L"\x0420"}, {L"\x0441", L"\x0421"}, {L"\x0442", L"\x0422"}, {L"\x0443", L"\x0423"},
    {L"\x0444", L"\x0424"}, {L"\x0445", L"\x0425"}, {L"\x0446", L"\x0426"}, {L"\x0447", L"\x0427"},
    {L"\x0448", L"\x0428"}, {L"\x0449", L"\x0429"}, {L"\x044a", L"\x042a"}, {L"\x044c", L"\x042c"},
    {L"\x044e", L"\x042e"}, {L"\x044f", L"\x042f"}, {L"\x0519", L""},
};

static const struct group greek_groups[] =
{
    {L"\x03b1", L"\x0391"}, {L"\x03b2", L"\x0392"}, {L"\x03b3", L"\x0393"}, {L"\x03b4", L"\x0394"},
    {L"\x03b5", L"\x0395"}, {L"\x03b6", L"\x0396"}, {L"\x03b7", L"\x0397"}, {L"\x03b8", L"\x0398"},
    {L"\x03b9", L"\x0399"}, {L"\x03ba", L"\x039a"}, {L"\x03bb", L"\x039b"}, {L"\x03bc", L"\x039c"},
    {L"\x03bd", L"\x039d"}, {L"\x03be", L"\x039e"}, {L"\x03bf", L"\x039f"}, {L"\x03c0", L"\x03a0"},
    {L"\x03c1", L"\x03a1"}, {L"\x03c3", L"\x03a3"}, {L"\x03c4", L"\x03a4"}, {L"\x03c5", L"\x03a5"},
    {L"\x03c6", L"\x03a6"}, {L"\x03c7", L"\x03a7"}, {L"\x03c8", L"\x03a8"}, {L"\x03c9", L"\x03a9"}, {L"\x03db", L""},
};

/* the groups after "&" and "#": those of the Latin letters, and of the language's own alphabet if that is another one */
static const struct
{
    const WCHAR *language;
    const struct group *latin;
    unsigned int latin_count;
    const struct group *own;
    unsigned int own_count;
}
languages[] =
{
    {L"da", danish_groups, ARRAY_SIZE(danish_groups)},
    {L"nb", danish_groups, ARRAY_SIZE(danish_groups)},
    {L"nn", danish_groups, ARRAY_SIZE(danish_groups)},
    {L"no", danish_groups, ARRAY_SIZE(danish_groups)},
    {L"fi", swedish_groups, ARRAY_SIZE(swedish_groups)},
    {L"sv", swedish_groups, ARRAY_SIZE(swedish_groups)},
    {L"es", spanish_groups, ARRAY_SIZE(spanish_groups)},
    {L"pl", polish_groups, ARRAY_SIZE(polish_groups)},
    {L"cs", czech_groups, ARRAY_SIZE(czech_groups)},
    {L"tr", turkish_groups, ARRAY_SIZE(turkish_groups)},
    {L"bs", croatian_groups, ARRAY_SIZE(croatian_groups)},
    {L"hr", croatian_groups, ARRAY_SIZE(croatian_groups)},
    {L"sr", croatian_groups, ARRAY_SIZE(croatian_groups)},
    {L"ru", latin_groups, ARRAY_SIZE(latin_groups), russian_groups, ARRAY_SIZE(russian_groups)},
    {L"uk", latin_groups, ARRAY_SIZE(latin_groups), ukrainian_groups, ARRAY_SIZE(ukrainian_groups)},
    {L"bg", latin_groups, ARRAY_SIZE(latin_groups), bulgarian_groups, ARRAY_SIZE(bulgarian_groups)},
    {L"el", latin_groups, ARRAY_SIZE(latin_groups), greek_groups, ARRAY_SIZE(greek_groups)},
};

struct character_grouping
{
    ICharacterGrouping ICharacterGrouping_iface;
    const struct group *group;
    LONG ref;
};

static inline struct character_grouping *impl_from_ICharacterGrouping( ICharacterGrouping *iface )
{
    return CONTAINING_RECORD( iface, struct character_grouping, ICharacterGrouping_iface );
}

static HRESULT WINAPI grouping_QueryInterface( ICharacterGrouping *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ICharacterGrouping ))
    {
        ICharacterGrouping_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI grouping_AddRef( ICharacterGrouping *iface )
{
    struct character_grouping *impl = impl_from_ICharacterGrouping( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI grouping_Release( ICharacterGrouping *iface )
{
    struct character_grouping *impl = impl_from_ICharacterGrouping( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI grouping_GetIids( ICharacterGrouping *iface, ULONG *iid_count, IID **iids )
{
    static const GUID *const list[] = { &IID_ICharacterGrouping };
    return inspectable_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI grouping_GetRuntimeClassName( ICharacterGrouping *iface, HSTRING *class_name )
{
    return inspectable_get_class_name( RuntimeClass_Windows_Globalization_Collation_CharacterGrouping, class_name );
}

static HRESULT WINAPI grouping_GetTrustLevel( ICharacterGrouping *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI grouping_get_First( ICharacterGrouping *iface, HSTRING *value )
{
    struct character_grouping *impl = impl_from_ICharacterGrouping( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return WindowsCreateString( impl->group->first, wcslen( impl->group->first ), value );
}

static HRESULT WINAPI grouping_get_Label( ICharacterGrouping *iface, HSTRING *value )
{
    struct character_grouping *impl = impl_from_ICharacterGrouping( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return WindowsCreateString( impl->group->label, wcslen( impl->group->label ), value );
}

static const ICharacterGroupingVtbl grouping_vtbl =
{
    grouping_QueryInterface,
    grouping_AddRef,
    grouping_Release,
    /* IInspectable methods */
    grouping_GetIids,
    grouping_GetRuntimeClassName,
    grouping_GetTrustLevel,
    /* ICharacterGrouping methods */
    grouping_get_First,
    grouping_get_Label,
};

static HRESULT grouping_create( const struct group *group, ICharacterGrouping **out )
{
    struct character_grouping *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ICharacterGrouping_iface.lpVtbl = &grouping_vtbl;
    impl->group = group;
    impl->ref = 1;
    *out = &impl->ICharacterGrouping_iface;
    return S_OK;
}

struct character_groupings
{
    ICharacterGroupings ICharacterGroupings_iface;
    IVectorView_CharacterGrouping IVectorView_CharacterGrouping_iface;
    IIterable_CharacterGrouping IIterable_CharacterGrouping_iface;
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    LONG ref;
    UINT32 count;
    ICharacterGrouping *items[1];
};

static inline struct character_groupings *impl_from_ICharacterGroupings( ICharacterGroupings *iface )
{
    return CONTAINING_RECORD( iface, struct character_groupings, ICharacterGroupings_iface );
}

static HRESULT WINAPI groupings_QueryInterface( ICharacterGroupings *iface, REFIID iid, void **out )
{
    struct character_groupings *impl = impl_from_ICharacterGroupings( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ICharacterGroupings ))
        *out = &impl->ICharacterGroupings_iface;
    else if (IsEqualGUID( iid, &IID_IVectorView_CharacterGrouping ))
        *out = &impl->IVectorView_CharacterGrouping_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_CharacterGrouping ))
        *out = &impl->IIterable_CharacterGrouping_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    ICharacterGroupings_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI groupings_AddRef( ICharacterGroupings *iface )
{
    struct character_groupings *impl = impl_from_ICharacterGroupings( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI groupings_Release( ICharacterGroupings *iface )
{
    struct character_groupings *impl = impl_from_ICharacterGroupings( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) ICharacterGrouping_Release( impl->items[i] );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI groupings_GetIids( ICharacterGroupings *iface, ULONG *iid_count, IID **iids )
{
    static const GUID *const list[] = { &IID_ICharacterGroupings, &IID_IVectorView_CharacterGrouping, &IID_IIterable_CharacterGrouping };
    return inspectable_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI groupings_GetRuntimeClassName( ICharacterGroupings *iface, HSTRING *class_name )
{
    return inspectable_get_class_name( RuntimeClass_Windows_Globalization_Collation_CharacterGroupings, class_name );
}

static HRESULT WINAPI groupings_GetTrustLevel( ICharacterGroupings *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

/* the last of the groups whose first string is not after the text */
static const WCHAR *label_in( const WCHAR *locale, const struct group *groups, UINT32 count, const WCHAR *text, UINT32 len )
{
    const WCHAR *label = NULL;
    UINT32 i;

    for (i = 0; i < count; i++)
    {
        if (CompareStringEx( locale, 0, groups[i].first, -1, text, len, NULL, NULL, 0 ) == CSTR_GREATER_THAN) break;
        label = groups[i].label;
    }
    return label;
}

/* the heading of a text in a script that the language's list does not have */
static HRESULT other_script_label( const WCHAR *text, HSTRING *result )
{
    static const WCHAR initials[] = L"\x3131\x3132\x3134\x3137\x3138\x3139\x3141\x3142\x3143\x3145\x3146\x3147\x3148\x3149\x314a"
                                    L"\x314b\x314c\x314d\x314e";
    static const WCHAR han[] = L"\x6f22\x5b57/\x6c49\x5b57";
    const WCHAR *label = NULL;
    WCHAR ch = text[0], base[8], mapped[4];
    int count = IS_SURROGATE_PAIR( text[0], text[1] ) ? 2 : 1, len;

    if ((ch >= 0x3400 && ch <= 0x9fff) || (ch >= 0xf900 && ch <= 0xfaff) || (ch >= 0xd840 && ch <= 0xd888))
        return WindowsCreateString( han, ARRAY_SIZE(han) - 1, result );
    if (ch >= 0xac00 && ch <= 0xd7a3) return WindowsCreateString( initials + (ch - 0xac00) / 588, 1, result );

    /* the letter without its marks (an alef with hamza is under alef, a voiced kana under the plain one) */
    if (!FoldStringW( MAP_COMPOSITE, text, count, base, ARRAY_SIZE(base) )) memcpy( base, text, count * sizeof(WCHAR) );
    else count = IS_SURROGATE_PAIR( base[0], base[1] ) ? 2 : 1;
    ch = base[0];

    /* one heading for these two, unlike in the lists of the languages that have them */
    if (ch == 0x0418 || ch == 0x0438 || ch == 0x0406 || ch == 0x0456) label = L"\x0418, \x0419";
    else if (ch >= 0x400 && ch <= 0x52f) label = label_in( L"ru-RU", russian_groups, ARRAY_SIZE(russian_groups), base, 1 );
    else if (ch >= 0x370 && ch <= 0x3ff) label = label_in( L"el-GR", greek_groups, ARRAY_SIZE(greek_groups), base, 1 );
    if (label && *label) return WindowsCreateString( label, wcslen( label ), result );

    /* a letter of an alphabet without capitals, one that has its own, or what is no letter at all */
    len = LCMapStringEx( LOCALE_NAME_INVARIANT, ch >= 0x30a1 && ch <= 0x30f6 ? LCMAP_HIRAGANA : LCMAP_UPPERCASE, base, count,
                         mapped, ARRAY_SIZE(mapped), NULL, NULL, 0 );
    return len > 0 ? WindowsCreateString( mapped, len, result ) : WindowsCreateString( base, count, result );
}

static HRESULT WINAPI groupings_Lookup( ICharacterGroupings *iface, HSTRING text, HSTRING *result )
{
    struct character_groupings *impl = impl_from_ICharacterGroupings( iface );
    const struct group *group = NULL;
    const WCHAR *str;
    UINT32 i, len;

    TRACE( "iface %p, text %s, result %p.\n", iface, debugstr_hstring( text ), result );

    if (!result) return E_POINTER;
    str = WindowsGetStringRawBuffer( text, &len );
    /* Windows answers something at random */
    if (!len) return WindowsCreateString( NULL, 0, result );

    for (i = 0; i < impl->count; i++)
    {
        const struct group *next = impl_from_ICharacterGrouping( impl->items[i] )->group;
        if (CompareStringEx( impl->locale, 0, next->first, -1, str, len, NULL, NULL, 0 ) == CSTR_GREATER_THAN) break;
        group = next;
    }
    if (!group) group = &common_groups[0];
    if (!group->label[0]) return other_script_label( str, result );
    return WindowsCreateString( group->label, wcslen( group->label ), result );
}

static const ICharacterGroupingsVtbl groupings_vtbl =
{
    groupings_QueryInterface,
    groupings_AddRef,
    groupings_Release,
    /* IInspectable methods */
    groupings_GetIids,
    groupings_GetRuntimeClassName,
    groupings_GetTrustLevel,
    /* ICharacterGroupings methods */
    groupings_Lookup,
};

DEFINE_IINSPECTABLE( groupings_view, IVectorView_CharacterGrouping, struct character_groupings, ICharacterGroupings_iface )

static HRESULT WINAPI groupings_view_GetAt( IVectorView_CharacterGrouping *iface, UINT32 index, ICharacterGrouping **value )
{
    struct character_groupings *impl = impl_from_IVectorView_CharacterGrouping( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    if (index >= impl->count) return E_BOUNDS;
    ICharacterGrouping_AddRef( (*value = impl->items[index]) );
    return S_OK;
}

static HRESULT WINAPI groupings_view_get_Size( IVectorView_CharacterGrouping *iface, UINT32 *value )
{
    struct character_groupings *impl = impl_from_IVectorView_CharacterGrouping( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->count;
    return S_OK;
}

static HRESULT WINAPI groupings_view_IndexOf( IVectorView_CharacterGrouping *iface, ICharacterGrouping *element, UINT32 *index, BOOLEAN *found )
{
    struct character_groupings *impl = impl_from_IVectorView_CharacterGrouping( iface );

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    for (*index = 0; *index < impl->count; (*index)++)
        if ((*found = impl->items[*index] == element)) return S_OK;
    *index = 0;
    *found = FALSE;
    return S_OK;
}

static HRESULT WINAPI groupings_view_GetMany( IVectorView_CharacterGrouping *iface, UINT32 start_index, UINT32 items_size,
                                              ICharacterGrouping **items, UINT32 *count )
{
    struct character_groupings *impl = impl_from_IVectorView_CharacterGrouping( iface );
    UINT32 i;

    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n", iface, start_index, items_size, items, count );

    *count = 0;
    if (start_index > impl->count) return E_BOUNDS;
    for (i = 0; i < items_size && start_index + i < impl->count; i++)
        ICharacterGrouping_AddRef( (items[i] = impl->items[start_index + i]) );
    *count = i;
    return S_OK;
}

static const IVectorView_CharacterGroupingVtbl groupings_view_vtbl =
{
    groupings_view_QueryInterface,
    groupings_view_AddRef,
    groupings_view_Release,
    /* IInspectable methods */
    groupings_view_GetIids,
    groupings_view_GetRuntimeClassName,
    groupings_view_GetTrustLevel,
    /* IVectorView<CharacterGrouping> methods */
    groupings_view_GetAt,
    groupings_view_get_Size,
    groupings_view_IndexOf,
    groupings_view_GetMany,
};

struct groupings_iterator
{
    IIterator_CharacterGrouping IIterator_CharacterGrouping_iface;
    IVectorView_CharacterGrouping *view;
    UINT32 index, count;
    LONG ref;
};

static inline struct groupings_iterator *impl_from_IIterator_CharacterGrouping( IIterator_CharacterGrouping *iface )
{
    return CONTAINING_RECORD( iface, struct groupings_iterator, IIterator_CharacterGrouping_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_CharacterGrouping *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_CharacterGrouping ))
    {
        IIterator_CharacterGrouping_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_CharacterGrouping *iface )
{
    struct groupings_iterator *impl = impl_from_IIterator_CharacterGrouping( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI iterator_Release( IIterator_CharacterGrouping *iface )
{
    struct groupings_iterator *impl = impl_from_IIterator_CharacterGrouping( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_CharacterGrouping_Release( impl->view );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_CharacterGrouping *iface, ULONG *iid_count, IID **iids )
{
    static const GUID *const list[] = { &IID_IIterator_CharacterGrouping };
    return inspectable_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_CharacterGrouping *iface, HSTRING *class_name )
{
    return inspectable_get_class_name( L"Windows.Foundation.Collections.IIterator`1<Windows.Globalization.Collation.CharacterGrouping>", class_name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_CharacterGrouping *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_CharacterGrouping *iface, ICharacterGrouping **value )
{
    struct groupings_iterator *impl = impl_from_IIterator_CharacterGrouping( iface );
    return IVectorView_CharacterGrouping_GetAt( impl->view, impl->index, value );
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_CharacterGrouping *iface, boolean *value )
{
    struct groupings_iterator *impl = impl_from_IIterator_CharacterGrouping( iface );
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_CharacterGrouping *iface, boolean *value )
{
    struct groupings_iterator *impl = impl_from_IIterator_CharacterGrouping( iface );
    if (impl->index < impl->count) impl->index++;
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( IIterator_CharacterGrouping *iface, UINT32 items_size, ICharacterGrouping **items, UINT32 *count )
{
    struct groupings_iterator *impl = impl_from_IIterator_CharacterGrouping( iface );
    HRESULT hr = IVectorView_CharacterGrouping_GetMany( impl->view, impl->index, items_size, items, count );
    if (SUCCEEDED(hr)) impl->index += *count;
    return hr;
}

static const IIterator_CharacterGroupingVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<CharacterGrouping> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

DEFINE_IINSPECTABLE( groupings_iterable, IIterable_CharacterGrouping, struct character_groupings, ICharacterGroupings_iface )

static HRESULT WINAPI groupings_iterable_First( IIterable_CharacterGrouping *iface, IIterator_CharacterGrouping **value )
{
    struct character_groupings *impl = impl_from_IIterable_CharacterGrouping( iface );
    struct groupings_iterator *iterator;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (!(iterator = calloc( 1, sizeof(*iterator) ))) return E_OUTOFMEMORY;
    iterator->IIterator_CharacterGrouping_iface.lpVtbl = &iterator_vtbl;
    iterator->view = &impl->IVectorView_CharacterGrouping_iface;
    IVectorView_CharacterGrouping_AddRef( iterator->view );
    iterator->count = impl->count;
    iterator->ref = 1;
    *value = &iterator->IIterator_CharacterGrouping_iface;
    return S_OK;
}

static const IIterable_CharacterGroupingVtbl groupings_iterable_vtbl =
{
    groupings_iterable_QueryInterface,
    groupings_iterable_AddRef,
    groupings_iterable_Release,
    /* IInspectable methods */
    groupings_iterable_GetIids,
    groupings_iterable_GetRuntimeClassName,
    groupings_iterable_GetTrustLevel,
    /* IIterable<CharacterGrouping> methods */
    groupings_iterable_First,
};

static HRESULT groupings_add( struct character_groupings *impl, const struct group *groups, UINT32 count )
{
    HRESULT hr;
    UINT32 i;

    for (i = 0; i < count; i++)
    {
        if (FAILED(hr = grouping_create( &groups[i], &impl->items[impl->count] ))) return hr;
        impl->count++;
    }
    return S_OK;
}

static HRESULT groupings_create( const WCHAR *locale, ICharacterGroupings **out )
{
    const struct group *latin = latin_groups, *own = NULL;
    UINT32 latin_count = ARRAY_SIZE(latin_groups), own_count = 0;
    struct character_groupings *impl;
    UINT32 i, len = wcscspn( locale, L"-" );
    HRESULT hr;

    *out = NULL;
    for (i = 0; i < ARRAY_SIZE(languages); i++)
    {
        if (wcslen( languages[i].language ) != len || wcsnicmp( languages[i].language, locale, len )) continue;
        latin = languages[i].latin;
        latin_count = languages[i].latin_count;
        own = languages[i].own;
        own_count = languages[i].own_count;
        break;
    }

    if (!(impl = calloc( 1, offsetof( struct character_groupings, items[ARRAY_SIZE(common_groups) + latin_count + own_count] ) )))
        return E_OUTOFMEMORY;
    impl->ICharacterGroupings_iface.lpVtbl = &groupings_vtbl;
    impl->IVectorView_CharacterGrouping_iface.lpVtbl = &groupings_view_vtbl;
    impl->IIterable_CharacterGrouping_iface.lpVtbl = &groupings_iterable_vtbl;
    impl->ref = 1;
    /* an unknown language sorts as the invariant one */
    if (IsValidLocaleName( locale )) lstrcpynW( impl->locale, locale, ARRAY_SIZE(impl->locale) );

    if (FAILED(hr = groupings_add( impl, common_groups, ARRAY_SIZE(common_groups) )) ||
        FAILED(hr = groupings_add( impl, latin, latin_count )) ||
        (own && FAILED(hr = groupings_add( impl, own, own_count ))))
    {
        ICharacterGroupings_Release( &impl->ICharacterGroupings_iface );
        return hr;
    }
    *out = &impl->ICharacterGroupings_iface;
    return S_OK;
}

struct groupings_factory
{
    IActivationFactory IActivationFactory_iface;
    ICharacterGroupingsFactory ICharacterGroupingsFactory_iface;
    LONG ref;
};

static inline struct groupings_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct groupings_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct groupings_factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_ICharacterGroupingsFactory ))
        *out = &impl->ICharacterGroupingsFactory_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct groupings_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct groupings_factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    static const GUID *const list[] = { &IID_IActivationFactory, &IID_ICharacterGroupingsFactory };
    return inspectable_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    return inspectable_get_class_name( RuntimeClass_Windows_Globalization_Collation_CharacterGroupings, class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT create_for_user( ICharacterGroupings **out )
{
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    if (!GetUserDefaultLocaleName( locale, ARRAY_SIZE(locale) )) wcscpy( locale, L"en-US" );
    return groupings_create( locale, out );
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    if (!instance) return E_POINTER;
    return create_for_user( (ICharacterGroupings **)instance );
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( groupings_factory, ICharacterGroupingsFactory, struct groupings_factory, IActivationFactory_iface )

static HRESULT WINAPI groupings_factory_Create( ICharacterGroupingsFactory *iface, HSTRING language, ICharacterGroupings **result )
{
    const WCHAR *tag;
    UINT32 i, len;

    TRACE( "iface %p, language %s, result %p.\n", iface, debugstr_hstring( language ), result );

    if (!result) return E_POINTER;
    *result = NULL;
    tag = WindowsGetStringRawBuffer( language, &len );
    if (!len) return create_for_user( result );

    /* a language of two or three letters, known or not */
    for (i = 0; i < len && ((tag[i] >= 'a' && tag[i] <= 'z') || (tag[i] >= 'A' && tag[i] <= 'Z')); i++) ;
    if (i < 2 || i > 3 || (i < len && tag[i] != '-')) return E_INVALIDARG;
    return groupings_create( tag, result );
}

static const ICharacterGroupingsFactoryVtbl groupings_factory_vtbl =
{
    groupings_factory_QueryInterface,
    groupings_factory_AddRef,
    groupings_factory_Release,
    /* IInspectable methods */
    groupings_factory_GetIids,
    groupings_factory_GetRuntimeClassName,
    groupings_factory_GetTrustLevel,
    /* ICharacterGroupingsFactory methods */
    groupings_factory_Create,
};

static struct groupings_factory factory =
{
    { &factory_vtbl },
    { &groupings_factory_vtbl },
    1,
};

IActivationFactory *character_groupings_factory = &factory.IActivationFactory_iface;
