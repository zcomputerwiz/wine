/* WinRT Windows.Globalization.DateTimeFormatting.DateTimeFormatter implementation
 *
 * Copyright (C) 2026 WineExplorer contributors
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

/*
 * A formatter has a pattern: text with fields such as {hour.integer} or {minute.integer(2)}, the number being the least
 * digits. An application gives a pattern itself or a template, a list of words that say what to show: shortdate, longdate,
 * shorttime, longtime, year, month, day, dayofweek, hour, minute, second, timezone, some with ".full", ".abbreviated" or
 * ".numeric". The pattern of a template is made from the locale's patterns (Win32 NLS) for a long and a short date, a month
 * with a day, a year with a month, and the time. As on Windows, such a pattern has left-to-right marks around its parts, and
 * words that are unknown, there twice or do not go together are refused. Windows gives several patterns for a template, here it is the first of them. The calendar is the Gregorian one;
 * numerals are not converted.
 */

#include "private.h"

#include <wctype.h>

#include "initguid.h"
#define WIDL_using_Windows_Globalization_DateTimeFormatting
#include "windows.globalization.datetimeformatting.h"

WINE_DEFAULT_DEBUG_CHANNEL(locale);

struct date_time_formatter
{
    IDateTimeFormatter IDateTimeFormatter_iface;
    IDateTimeFormatter2 IDateTimeFormatter2_iface;
    LONG ref;

    HSTRING tmpl, region, calendar, clock, numerals;
    HSTRING *languages;
    UINT32 language_count;
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    YearFormat year;
    MonthFormat month;
    DayFormat day;
    DayOfWeekFormat day_of_week;
    HourFormat hour;
    MinuteFormat minute;
    SecondFormat second;
    enum { ZONE_NONE, ZONE_ABBREVIATED, ZONE_FULL } time_zone;
    enum { NAMED_NONE, NAMED_SHORT, NAMED_LONG } named_date, named_time;    /* shortdate, longtime ... */
    WCHAR *pattern;
};

static inline struct date_time_formatter *impl_from_IDateTimeFormatter( IDateTimeFormatter *iface )
{
    return CONTAINING_RECORD( iface, struct date_time_formatter, IDateTimeFormatter_iface );
}

/* ---- patterns ---- */

#define MAX_ITEMS 64
#define MAX_PATTERN 256

struct item
{
    WCHAR key;          /* the pattern letter of a field, 0 for a literal */
    unsigned int len;   /* the repeat count of a field */
    const WCHAR *text;  /* a literal */
    unsigned int text_len;
};

static BOOL is_field_letter( WCHAR c )
{
    return c == 'd' || c == 'M' || c == 'y' || c == 'g' || c == 'h' || c == 'H' || c == 'm' || c == 's' || c == 't';
}

/* Keeps the fields of an NLS pattern as spec says: spec[key] is -1 to drop the field (with the separator before it, or
 * after it for the first one), 0 to keep it as it is, else the new repeat count. The key of a field is its letter, 'D'
 * for d repeated three times or more (the day of week); H is h. */
static void filter_pattern( const WCHAR *base, const signed char *spec, BOOL force_24, WCHAR *out )
{
    struct item items[MAX_ITEMS];
    unsigned int n = 0, i, o = 0, last_literal = 0;
    BOOL previous_literal = FALSE, any_field = FALSE, skip_literal = FALSE;
    const WCHAR *p = base, *start;

    while (*p && n < MAX_ITEMS)
    {
        start = p;
        if (*p == '\'')
        {
            p++;
            while (*p && *p != '\'') p++;
            if (*p) p++;
            items[n].key = 0;
        }
        else if (is_field_letter( *p ))
        {
            WCHAR c = *p;
            while (*p == c) p++;
            items[n].key = c;
            items[n].len = p - start;
            n++;
            continue;
        }
        else
        {
            while (*p && *p != '\'' && !is_field_letter( *p )) p++;
            items[n].key = 0;
        }
        items[n].text = start;
        items[n].text_len = p - start;
        n++;
    }

    for (i = 0; i < n; i++)
    {
        if (!items[i].key)
        {
            if (skip_literal)
            {
                skip_literal = FALSE;
                continue;
            }
            last_literal = o;
            if (o + items[i].text_len < MAX_PATTERN - 1)
            {
                memcpy( out + o, items[i].text, items[i].text_len * sizeof(WCHAR) );
                o += items[i].text_len;
            }
            previous_literal = TRUE;
        }
        else
        {
            WCHAR key = items[i].key == 'd' && items[i].len >= 3 ? 'D' : items[i].key == 'H' ? 'h' : items[i].key;
            signed char width = spec[key];
            unsigned int len, k;

            if (width < 0)
            {
                if (previous_literal) o = last_literal;
                else if (!any_field) skip_literal = TRUE;
                previous_literal = FALSE;
                continue;
            }
            len = width ? width : items[i].len;
            if (o + len >= MAX_PATTERN - 1) break;
            for (k = 0; k < len; k++)
                out[o++] = key == 'D' ? 'd' : (items[i].key == 'h' || items[i].key == 'H') && force_24 ? 'H' : items[i].key;
            previous_literal = FALSE;
            any_field = TRUE;
        }
    }
    out[o] = 0;
}

static BOOL has_date( const struct date_time_formatter *impl )
{
    return impl->year != YearFormat_None || impl->month != MonthFormat_None || impl->day != DayFormat_None ||
           impl->day_of_week != DayOfWeekFormat_None;
}

static BOOL has_time( const struct date_time_formatter *impl )
{
    return impl->hour != HourFormat_None || impl->minute != MinuteFormat_None || impl->second != SecondFormat_None;
}

static BOOL clock_is_12( const struct date_time_formatter *impl )
{
    return !wcscmp( WindowsGetStringRawBuffer( impl->clock, NULL ), L"12HourClock" );
}

static void time_pattern( const struct date_time_formatter *impl, WCHAR *out )
{
    WCHAR base[MAX_PATTERN];
    signed char spec[128];
    BOOL twelve = clock_is_12( impl ), hour = impl->hour != HourFormat_None;

    memset( spec, -1, sizeof(spec) );
    spec['h'] = hour ? 0 : -1;
    spec['m'] = impl->minute != MinuteFormat_None ? 0 : -1;
    spec['s'] = impl->second != SecondFormat_None ? 0 : -1;
    spec['t'] = hour && twelve ? 0 : -1;
    if (!GetLocaleInfoEx( impl->locale, impl->second != SecondFormat_None ? LOCALE_STIMEFORMAT : LOCALE_SSHORTTIME,
                          base, ARRAY_SIZE(base) ))
        wcscpy( base, impl->second != SecondFormat_None ? L"h:mm:ss tt" : L"h:mm tt" );
    filter_pattern( base, spec, !twelve, out );
    if (twelve && hour && !wcschr( out, 't' ) && wcslen( out ) + 4 < MAX_PATTERN) wcscat( out, L" tt" );
    if (twelve)
    {
        WCHAR *c;
        for (c = out; *c; c++) if (*c == 'H') *c = 'h';
    }
}

/* ---- the fields of a pattern ---- */

enum field_type
{
    FIELD_ERA, FIELD_YEAR_FULL, FIELD_YEAR_ABBREVIATED, FIELD_MONTH_FULL, FIELD_MONTH_ABBREVIATED, FIELD_MONTH_SOLO_FULL,
    FIELD_MONTH_SOLO_ABBREVIATED, FIELD_MONTH_INTEGER, FIELD_DAY, FIELD_WEEK_FULL, FIELD_WEEK_ABBREVIATED, FIELD_WEEK_SOLO_FULL,
    FIELD_WEEK_SOLO_ABBREVIATED, FIELD_PERIOD, FIELD_HOUR, FIELD_MINUTE, FIELD_SECOND, FIELD_ZONE_FULL, FIELD_ZONE_ABBREVIATED,
    FIELD_OPEN_BRACE, FIELD_CLOSE_BRACE,
};

static const WCHAR *const field_names[] =
{
    L"era.abbreviated", L"year.full", L"year.abbreviated", L"month.full", L"month.abbreviated", L"month.solo.full",
    L"month.solo.abbreviated", L"month.integer", L"day.integer", L"dayofweek.full", L"dayofweek.abbreviated",
    L"dayofweek.solo.full", L"dayofweek.solo.abbreviated", L"period.abbreviated", L"hour.integer", L"minute.integer",
    L"second.integer", L"timezone.full", L"timezone.abbreviated", L"openbrace", L"closebrace",
};
C_ASSERT( ARRAY_SIZE(field_names) == FIELD_CLOSE_BRACE + 1 );

/* text is behind the opening brace; gives what follows the closing one, or NULL when this is no field */
static const WCHAR *parse_field( const WCHAR *text, enum field_type *type, unsigned int *width )
{
    unsigned int i, len;

    *width = 0;
    for (i = 0; i < ARRAY_SIZE(field_names); i++)
    {
        len = wcslen( field_names[i] );
        if (wcsncmp( text, field_names[i], len )) continue;
        *type = i;
        if (text[len] == '}') return text + len + 1;
        if (i < FIELD_OPEN_BRACE && text[len] == '(' && text[len + 1] >= '1' && text[len + 1] <= '9' &&
            text[len + 2] == ')' && text[len + 3] == '}')
        {
            *width = text[len + 1] - '0';
            return text + len + 4;
        }
        /* "month" of another name does not come here: all of them end differently */
    }
    return NULL;
}

/* fields that exist, one of them at least */
static BOOL check_pattern( const WCHAR *text )
{
    enum field_type type;
    unsigned int width;
    BOOL any = FALSE;

    while (*text)
    {
        if (*text++ != '{') continue;
        if (!(text = parse_field( text, &type, &width ))) return FALSE;
        any = TRUE;
    }
    return any;
}

struct text_buffer
{
    WCHAR *str;
    size_t len, size;
    BOOL failed;
    BOOL after_field;       /* for the marks in a pattern */
};

static void append_n( struct text_buffer *buffer, const WCHAR *str, size_t len )
{
    if (buffer->failed) return;
    if (buffer->len + len >= buffer->size)
    {
        size_t size = max( buffer->size * 2, buffer->len + len + 64 );
        WCHAR *grown = realloc( buffer->str, size * sizeof(WCHAR) );

        if (!grown)
        {
            buffer->failed = TRUE;
            return;
        }
        buffer->str = grown;
        buffer->size = size;
    }
    memcpy( buffer->str + buffer->len, str, len * sizeof(WCHAR) );
    buffer->len += len;
    buffer->str[buffer->len] = 0;
}

static void append( struct text_buffer *buffer, const WCHAR *str )
{
    append_n( buffer, str, wcslen( str ) );
}

/* ---- the pattern of a template ---- */

#define LEFT_TO_RIGHT_MARK L"\x200e"

static void append_literal( struct text_buffer *buffer, const WCHAR *str, size_t len )
{
    size_t i;

    if (!len) return;
    if (buffer->after_field) append( buffer, LEFT_TO_RIGHT_MARK );
    buffer->after_field = FALSE;
    for (i = 0; i < len; i++)
    {
        if (str[i] == '{') append( buffer, L"{openbrace}" );
        else if (str[i] == '}') append( buffer, L"{closebrace}" );
        else append_n( buffer, str + i, 1 );
    }
}

static void append_field( struct text_buffer *buffer, enum field_type type, unsigned int width )
{
    WCHAR digits[8];

    append( buffer, LEFT_TO_RIGHT_MARK L"{" );
    append( buffer, field_names[type] );
    if (width)
    {
        swprintf( digits, ARRAY_SIZE(digits), L"(%u)", width );
        append( buffer, digits );
    }
    append( buffer, L"}" );
    buffer->after_field = TRUE;
}

/* ---- NLS patterns ---- */

#define MAX_NLS_ITEMS 24

/* a field or a text of an NLS pattern */
struct nls_item
{
    WCHAR key;              /* d, D (the day of the week), M, y, g, h, m, s, t; 0: a text */
    unsigned int len;       /* the letters of a field */
    WCHAR text[40];         /* without its quotes */
};

static void add_text( struct nls_item *items, unsigned int *count, const WCHAR *text, size_t len )
{
    struct nls_item *item;
    size_t have;

    if (!len) return;
    if (!*count || items[*count - 1].key)
    {
        if (*count == MAX_NLS_ITEMS) return;
        memset( &items[(*count)++], 0, sizeof(*items) );
    }
    item = &items[*count - 1];
    have = wcslen( item->text );
    len = min( len, ARRAY_SIZE(item->text) - 1 - have );
    memcpy( item->text + have, text, len * sizeof(WCHAR) );
    item->text[have + len] = 0;
}

static void add_items( struct nls_item *items, unsigned int *count, const struct nls_item *more, unsigned int more_count )
{
    unsigned int i;

    for (i = 0; i < more_count; i++)
    {
        if (!more[i].key) add_text( items, count, more[i].text, wcslen( more[i].text ) );
        else if (*count < MAX_NLS_ITEMS) items[(*count)++] = more[i];
    }
}

static void add_key( struct nls_item *items, unsigned int *count, WCHAR key, unsigned int len )
{
    struct nls_item item = { key, len };
    add_items( items, count, &item, 1 );
}

static unsigned int parse_nls( const WCHAR *nls, struct nls_item *items )
{
    unsigned int count = 0;

    while (*nls)
    {
        const WCHAR *start = nls;

        if (*nls == '\'')
        {
            for (nls++; *nls; nls++)
            {
                if (*nls == '\'' && *++nls != '\'') break;
                add_text( items, &count, nls, 1 );
            }
            continue;
        }
        while (*nls == *start) nls++;
        if (is_field_letter( *start ))
            add_key( items, &count, *start == 'H' ? 'h' : *start == 'd' && nls - start > 2 ? 'D' : *start, nls - start );
        else add_text( items, &count, start, nls - start );
    }
    return count;
}

static unsigned int locale_items( const struct date_time_formatter *impl, LCTYPE type, const WCHAR *fallback, struct nls_item *items )
{
    WCHAR nls[MAX_PATTERN];

    if (!GetLocaleInfoEx( impl->locale, type, nls, ARRAY_SIZE(nls) ) || !nls[0]) wcscpy( nls, fallback );
    return parse_nls( nls, items );
}

static struct nls_item *find_item( struct nls_item *items, unsigned int count, WCHAR key )
{
    unsigned int i;

    for (i = 0; i < count; i++) if (items[i].key == key) return &items[i];
    return NULL;
}

/* takes a field away with the text between it and the others; of a text before the last field, what belongs to the field
 * before it stays (Korean "d'il' dddd") */
static unsigned int drop_item( struct nls_item *items, unsigned int count, WCHAR key )
{
    struct nls_item *item = find_item( items, count, key );
    unsigned int i, n = 1;

    if (!item) return count;
    i = item - items;
    if (!i)
    {
        if (count > 1 && !items[1].key) n = 2;
    }
    else if (!items[i - 1].key)
    {
        WCHAR *text = items[i - 1].text;

        if (i == count - 1 && key == 'D') text += wcscspn( text, L" ,(" );
        *text = 0;
        if (!items[i - 1].text[0])
        {
            i--;
            n = 2;
        }
    }
    memmove( items + i, items + i + n, (count - i - n) * sizeof(*items) );
    return count - n;
}

/* The word that belongs to a number (the Japanese "nichi" after a day), which stands behind it without a space: up to the
 * next space */
static void word_after( struct nls_item *items, unsigned int count, WCHAR key, WCHAR word[40] )
{
    struct nls_item *item = find_item( items, count, key );

    word[0] = 0;
    if (!item || item + 1 == items + count || item[1].key || !iswalpha( item[1].text[0] )) return;
    wcscpy( word, item[1].text );
    word[wcscspn( word, L" " )] = 0;
}

static BOOL is_language( const struct date_time_formatter *impl, const WCHAR *language )
{
    size_t len = wcslen( language );
    return !wcsnicmp( impl->locale, language, len ) && (!impl->locale[len] || impl->locale[len] == '-');
}

/* The date of a template, as NLS items. Which of the locale's patterns Windows takes for which parts was measured on
 * Windows 11 in twelve languages. */
static unsigned int date_items( const struct date_time_formatter *impl, struct nls_item *items )
{
    BOOL japanese = is_language( impl, L"ja" ), chinese = is_language( impl, L"zh" );
    BOOL year = impl->year != YearFormat_None, month = impl->month != MonthFormat_None, day = impl->day != DayFormat_None,
         week = impl->day_of_week != DayOfWeekFormat_None;
    /* a year of two digits: 'y' is {year.abbreviated}, the short date's own "yy" {year.abbreviated(2)} */
    unsigned int year_len = impl->year == YearFormat_Abbreviated ? 1 : 4, month_len = impl->month == MonthFormat_Abbreviated ? 3 : 4,
                 week_len = impl->day_of_week == DayOfWeekFormat_Abbreviated ? 3 : 4;
    struct nls_item base[MAX_NLS_ITEMS], other[MAX_NLS_ITEMS], *item;
    unsigned int count = 0, base_count, other_count;
    WCHAR word[40];

    if (impl->named_date == NAMED_SHORT) return locale_items( impl, LOCALE_SSHORTDATE, L"M/d/yyyy", items );
    if (impl->named_date == NAMED_LONG) return locale_items( impl, LOCALE_SLONGDATE, L"dddd, MMMM d, yyyy", items );

    if (!month && !day && !year)
    {
        add_key( items, &count, 'D', week_len );
        return count;
    }
    if (!month && !day)
    {
        add_key( items, &count, 'y', year_len );
        base_count = locale_items( impl, LOCALE_SYEARMONTH, L"MMMM yyyy", base );
        word_after( base, base_count, 'y', word );
        if (!word[0])
        {
            /* the Russian "yyyy 'g.'": what ends the long date after the year */
            base_count = locale_items( impl, LOCALE_SLONGDATE, L"dddd, MMMM d, yyyy", base );
            if (base_count > 1 && base[base_count - 2].key == 'y') wcscpy( word, base[base_count - 1].text );
        }
        add_text( items, &count, word, wcslen( word ) );
        return count;
    }
    if (!year && !day)
    {
        add_key( items, &count, 'M', impl->month == MonthFormat_Numeric ? 1 : month_len );
        return count;
    }
    if (!month)
    {
        base_count = locale_items( impl, LOCALE_SMONTHDAY, L"MMMM d", base );
        word_after( base, base_count, 'd', word );
        if (week && !word[0] && !is_language( impl, L"de" ))
        {
            add_key( items, &count, 'D', 3 );
            add_text( items, &count, L" ", 1 );
        }
        add_key( items, &count, 'd', 1 );
        add_text( items, &count, word, wcslen( word ) );
        if (week && word[0])
        {
            add_text( items, &count, L" (", 2 );
            add_key( items, &count, 'D', japanese ? 3 : 4 );
            add_text( items, &count, L")", 1 );
        }
        else if (week && is_language( impl, L"de" ))
        {
            add_text( items, &count, L". ", 2 );
            add_key( items, &count, 'D', 3 );
        }
        return count;
    }

    base_count = locale_items( impl, LOCALE_SLONGDATE, L"dddd, MMMM d, yyyy", base );
    if (year)
    {
        if (!day) count = locale_items( impl, LOCALE_SYEARMONTH, L"MMMM yyyy", items );
        else
        {
            BOOL numbers = !week && (impl->month == MonthFormat_Numeric ||
                                     (impl->month == MonthFormat_Default && impl->year == YearFormat_Abbreviated));

            /* where the long date has the month as a number, it does for that too */
            if (numbers && impl->year != YearFormat_Abbreviated && (item = find_item( base, base_count, 'M' )) && item->len < 3)
                numbers = FALSE;
            if (numbers)
            {
                count = locale_items( impl, LOCALE_SSHORTDATE, L"M/d/yyyy", items );
                if ((item = find_item( items, count, 'y' ))) item->len = impl->year == YearFormat_Abbreviated ? 2 : 4;
                return count;
            }
            /* these two have it at the end in a form of their own, whatever the long date says */
            if (!week || japanese || chinese) base_count = drop_item( base, base_count, 'D' );
            else if (!find_item( base, base_count, 'D' ))
            {
                add_key( items, &count, 'D', week_len );
                add_text( items, &count, L", ", 2 );
            }
            add_items( items, &count, base, base_count );
            if (week && (japanese || chinese))
            {
                add_text( items, &count, japanese ? L" " : L", ", japanese ? 1 : 2 );
                add_key( items, &count, 'D', week_len );
            }
        }
    }
    else
    {
        other_count = locale_items( impl, LOCALE_SMONTHDAY, L"MMMM d", other );
        if (!week)
        {
            if (impl->month == MonthFormat_Numeric && (item = find_item( other, other_count, 'M' )) && item->len >= 3)
            {
                count = locale_items( impl, LOCALE_SSHORTDATE, L"M/d/yyyy", items );
                return drop_item( items, count, 'y' );
            }
            add_items( items, &count, other, other_count );
        }
        else if (japanese)
        {
            add_items( items, &count, other, other_count );
            add_text( items, &count, L" (", 2 );
            add_key( items, &count, 'D', impl->day_of_week == DayOfWeekFormat_Full ? 4 : 3 );
            add_text( items, &count, L")", 1 );
        }
        else if (chinese)
        {
            add_items( items, &count, other, other_count );
            add_text( items, &count, L", ", 2 );
            add_key( items, &count, 'D', week_len );
        }
        else if (base_count > 1 && base[base_count - 1].key == 'D')
        {
            /* the day of the week at the end: the text before it, without what the month and day end with */
            const WCHAR *text = base[base_count - 2].key ? L"" : base[base_count - 2].text;

            add_items( items, &count, other, other_count );
            if (!other[other_count - 1].key && !wcsncmp( text, other[other_count - 1].text, wcslen( other[other_count - 1].text ) ))
                text += wcslen( other[other_count - 1].text );
            add_text( items, &count, text, wcslen( text ) );
            add_key( items, &count, 'D', week_len );
        }
        else
        {
            add_key( items, &count, 'D', week_len );
            if (base[0].key == 'D' && base_count > 1 && !base[1].key) add_text( items, &count, base[1].text, wcslen( base[1].text ) );
            else if (is_language( impl, L"en" )) add_text( items, &count, L" ", 1 );
            else add_text( items, &count, L", ", 2 );
            add_items( items, &count, other, other_count );
        }
    }
    /* a month that the locale writes as a number here stays one */
    if ((item = find_item( items, count, 'M' )) && item->len >= 3) item->len = month_len;
    if ((item = find_item( items, count, 'y' ))) item->len = year_len;
    if (year && day && (item = find_item( items, count, 'D' ))) item->len = week_len;
    return count;
}

/* The fields and the text of an NLS pattern. A month without a day and a day of the week by itself stand alone: some
 * languages have another form for them. */
static void append_items( struct text_buffer *buffer, const struct nls_item *items, unsigned int count, BOOL month_alone, BOOL week_alone )
{
    for (; count; items++, count--)
    {
        unsigned int len = items->len;

        switch (items->key)
        {
        case 0: append_literal( buffer, items->text, wcslen( items->text ) ); break;
        case 'd': append_field( buffer, FIELD_DAY, len == 2 ? 2 : 0 ); break;
        case 'D':
            if (len == 3) append_field( buffer, week_alone ? FIELD_WEEK_SOLO_ABBREVIATED : FIELD_WEEK_ABBREVIATED, 0 );
            else append_field( buffer, week_alone ? FIELD_WEEK_SOLO_FULL : FIELD_WEEK_FULL, 0 );
            break;
        case 'M':
            if (len <= 2) append_field( buffer, FIELD_MONTH_INTEGER, len == 2 ? 2 : 0 );
            else if (len == 3) append_field( buffer, month_alone ? FIELD_MONTH_SOLO_ABBREVIATED : FIELD_MONTH_ABBREVIATED, 0 );
            else append_field( buffer, month_alone ? FIELD_MONTH_SOLO_FULL : FIELD_MONTH_FULL, 0 );
            break;
        case 'y':
            if (len > 2) append_field( buffer, FIELD_YEAR_FULL, 0 );
            else append_field( buffer, FIELD_YEAR_ABBREVIATED, len == 2 ? 2 : 0 );
            break;
        case 'g': append_field( buffer, FIELD_ERA, 0 ); break;
        case 'h': append_field( buffer, FIELD_HOUR, len >= 2 ? 2 : 0 ); break;
        case 'm': append_field( buffer, FIELD_MINUTE, len >= 2 ? 2 : 0 ); break;
        case 's': append_field( buffer, FIELD_SECOND, len >= 2 ? 2 : 0 ); break;
        case 't': append_field( buffer, FIELD_PERIOD, len == 1 ? 1 : 0 ); break;
        }
    }
}

static HRESULT make_pattern( struct date_time_formatter *impl )
{
    struct text_buffer buffer = {0};
    struct nls_item items[MAX_NLS_ITEMS];
    WCHAR nls[MAX_PATTERN];

    if (has_date( impl ))
        append_items( &buffer, items, date_items( impl, items ), impl->day == DayFormat_None,
                      impl->year == YearFormat_None && impl->month == MonthFormat_None && impl->day == DayFormat_None &&
                      !has_time( impl ) && !impl->time_zone );
    if (has_time( impl ))
    {
        if (buffer.len) append_literal( &buffer, L" ", 1 );
        time_pattern( impl, nls );
        append_items( &buffer, items, parse_nls( nls, items ), FALSE, FALSE );
        if (impl->minute == MinuteFormat_None && !clock_is_12( impl )) append( &buffer, LEFT_TO_RIGHT_MARK L":" LEFT_TO_RIGHT_MARK L"00" );
    }
    if (impl->time_zone)
    {
        if (buffer.len) append_literal( &buffer, L" ", 1 );
        append_field( &buffer, impl->time_zone == ZONE_FULL ? FIELD_ZONE_FULL : FIELD_ZONE_ABBREVIATED, 0 );
    }
    if (buffer.failed || !buffer.str)
    {
        free( buffer.str );
        return E_OUTOFMEMORY;
    }
    impl->pattern = buffer.str;
    return S_OK;
}

/* ---- templates ---- */

/* The words of a template, and the template again in the order in which Windows gives it back: E_INVALIDARG when a word is
 * not known or there twice, or when the parts do not go together (a year and a day without a month). */
static HRESULT parse_template( struct date_time_formatter *impl, const WCHAR *text )
{
    enum { YEAR, MONTH, DAY, WEEK, HOUR, MINUTE, SECOND, ZONE, PARTS };
    static const struct
    {
        const WCHAR *word;
        unsigned int part;
        int value;
    }
    words[] =
    {
        { L"year", YEAR, YearFormat_Default }, { L"year.full", YEAR, YearFormat_Full }, { L"year.abbreviated", YEAR, YearFormat_Abbreviated },
        { L"month", MONTH, MonthFormat_Default }, { L"month.full", MONTH, MonthFormat_Full },
        { L"month.abbreviated", MONTH, MonthFormat_Abbreviated }, { L"month.numeric", MONTH, MonthFormat_Numeric },
        { L"day", DAY, DayFormat_Default },
        { L"dayofweek", WEEK, DayOfWeekFormat_Default }, { L"dayofweek.full", WEEK, DayOfWeekFormat_Full },
        { L"dayofweek.abbreviated", WEEK, DayOfWeekFormat_Abbreviated },
        { L"hour", HOUR, HourFormat_Default }, { L"minute", MINUTE, MinuteFormat_Default }, { L"second", SECOND, SecondFormat_Default },
        { L"timezone", ZONE, ZONE_ABBREVIATED }, { L"timezone.abbreviated", ZONE, ZONE_ABBREVIATED }, { L"timezone.full", ZONE, ZONE_FULL },
    };
    const WCHAR *found[PARTS] = {0};
    int values[PARTS] = {0};
    WCHAR sorted[128] = {0};
    unsigned int i, date;
    HSTRING copy;
    HRESULT hr;

    for (;;)
    {
        size_t len;

        while (*text == ' ') text++;
        if (!*text) break;
        len = wcscspn( text, L" " );
        if ((len == 9 && !wcsncmp( text, L"shortdate", 9 )) || (len == 8 && !wcsncmp( text, L"longdate", 8 )))
        {
            if (impl->named_date) return E_INVALIDARG;
            impl->named_date = len == 9 ? NAMED_SHORT : NAMED_LONG;
        }
        else if ((len == 9 && !wcsncmp( text, L"shorttime", 9 )) || (len == 8 && !wcsncmp( text, L"longtime", 8 )))
        {
            if (impl->named_time) return E_INVALIDARG;
            impl->named_time = len == 9 ? NAMED_SHORT : NAMED_LONG;
        }
        else
        {
            for (i = 0; i < ARRAY_SIZE(words); i++)
                if (wcslen( words[i].word ) == len && !wcsncmp( words[i].word, text, len )) break;
            if (i == ARRAY_SIZE(words) || found[words[i].part])
            {
                WARN( "word %s.\n", debugstr_wn( text, len ) );
                return E_INVALIDARG;
            }
            found[words[i].part] = words[i].word;
            values[words[i].part] = words[i].value;
        }
        text += len;
    }

#define HAS( part ) (found[part] != NULL)
    date = (HAS( YEAR ) << YEAR) | (HAS( MONTH ) << MONTH) | (HAS( DAY ) << DAY) | (HAS( WEEK ) << WEEK);
    if (impl->named_date ? date != 0 : date == ((1 << WEEK) | (1 << MONTH)) || date == ((1 << WEEK) | (1 << YEAR)) ||
                                       date == ((1 << DAY) | (1 << YEAR)))
        return E_INVALIDARG;
    if (impl->named_time ? HAS( HOUR ) || HAS( MINUTE ) || HAS( SECOND ) || HAS( ZONE )
                         : (!HAS( HOUR ) && (HAS( MINUTE ) || HAS( SECOND ))) || (HAS( SECOND ) && !HAS( MINUTE )))
        return E_INVALIDARG;
    if ((HAS( HOUR ) || impl->named_time) && (date == 1 << YEAR || date == 1 << DAY)) return E_INVALIDARG;
#undef HAS

    impl->year = values[YEAR];
    impl->month = values[MONTH];
    impl->day = values[DAY];
    impl->day_of_week = values[WEEK];
    impl->hour = values[HOUR];
    impl->minute = values[MINUTE];
    impl->second = values[SECOND];
    impl->time_zone = values[ZONE];

    if (impl->named_date) wcscpy( sorted, impl->named_date == NAMED_SHORT ? L"shortdate" : L"longdate" );
    for (i = 0; i <= PARTS; i++)
    {
        const WCHAR *word = i == HOUR && impl->named_time ? impl->named_time == NAMED_SHORT ? L"shorttime" : L"longtime" :
                            i < PARTS ? found[i] : NULL;
        if (!word) continue;
        if (sorted[0]) wcscat( sorted, L" " );
        wcscat( sorted, word );
    }
    if (!sorted[0]) return E_INVALIDARG;
    if (FAILED(hr = WindowsCreateString( sorted, wcslen( sorted ), &copy ))) return hr;
    WindowsDeleteString( impl->tmpl );
    impl->tmpl = copy;

    /* what the names stand for, for the pattern; the Include properties are None for them */
    if (impl->named_date)
    {
        impl->year = YearFormat_Default;
        impl->month = MonthFormat_Default;
        impl->day = DayFormat_Default;
        if (impl->named_date == NAMED_LONG) impl->day_of_week = DayOfWeekFormat_Default;
    }
    if (impl->named_time)
    {
        impl->hour = HourFormat_Default;
        impl->minute = MinuteFormat_Default;
        if (impl->named_time == NAMED_LONG) impl->second = SecondFormat_Default;
    }
    return make_pattern( impl );
}

/* ---- formatting ---- */

static void append_number( struct text_buffer *buffer, unsigned int number, unsigned int width )
{
    WCHAR digits[16];

    swprintf( digits, ARRAY_SIZE(digits), L"%0*u", width ? width : 1, number );
    append( buffer, digits );
}

static void append_locale( struct text_buffer *buffer, const struct date_time_formatter *impl, LCTYPE type, unsigned int length )
{
    WCHAR name[80];

    if (!GetLocaleInfoEx( impl->locale, type, name, ARRAY_SIZE(name) )) return;
    append_n( buffer, name, length ? min( length, wcslen( name ) ) : wcslen( name ) );
}

/* zone: an IANA name, or NULL for the user's */
static HRESULT format_value( struct date_time_formatter *impl, INT64 ticks, const WCHAR *zone, HSTRING *result )
{
    WCHAR zone_full[ZONE_NAME_LENGTH], zone_abbreviated[ZONE_NAME_LENGTH], era[32];
    struct text_buffer buffer = {0};
    const WCHAR *p = impl->pattern, *next;
    BOOL twelve = clock_is_12( impl );
    enum field_type type;
    unsigned int width, week;
    SYSTEMTIME st;
    FILETIME ft;
    INT64 local;
    HRESULT hr;

    *result = NULL;
    if (ticks < 0) return E_INVALIDARG;
    if (!time_zone_convert( zone, ticks, &local, zone_full, zone_abbreviated ))
    {
        WARN( "unknown time zone %s.\n", debugstr_w( zone ) );
        return E_INVALIDARG;
    }
    if (local < 0) return E_INVALIDARG;
    ft.dwLowDateTime = (UINT32)local;
    ft.dwHighDateTime = local >> 32;
    if (!FileTimeToSystemTime( &ft, &st )) return E_INVALIDARG;
    week = (st.wDayOfWeek + 6) % 7;     /* from Monday */

    while (*p)
    {
        if (*p != '{' || !(next = parse_field( p + 1, &type, &width )))
        {
            append_n( &buffer, p++, 1 );
            continue;
        }
        p = next;
        switch (type)
        {
        case FIELD_ERA:
            if (GetCalendarInfoEx( impl->locale, CAL_GREGORIAN, NULL, CAL_SERASTRING, era, ARRAY_SIZE(era), NULL )) append( &buffer, era );
            break;
        case FIELD_YEAR_FULL: append_number( &buffer, st.wYear, width ); break;
        case FIELD_YEAR_ABBREVIATED: append_number( &buffer, st.wYear % 100, width ? width : 2 ); break;
        case FIELD_MONTH_FULL: append_locale( &buffer, impl, (LOCALE_SMONTHNAME1 + st.wMonth - 1) | LOCALE_RETURN_GENITIVE_NAMES, 0 ); break;
        case FIELD_MONTH_ABBREVIATED:
            append_locale( &buffer, impl, (LOCALE_SABBREVMONTHNAME1 + st.wMonth - 1) | LOCALE_RETURN_GENITIVE_NAMES, 0 );
            break;
        case FIELD_MONTH_SOLO_FULL: append_locale( &buffer, impl, LOCALE_SMONTHNAME1 + st.wMonth - 1, 0 ); break;
        case FIELD_MONTH_SOLO_ABBREVIATED: append_locale( &buffer, impl, LOCALE_SABBREVMONTHNAME1 + st.wMonth - 1, 0 ); break;
        case FIELD_MONTH_INTEGER: append_number( &buffer, st.wMonth, width ); break;
        case FIELD_DAY: append_number( &buffer, st.wDay, width ); break;
        case FIELD_WEEK_FULL:
        case FIELD_WEEK_SOLO_FULL: append_locale( &buffer, impl, LOCALE_SDAYNAME1 + week, 0 ); break;
        case FIELD_WEEK_ABBREVIATED:
        case FIELD_WEEK_SOLO_ABBREVIATED:
            append_locale( &buffer, impl, (width == 1 || width == 2 ? LOCALE_SSHORTESTDAYNAME1 : LOCALE_SABBREVDAYNAME1) + week, 0 );
            break;
        case FIELD_PERIOD:
            /* nothing on a 24 hour clock */
            if (twelve) append_locale( &buffer, impl, st.wHour >= 12 ? LOCALE_S2359 : LOCALE_S1159, width );
            break;
        case FIELD_HOUR: append_number( &buffer, !twelve ? st.wHour : st.wHour % 12 ? st.wHour % 12 : 12, width ); break;
        case FIELD_MINUTE: append_number( &buffer, st.wMinute, width ); break;
        case FIELD_SECOND: append_number( &buffer, st.wSecond, width ); break;
        case FIELD_ZONE_FULL: append( &buffer, zone_full ); break;
        case FIELD_ZONE_ABBREVIATED: append( &buffer, zone_abbreviated ); break;
        case FIELD_OPEN_BRACE: append( &buffer, L"{" ); break;
        case FIELD_CLOSE_BRACE: append( &buffer, L"}" ); break;
        }
    }
    if (buffer.failed) hr = E_OUTOFMEMORY;
    else
    {
        TRACE( "formatted %s.\n", debugstr_wn( buffer.str, buffer.len ) );
        hr = WindowsCreateString( buffer.str, buffer.len, result );
    }
    free( buffer.str );
    return hr;
}

/* ---- IDateTimeFormatter ---- */

static HRESULT WINAPI formatter_QueryInterface( IDateTimeFormatter *iface, REFIID iid, void **out )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IDateTimeFormatter ))
        *out = &impl->IDateTimeFormatter_iface;
    else if (IsEqualGUID( iid, &IID_IDateTimeFormatter2 )) *out = &impl->IDateTimeFormatter2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI formatter_AddRef( IDateTimeFormatter *iface )
{
    return InterlockedIncrement( &impl_from_IDateTimeFormatter( iface )->ref );
}

static ULONG WINAPI formatter_Release( IDateTimeFormatter *iface )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->language_count; i++) WindowsDeleteString( impl->languages[i] );
        free( impl->languages );
        WindowsDeleteString( impl->tmpl );
        WindowsDeleteString( impl->region );
        WindowsDeleteString( impl->calendar );
        WindowsDeleteString( impl->clock );
        WindowsDeleteString( impl->numerals );
        free( impl->pattern );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI formatter_GetIids( IDateTimeFormatter *iface, ULONG *iid_count, IID **iids )
{
    static const GUID *const list[] = { &IID_IDateTimeFormatter, &IID_IDateTimeFormatter2 };

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return inspectable_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI formatter_GetRuntimeClassName( IDateTimeFormatter *iface, HSTRING *class_name )
{
    return inspectable_get_class_name( L"Windows.Globalization.DateTimeFormatting.DateTimeFormatter", class_name );
}

static HRESULT WINAPI formatter_GetTrustLevel( IDateTimeFormatter *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI formatter_get_Languages( IDateTimeFormatter *iface, IVectorView_HSTRING **value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    HSTRING *copy;
    UINT32 i;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    if (!(copy = calloc( impl->language_count ? impl->language_count : 1, sizeof(*copy) ))) return E_OUTOFMEMORY;
    for (i = 0; i < impl->language_count; i++) WindowsDuplicateString( impl->languages[i], &copy[i] );
    hr = hstring_vector_create( copy, impl->language_count, value );
    if (FAILED(hr)) for (i = 0; i < impl->language_count; i++) WindowsDeleteString( copy[i] );
    free( copy );
    return hr;
}

static HRESULT WINAPI formatter_get_GeographicRegion( IDateTimeFormatter *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IDateTimeFormatter( iface )->region, value );
}

static HRESULT WINAPI formatter_get_Calendar( IDateTimeFormatter *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IDateTimeFormatter( iface )->calendar, value );
}

static HRESULT WINAPI formatter_get_Clock( IDateTimeFormatter *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IDateTimeFormatter( iface )->clock, value );
}

static HRESULT WINAPI formatter_get_NumeralSystem( IDateTimeFormatter *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IDateTimeFormatter( iface )->numerals, value );
}

static HRESULT WINAPI formatter_put_NumeralSystem( IDateTimeFormatter *iface, HSTRING value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    HSTRING copy;
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    if (!WindowsGetStringLen( value )) return E_INVALIDARG;
    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    WindowsDeleteString( impl->numerals );
    impl->numerals = copy;
    return S_OK;
}

static HRESULT WINAPI formatter_get_Patterns( IDateTimeFormatter *iface, IVectorView_HSTRING **value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    HSTRING pattern;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    if (FAILED(hr = WindowsCreateString( impl->pattern, wcslen( impl->pattern ), &pattern ))) return hr;
    if (FAILED(hr = hstring_vector_create( &pattern, 1, value ))) WindowsDeleteString( pattern );
    return hr;
}

static HRESULT WINAPI formatter_get_Template( IDateTimeFormatter *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IDateTimeFormatter( iface )->tmpl, value );
}

static HRESULT WINAPI formatter_Format( IDateTimeFormatter *iface, DateTime value, HSTRING *result )
{
    TRACE( "iface %p, value %I64d, result %p.\n", iface, value.UniversalTime, result );
    if (!result) return E_POINTER;
    return format_value( impl_from_IDateTimeFormatter( iface ), value.UniversalTime, NULL, result );
}

static HRESULT WINAPI formatter_get_IncludeYear( IDateTimeFormatter *iface, YearFormat *value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    if (!value) return E_POINTER;
    *value = impl->named_date ? YearFormat_None : impl->year;
    return S_OK;
}

static HRESULT WINAPI formatter_get_IncludeMonth( IDateTimeFormatter *iface, MonthFormat *value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    if (!value) return E_POINTER;
    *value = impl->named_date ? MonthFormat_None : impl->month;
    return S_OK;
}

static HRESULT WINAPI formatter_get_IncludeDayOfWeek( IDateTimeFormatter *iface, DayOfWeekFormat *value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    if (!value) return E_POINTER;
    *value = impl->named_date ? DayOfWeekFormat_None : impl->day_of_week;
    return S_OK;
}

static HRESULT WINAPI formatter_get_IncludeDay( IDateTimeFormatter *iface, DayFormat *value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    if (!value) return E_POINTER;
    *value = impl->named_date ? DayFormat_None : impl->day;
    return S_OK;
}

static HRESULT WINAPI formatter_get_IncludeHour( IDateTimeFormatter *iface, HourFormat *value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    if (!value) return E_POINTER;
    *value = impl->named_time ? HourFormat_None : impl->hour;
    return S_OK;
}

static HRESULT WINAPI formatter_get_IncludeMinute( IDateTimeFormatter *iface, MinuteFormat *value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    if (!value) return E_POINTER;
    *value = impl->named_time ? MinuteFormat_None : impl->minute;
    return S_OK;
}

static HRESULT WINAPI formatter_get_IncludeSecond( IDateTimeFormatter *iface, SecondFormat *value )
{
    struct date_time_formatter *impl = impl_from_IDateTimeFormatter( iface );
    if (!value) return E_POINTER;
    *value = impl->named_time ? SecondFormat_None : impl->second;
    return S_OK;
}

static HRESULT WINAPI formatter_get_ResolvedLanguage( IDateTimeFormatter *iface, HSTRING *value )
{
    const WCHAR *locale = impl_from_IDateTimeFormatter( iface )->locale;
    if (!value) return E_POINTER;
    return WindowsCreateString( locale, wcslen( locale ), value );
}

static HRESULT WINAPI formatter_get_ResolvedGeographicRegion( IDateTimeFormatter *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsCreateString( L"ZZ", 2, value );
}

static const IDateTimeFormatterVtbl formatter_vtbl =
{
    formatter_QueryInterface,
    formatter_AddRef,
    formatter_Release,
    /* IInspectable methods */
    formatter_GetIids,
    formatter_GetRuntimeClassName,
    formatter_GetTrustLevel,
    /* IDateTimeFormatter methods */
    formatter_get_Languages,
    formatter_get_GeographicRegion,
    formatter_get_Calendar,
    formatter_get_Clock,
    formatter_get_NumeralSystem,
    formatter_put_NumeralSystem,
    formatter_get_Patterns,
    formatter_get_Template,
    formatter_Format,
    formatter_get_IncludeYear,
    formatter_get_IncludeMonth,
    formatter_get_IncludeDayOfWeek,
    formatter_get_IncludeDay,
    formatter_get_IncludeHour,
    formatter_get_IncludeMinute,
    formatter_get_IncludeSecond,
    formatter_get_ResolvedLanguage,
    formatter_get_ResolvedGeographicRegion,
};

/* ---- IDateTimeFormatter2 ---- */

DEFINE_IINSPECTABLE( formatter2, IDateTimeFormatter2, struct date_time_formatter, IDateTimeFormatter_iface )

static HRESULT WINAPI formatter2_FormatUsingTimeZone( IDateTimeFormatter2 *iface, DateTime value, HSTRING zone,
                                                      HSTRING *result )
{
    TRACE( "iface %p, value %I64d, zone %s, result %p.\n", iface, value.UniversalTime, debugstr_hstring( zone ), result );
    if (!result) return E_POINTER;
    return format_value( impl_from_IDateTimeFormatter2( iface ), value.UniversalTime, WindowsGetStringRawBuffer( zone, NULL ), result );
}

static const IDateTimeFormatter2Vtbl formatter2_vtbl =
{
    formatter2_QueryInterface,
    formatter2_AddRef,
    formatter2_Release,
    /* IInspectable methods */
    formatter2_GetIids,
    formatter2_GetRuntimeClassName,
    formatter2_GetTrustLevel,
    /* IDateTimeFormatter2 methods */
    formatter2_FormatUsingTimeZone,
};

/* ---- creation ---- */

/* the user's region (ISO 3166 two letters) */
static HRESULT user_region( HSTRING *out )
{
    WCHAR iso[8];

    if (!GetGeoInfoW( GetUserGeoID( GEOCLASS_NATION ), GEO_ISO2, iso, ARRAY_SIZE(iso), 0 )) wcscpy( iso, L"US" );
    return WindowsCreateString( iso, wcslen( iso ), out );
}

/* the user's language (one string, created here) and region */
static HRESULT user_context( HSTRING **languages, HSTRING *region )
{
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    HRESULT hr;

    if (!GetUserDefaultLocaleName( locale, ARRAY_SIZE(locale) )) wcscpy( locale, L"en-US" );
    if (!(*languages = calloc( 1, sizeof(**languages) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = WindowsCreateString( locale, wcslen( locale ), &(*languages)[0] )))
    {
        free( *languages );
        return hr;
    }
    if (FAILED(hr = user_region( region )))
    {
        WindowsDeleteString( (*languages)[0] );
        free( *languages );
    }
    return hr;
}

/* takes the languages (an array of count strings, count 0 for the user's) and the region (NULL for the user's);
 * calendar and clock may be NULL or empty for the defaults, and are copied */
static HRESULT formatter_create( const WCHAR *text, UINT32 length, HSTRING *languages, UINT32 count, HSTRING region,
                                 HSTRING calendar, HSTRING clock, IDateTimeFormatter **out )
{
    struct date_time_formatter *impl;
    WCHAR name[LOCALE_NAME_MAX_LENGTH], format[MAX_PATTERN];
    const WCHAR *clock_name;
    BOOL made = FALSE;
    HRESULT hr;
    UINT32 i;

    if (!length) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IDateTimeFormatter_iface.lpVtbl = &formatter_vtbl;
    impl->IDateTimeFormatter2_iface.lpVtbl = &formatter2_vtbl;
    impl->ref = 1;

    if (!count)
    {
        if (FAILED(hr = user_context( &languages, &region ))) goto failed;
        count = 1;
        made = TRUE;
    }
    impl->languages = languages;
    impl->language_count = count;
    impl->region = region;

    /* the first language the system knows, else the user's */
    for (i = 0; i < count; i++)
        if (GetLocaleInfoEx( WindowsGetStringRawBuffer( languages[i], NULL ), LOCALE_SNAME, name, ARRAY_SIZE(name) ) &&
            name[0] && wcscmp( name, L"!x-sys-default-locale" ))
            break;
    if (i == count && !GetUserDefaultLocaleName( name, ARRAY_SIZE(name) )) wcscpy( name, L"en-US" );
    wcscpy( impl->locale, name );

    if (FAILED(hr = WindowsCreateString( L"Latn", 4, &impl->numerals ))) goto failed;
    if (WindowsGetStringLen( calendar )) hr = WindowsDuplicateString( calendar, &impl->calendar );
    else hr = WindowsCreateString( L"GregorianCalendar", 17, &impl->calendar );
    if (FAILED(hr)) goto failed;
    if (WindowsGetStringLen( clock )) hr = WindowsDuplicateString( clock, &impl->clock );
    else
    {
        clock_name = L"12HourClock";
        if (GetLocaleInfoEx( impl->locale, LOCALE_STIMEFORMAT, format, ARRAY_SIZE(format) ) && wcschr( format, 'H' ))
            clock_name = L"24HourClock";
        hr = WindowsCreateString( clock_name, wcslen( clock_name ), &impl->clock );
    }
    if (FAILED(hr)) goto failed;

    if (wcschr( text, '{' ))
    {
        /* a pattern: the template stays empty and the Include properties None */
        if (!check_pattern( text )) hr = E_INVALIDARG;
        else if (!(impl->pattern = wcsdup( text ))) hr = E_OUTOFMEMORY;
    }
    else hr = parse_template( impl, text );
    if (FAILED(hr)) goto failed;
    *out = &impl->IDateTimeFormatter_iface;
    TRACE( "created %p, %s, pattern %s, locale %s.\n", impl, debugstr_wn( text, length ), debugstr_w( impl->pattern ),
           debugstr_w( impl->locale ) );
    return S_OK;

failed:
    /* the languages and the region stay with the caller unless they were made here */
    if (made)
    {
        for (i = 0; i < count; i++) WindowsDeleteString( languages[i] );
        free( languages );
        WindowsDeleteString( region );
    }
    WindowsDeleteString( impl->tmpl );
    WindowsDeleteString( impl->calendar );
    WindowsDeleteString( impl->clock );
    WindowsDeleteString( impl->numerals );
    free( impl->pattern );
    free( impl );
    return hr;
}

/* a formatter for a template, the user's context */
static HRESULT formatter_create_default( const WCHAR *text, IDateTimeFormatter **out )
{
    return formatter_create( text, wcslen( text ), NULL, 0, NULL, NULL, NULL, out );
}

/* the template words of the format enumerations */
static UINT32 enum_template( WCHAR *out, YearFormat year, MonthFormat month, DayFormat day, DayOfWeekFormat day_of_week,
                             HourFormat hour, MinuteFormat minute, SecondFormat second )
{
    static const WCHAR *const year_words[] = { NULL, L"year", L"year.abbreviated", L"year.full" };
    static const WCHAR *const month_words[] = { NULL, L"month", L"month.abbreviated", L"month.full", L"month.numeric" };
    static const WCHAR *const week_words[] = { NULL, L"dayofweek", L"dayofweek.abbreviated", L"dayofweek.full" };
    const WCHAR *words[7] = {0};
    UINT32 i, n = 0;

    if (year >= 0 && year < ARRAY_SIZE(year_words)) words[0] = year_words[year];
    if (month >= 0 && month < ARRAY_SIZE(month_words)) words[1] = month_words[month];
    if (day == DayFormat_Default) words[2] = L"day";
    if (day_of_week >= 0 && day_of_week < ARRAY_SIZE(week_words)) words[3] = week_words[day_of_week];
    if (hour == HourFormat_Default) words[4] = L"hour";
    if (minute == MinuteFormat_Default) words[5] = L"minute";
    if (second == SecondFormat_Default) words[6] = L"second";

    out[0] = 0;
    for (i = 0; i < ARRAY_SIZE(words); i++)
    {
        if (!words[i]) continue;
        if (n++) wcscat( out, L" " );
        wcscat( out, words[i] );
    }
    return wcslen( out );
}

struct factory
{
    IActivationFactory IActivationFactory_iface;
    IDateTimeFormatterFactory IDateTimeFormatterFactory_iface;
    IDateTimeFormatterStatics IDateTimeFormatterStatics_iface;
    LONG ref;
};

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IDateTimeFormatterFactory ))
        *out = &impl->IDateTimeFormatterFactory_iface;
    else if (IsEqualGUID( iid, &IID_IDateTimeFormatterStatics ))
        *out = &impl->IDateTimeFormatterStatics_iface;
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
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    static const GUID *const list[] = { &IID_IDateTimeFormatterFactory, &IID_IDateTimeFormatterStatics };

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return inspectable_get_iids( list, ARRAY_SIZE(list), iid_count, iids );
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    return inspectable_get_class_name( L"Windows.Globalization.DateTimeFormatting.DateTimeFormatter", class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    return formatter_create_default( L"shortdate shorttime", (IDateTimeFormatter **)instance );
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

/* ---- IDateTimeFormatterFactory ---- */

DEFINE_IINSPECTABLE( creator, IDateTimeFormatterFactory, struct factory, IActivationFactory_iface )

static HRESULT WINAPI creator_CreateDateTimeFormatter( IDateTimeFormatterFactory *iface, HSTRING text,
                                                       IDateTimeFormatter **result )
{
    UINT32 len;
    const WCHAR *str = WindowsGetStringRawBuffer( text, &len );

    TRACE( "iface %p, text %s, result %p.\n", iface, debugstr_hstring( text ), result );
    if (!result) return E_POINTER;
    *result = NULL;
    return formatter_create( str, len, NULL, 0, NULL, NULL, NULL, (IDateTimeFormatter **)result );
}

/* the template, languages (an iterable, may be NULL for the user's), region, calendar and clock */
static HRESULT create_with_context( HSTRING text, IIterable_HSTRING *iterable, HSTRING region, HSTRING calendar,
                                    HSTRING clock, IDateTimeFormatter **result )
{
    HSTRING *list = NULL, copy = NULL;
    UINT32 count = 0, len, i;
    const WCHAR *str = WindowsGetStringRawBuffer( text, &len );
    HRESULT hr;

    if (!result) return E_POINTER;
    *result = NULL;
    if (iterable)
    {
        if (FAILED(hr = languages_from_iterable( iterable, &list, &count ))) return hr;
        if (region && !WindowsGetStringLen( region )) hr = E_INVALIDARG;
        else if (region) hr = WindowsDuplicateString( region, &copy );
        else hr = user_region( &copy );
        if (FAILED(hr)) goto failed;
    }
    if (FAILED(hr = formatter_create( str, len, list, count, copy, calendar, clock, (IDateTimeFormatter **)result )))
    {
        WindowsDeleteString( copy );
        goto failed;
    }
    return S_OK;

failed:
    for (i = 0; i < count; i++) WindowsDeleteString( list[i] );
    free( list );
    return hr;
}

static HRESULT WINAPI creator_CreateDateTimeFormatterLanguages( IDateTimeFormatterFactory *iface, HSTRING text,
                                                                IIterable_HSTRING *languages, IDateTimeFormatter **result )
{
    TRACE( "iface %p, text %s, languages %p, result %p.\n", iface, debugstr_hstring( text ), languages, result );
    if (!languages) return E_INVALIDARG;
    return create_with_context( text, languages, NULL, NULL, NULL, result );
}

static HRESULT WINAPI creator_CreateDateTimeFormatterContext( IDateTimeFormatterFactory *iface, HSTRING text,
                                                              IIterable_HSTRING *languages, HSTRING region,
                                                              HSTRING calendar, HSTRING clock, IDateTimeFormatter **result )
{
    TRACE( "iface %p, text %s, languages %p, region %s, calendar %s, clock %s, result %p.\n", iface,
           debugstr_hstring( text ), languages, debugstr_hstring( region ), debugstr_hstring( calendar ),
           debugstr_hstring( clock ), result );
    if (!languages) return E_INVALIDARG;
    return create_with_context( text, languages, region, calendar, clock, result );
}

static HRESULT WINAPI creator_CreateDateTimeFormatterDate( IDateTimeFormatterFactory *iface, YearFormat year,
                                                           MonthFormat month, DayFormat day, DayOfWeekFormat day_of_week,
                                                           IDateTimeFormatter **result )
{
    WCHAR text[128];
    UINT32 len;

    TRACE( "iface %p, result %p.\n", iface, result );
    if (!result) return E_POINTER;
    *result = NULL;
    len = enum_template( text, year, month, day, day_of_week, HourFormat_None, MinuteFormat_None, SecondFormat_None );
    return formatter_create( text, len, NULL, 0, NULL, NULL, NULL, (IDateTimeFormatter **)result );
}

static HRESULT WINAPI creator_CreateDateTimeFormatterTime( IDateTimeFormatterFactory *iface, HourFormat hour,
                                                           MinuteFormat minute, SecondFormat second,
                                                           IDateTimeFormatter **result )
{
    WCHAR text[128];
    UINT32 len;

    TRACE( "iface %p, result %p.\n", iface, result );
    if (!result) return E_POINTER;
    *result = NULL;
    len = enum_template( text, YearFormat_None, MonthFormat_None, DayFormat_None, DayOfWeekFormat_None, hour, minute,
                         second );
    return formatter_create( text, len, NULL, 0, NULL, NULL, NULL, (IDateTimeFormatter **)result );
}

static HRESULT WINAPI creator_CreateDateTimeFormatterDateTimeLanguages( IDateTimeFormatterFactory *iface, YearFormat year,
                                                                        MonthFormat month, DayFormat day,
                                                                        DayOfWeekFormat day_of_week, HourFormat hour,
                                                                        MinuteFormat minute, SecondFormat second,
                                                                        IIterable_HSTRING *languages,
                                                                        IDateTimeFormatter **result )
{
    WCHAR text[128];
    HSTRING str;
    HRESULT hr;

    TRACE( "iface %p, languages %p, result %p.\n", iface, languages, result );
    if (!languages) return E_INVALIDARG;
    enum_template( text, year, month, day, day_of_week, hour, minute, second );
    if (FAILED(hr = WindowsCreateString( text, wcslen( text ), &str ))) return hr;
    hr = create_with_context( str, languages, NULL, NULL, NULL, result );
    WindowsDeleteString( str );
    return hr;
}

static HRESULT WINAPI creator_CreateDateTimeFormatterDateTimeContext( IDateTimeFormatterFactory *iface, YearFormat year,
                                                                      MonthFormat month, DayFormat day,
                                                                      DayOfWeekFormat day_of_week, HourFormat hour,
                                                                      MinuteFormat minute, SecondFormat second,
                                                                      IIterable_HSTRING *languages, HSTRING region,
                                                                      HSTRING calendar, HSTRING clock,
                                                                      IDateTimeFormatter **result )
{
    WCHAR text[128];
    HSTRING str;
    HRESULT hr;

    TRACE( "iface %p, languages %p, region %s, result %p.\n", iface, languages, debugstr_hstring( region ), result );
    if (!languages) return E_INVALIDARG;
    enum_template( text, year, month, day, day_of_week, hour, minute, second );
    if (FAILED(hr = WindowsCreateString( text, wcslen( text ), &str ))) return hr;
    hr = create_with_context( str, languages, region, calendar, clock, result );
    WindowsDeleteString( str );
    return hr;
}

static const IDateTimeFormatterFactoryVtbl creator_vtbl =
{
    creator_QueryInterface,
    creator_AddRef,
    creator_Release,
    /* IInspectable methods */
    creator_GetIids,
    creator_GetRuntimeClassName,
    creator_GetTrustLevel,
    /* IDateTimeFormatterFactory methods */
    creator_CreateDateTimeFormatter,
    creator_CreateDateTimeFormatterLanguages,
    creator_CreateDateTimeFormatterContext,
    creator_CreateDateTimeFormatterDate,
    creator_CreateDateTimeFormatterTime,
    creator_CreateDateTimeFormatterDateTimeLanguages,
    creator_CreateDateTimeFormatterDateTimeContext,
};

/* ---- IDateTimeFormatterStatics ---- */

DEFINE_IINSPECTABLE( statics, IDateTimeFormatterStatics, struct factory, IActivationFactory_iface )

static HRESULT WINAPI statics_get_LongDate( IDateTimeFormatterStatics *iface, IDateTimeFormatter **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return formatter_create_default( L"longdate", (IDateTimeFormatter **)value );
}

static HRESULT WINAPI statics_get_LongTime( IDateTimeFormatterStatics *iface, IDateTimeFormatter **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return formatter_create_default( L"longtime", (IDateTimeFormatter **)value );
}

static HRESULT WINAPI statics_get_ShortDate( IDateTimeFormatterStatics *iface, IDateTimeFormatter **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return formatter_create_default( L"shortdate", (IDateTimeFormatter **)value );
}

static HRESULT WINAPI statics_get_ShortTime( IDateTimeFormatterStatics *iface, IDateTimeFormatter **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return formatter_create_default( L"shorttime", (IDateTimeFormatter **)value );
}

static const IDateTimeFormatterStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IDateTimeFormatterStatics methods */
    statics_get_LongDate,
    statics_get_LongTime,
    statics_get_ShortDate,
    statics_get_ShortTime,
};

static struct factory factory =
{
    {&factory_vtbl},
    {&creator_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *date_time_formatter_factory = &factory.IActivationFactory_iface;
