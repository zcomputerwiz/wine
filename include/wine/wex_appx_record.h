/*
 * WineExplorer - wex_appx_record.h
 *
 * The grammar of a package catalog record (appx-catalog\PackageFullName.wexappx; the format is described in
 * server/uwp_context.h): the one strict reader, shared by the Wine server (the package context of a token), the
 * writer wexappx (which checks every record before it writes it) and the app-service broker (appservicebroker.exe),
 * so that no third, more lenient reader decides what a record declares; kernelbase, which answers questions about
 * packages, reads them with it too. It allocates nothing and works on a record's UTF-16 text in memory. Static
 * inline: the users are the server (Unix) and PE programs.
 *
 * wex_record_check needs about 46 KB of working memory (struct wex_record_work), which it takes from the stack: call it
 * on a thread with an ordinary stack (the default 1 MB of a PE thread, the server's main thread), never on a small worker
 * stack. Who cannot know his stack (kernelbase, on any thread of any program) allocates the structure and calls
 * wex_record_check_with. It is one verdict in both cases.
 *
 * A package that is only staged (StagePackageAsync) has its record under another name, PackageFullName.wexstaged: every
 * reader that looks for *.wexappx passes over it, the ones from before that state too. It becomes PackageFullName.wexappx
 * when the package is registered.
 *
 * One version of an application takes the place of another in two steps: the record of the new one is published, then the
 * old one goes. What is cut off in between leaves two packages of one family. The new record names those whose place it
 * takes ("x-replaces"), so that the readers know which one counts (wex_record_pick).
 *
 * Copyright 2026 WineExplorer contributors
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

#ifndef __WINE_WEX_APPX_RECORD_H
#define __WINE_WEX_APPX_RECORD_H

#include <stddef.h>
#include <string.h>
#include "windef.h"     /* WCHAR */

#define WEX_RECORD_FULL_NAME_MAX     127    /* PACKAGE_FULL_NAME_MAX_LENGTH */
#define WEX_RECORD_APP_ID_MAX        64
#define WEX_RECORD_REL_PATH_MAX      512
#define WEX_RECORD_ENTRY_POINT_MAX   256
#define WEX_RECORD_SERVICE_NAME_MAX  255
#define WEX_RECORD_PARAMETER_GROUP_MAX 1024 /* "GroupId=Parameters" of a full-trust process */
#define WEX_RECORD_APPS_MAX          100    /* the manifest schema's limit of applications in a package */
#define WEX_RECORD_SERVICES_MAX      256
#define WEX_RECORD_FULLTRUST_MAX     256
#define WEX_RECORD_FILE_TYPES_MAX    512    /* x-filetype lines of a package; never smaller: a record with more is corrupt */
#define WEX_RECORD_FILE_TYPE_NAME_MAX 100   /* the manifest schema's limit of an association's name */
#define WEX_RECORD_EXTENSION_MAX     64     /* the manifest schema's limit of a file type, with its dot */
#define WEX_RECORD_PROTOCOLS_MAX     256    /* x-protocol lines of a package; never smaller: a record with more is corrupt */
#define WEX_RECORD_PROTOCOL_MIN      2      /* the manifest schema's limits of a protocol's name (before 2019) */
#define WEX_RECORD_PROTOCOL_MAX      39
#define WEX_RECORD_MAX_BYTES         (512 * 1024)   /* a record file, for every reader (the server included) */
#define WEX_RECORD_REPLACES_MAX      16     /* x-replaces lines of a record */
#define WEX_RECORD_VERSIONS_MAX      8      /* the records of one family of which a reader looks for the one that counts */

#define WEX_RECORD_MAGIC "WEXAPPX 1"

/* The machine's catalog (packages installed for every user, frameworks among them): one fixed path on drive C:,
 * never %ProgramData%, which a process sets as it likes. The Wine server reads it relative to the prefix directory;
 * Windows code (kernelbase, wexappx, the app-service broker) by its DOS path. */
#define WEX_RECORD_MACHINE_CATALOG_UNIX  "dosdevices/c:/ProgramData/WineExplorer/appx-catalog"
#define WEX_RECORD_MACHINE_CATALOG       L"C:\\ProgramData\\WineExplorer\\appx-catalog"
/* The package directories of the machine's packages: C:\Program Files\WindowsApps\PackageFullName, the one fixed
 * place (never %ProgramFiles%); a machine record whose root is anywhere else is corrupt
 * (wex_record_machine_root). */
#define WEX_RECORD_MACHINE_STORE         L"C:\\Program Files\\WindowsApps"
#define WEX_RECORD_MACHINE_STORE_ASCII   "C:\\Program Files\\WindowsApps"

struct wex_record_field
{
    const WCHAR *str;
    size_t       len;   /* in characters */
};

static inline int wex_record_name_char( WCHAR ch )
{
    return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
           ch == '.' || ch == '-';
}

static inline WCHAR wex_record_lower( WCHAR ch )
{
    return (ch >= 'A' && ch <= 'Z') ? ch + 'a' - 'A' : ch;
}

/* compare a counted string with an ASCII string, ignoring ASCII case */
static inline int wex_record_equal_ascii( const WCHAR *str, size_t len, const char *ascii, size_t ascii_len )
{
    size_t i;

    if (len != ascii_len) return 0;
    for (i = 0; i < len; i++) if (wex_record_lower( str[i] ) != wex_record_lower( (unsigned char)ascii[i] )) return 0;
    return 1;
}

/* compare two fields, ignoring ASCII case */
static inline int wex_record_equal_field( const struct wex_record_field *a, const struct wex_record_field *b )
{
    size_t i;

    if (a->len != b->len) return 0;
    for (i = 0; i < a->len; i++) if (wex_record_lower( a->str[i] ) != wex_record_lower( b->str[i] )) return 0;
    return 1;
}

/* is this field exactly the given keyword? */
static inline int wex_record_is_keyword( const struct wex_record_field *field, const char *keyword )
{
    size_t i, len = strlen( keyword );

    if (field->len != len) return 0;
    for (i = 0; i < len; i++) if (field->str[i] != (unsigned char)keyword[i]) return 0;
    return 1;
}

/* a line kind reserved for later additions ("x-" and a name): readers ignore it; a reader that later gives one a
 * meaning checks it as strictly as any other line */
static inline int wex_record_is_reserved( const struct wex_record_field *field )
{
    return field->len > 2 && field->str[0] == 'x' && field->str[1] == '-';
}

/* a parameter group of a full-trust process: "GroupId=Parameters" with a group id that is not empty */
static inline int wex_record_valid_parameter_group( const struct wex_record_field *group )
{
    size_t i;

    if (group->len > WEX_RECORD_PARAMETER_GROUP_MAX) return 0;
    for (i = 0; i < group->len; i++)
    {
        if (group->str[i] == '=') return i > 0;
        if (!wex_record_name_char( group->str[i] )) return 0;
    }
    return 0;
}

/* a DOS device name (CON, PRN, AUX, NUL, COM1-9, LPT1-9, CONIN$, CONOUT$), with or without an extension: Windows
 * opens the device instead of a file of that name */
static inline int wex_record_is_dos_device( const WCHAR *name, size_t len )
{
    static const char * const devices[] = { "con", "prn", "aux", "nul", "conin$", "conout$" };
    size_t i, base = 0;

    while (base < len && name[base] != '.') base++;
    while (base && name[base - 1] == ' ') base--;
    for (i = 0; i < sizeof(devices) / sizeof(devices[0]); i++)
        if (wex_record_equal_ascii( name, base, devices[i], strlen( devices[i] ) )) return 1;
    return base == 4 && name[3] >= '1' && name[3] <= '9' &&
           (wex_record_equal_ascii( name, 3, "com", 3 ) || wex_record_equal_ascii( name, 3, "lpt", 3 ));
}

/* a relative path inside the package: components separated by single backslashes, none of them "." or "..",
 * none ending in a dot or a space, none a DOS device name, no drive, stream or wildcard syntax */
static inline int wex_record_valid_relative_path( const struct wex_record_field *path )
{
    size_t i, start = 0;

    if (!path->len || path->len > WEX_RECORD_REL_PATH_MAX) return 0;
    for (i = 0; i <= path->len; i++)
    {
        WCHAR ch = i < path->len ? path->str[i] : '\\';

        if (ch == '\\')
        {
            size_t n = i - start;

            if (!n) return 0;
            if (path->str[start] == '.' && (n == 1 || (n == 2 && path->str[start + 1] == '.'))) return 0;
            if (path->str[i - 1] == '.' || path->str[i - 1] == ' ') return 0;
            if (wex_record_is_dos_device( path->str + start, n )) return 0;
            start = i + 1;
        }
        else if (ch < 0x20 || ch > 0x7e || ch == '/' || ch == ':' || ch == '"' || ch == '<' || ch == '>' ||
                 ch == '|' || ch == '?' || ch == '*')
            return 0;
    }
    return 1;
}

static inline int wex_record_valid_class_id( const struct wex_record_field *id )
{
    size_t i;

    if (!id->len || id->len > 255) return 0;
    for (i = 0; i < id->len; i++) if (!wex_record_name_char( id->str[i] ) && id->str[i] != '_') return 0;
    return 1;
}

static inline int wex_record_valid_app_id( const struct wex_record_field *id )
{
    size_t i;

    if (!id->len || id->len > WEX_RECORD_APP_ID_MAX) return 0;
    for (i = 0; i < id->len; i++) if (!wex_record_name_char( id->str[i] ) || id->str[i] == '-') return 0;
    return 1;
}

/* The file types no application is offered for: opening one runs something, or changes the system. This is policy and may
 * change: whoever writes the types (wexappx) or uses them (what registers and offers them) skips such a type. It never
 * decides whether a record is valid, or a longer list would make installed packages unusable. */
static inline int wex_record_forbidden_extension( const struct wex_record_field *ext )
{
    static const char * const forbidden[] =
    {
        ".accountpicture-ms", ".appx", ".appxbundle", ".application", ".appref-ms", ".bas", ".bat", ".cer", ".chm", ".cmd",
        ".com", ".cpl", ".crt", ".dll", ".drv", ".exe", ".fon", ".gadget", ".hlp", ".hta", ".inf", ".ins", ".jse", ".lnk",
        ".msi", ".msix", ".msixbundle", ".msp", ".ocx", ".pif", ".ps1", ".reg", ".scf", ".scr", ".shb", ".shs", ".sys",
        ".url", ".vbe", ".vbs", ".wexappx", ".wexstaged", ".ws", ".wsc", ".wsf", ".wsh"
    };
    size_t i;

    for (i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++)
        if (wex_record_equal_ascii( ext->str, ext->len, forbidden[i], strlen( forbidden[i] ) )) return 1;
    return 0;
}

/* the form of a file type an application opens: one dot at the start, then printable characters that can stand in a file
 * name; no other dot and no space */
static inline int wex_record_valid_extension( const struct wex_record_field *ext )
{
    size_t i;

    if (ext->len < 2 || ext->len > WEX_RECORD_EXTENSION_MAX || ext->str[0] != '.') return 0;
    for (i = 1; i < ext->len; i++)
    {
        WCHAR ch = ext->str[i];

        if (ch <= 0x20 || ch > 0x7e || ch == '.' || ch == '\\' || ch == '/' || ch == ':' || ch == '"' || ch == '<' ||
            ch == '>' || ch == '|' || ch == '?' || ch == '*' || ch == '%')
            return 0;
    }
    return 1;
}

/* the form of a protocol an application opens (the scheme of a URI, without its colon): a small letter, then small letters,
 * digits and "-.+" */
static inline int wex_record_valid_protocol( const struct wex_record_field *protocol )
{
    size_t i;

    if (protocol->len < WEX_RECORD_PROTOCOL_MIN || protocol->len > WEX_RECORD_PROTOCOL_MAX) return 0;
    if (protocol->str[0] < 'a' || protocol->str[0] > 'z') return 0;
    for (i = 1; i < protocol->len; i++)
    {
        WCHAR ch = protocol->str[i];

        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.' || ch == '+')) return 0;
    }
    return 1;
}

/* The protocols no application is offered for: the system gives them a meaning of its own, or the name is that of a class of
 * files that runs something (a protocol and a file class share one place in the registry). Policy, as with the file types: it
 * never decides whether a record is valid. */
static inline int wex_record_forbidden_protocol( const struct wex_record_field *protocol )
{
    static const char * const forbidden[] =
    {
        "about", "application.manifest", "application.reference", "batfile", "blob", "cerfile", "chm.file", "clsid", "cmdfile",
        "comfile", "cplfile", "directory", "dllfile", "drive", "drvfile", "exefile", "file", "folder", "fonfile", "hlpfile",
        "htafile", "inffile", "insfile", "internetshortcut", "javascript", "jscript", "jsefile", "jsfile", "lnkfile", "local", "mk",
        "ms-appdata", "ms-appx", "ms-appx-web", "ms-its", "ms-resource", "msi.package", "msi.patch", "ocxfile", "piffile",
        "regfile", "res", "scrfile", "scriptletfile", "search", "search-ms", "shbfile", "shcmdfile", "shell", "shsfile", "sysfile",
        "ttffile", "unknown", "vbefile", "vbscript", "vbsfile", "wsffile", "wsfile", "wshfile"
    };
    size_t i;

    for (i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++)
        if (wex_record_equal_ascii( protocol->str, protocol->len, forbidden[i], strlen( forbidden[i] ) )) return 1;
    return 0;
}

/* the name of a file type association: letters, digits and "-._+", as the manifest schema has it */
static inline int wex_record_valid_file_type_name( const struct wex_record_field *name )
{
    size_t i;

    if (!name->len || name->len > WEX_RECORD_FILE_TYPE_NAME_MAX) return 0;
    for (i = 0; i < name->len; i++)
        if (!wex_record_name_char( name->str[i] ) && name->str[i] != '_' && name->str[i] != '+') return 0;
    return 1;
}

/* split the next line of a record into its tab separated fields; returns the number of fields, 0 at the
 * end and -1 on a malformed line */
static inline int wex_record_next_line( const WCHAR **pos, const WCHAR *end, struct wex_record_field fields[4] )
{
    const WCHAR *p = *pos, *start = p;
    int count = 0;

    if (p == end) return 0;
    for (;; p++)
    {
        if (p == end) return -1;  /* the last line has no line feed */
        if (*p == '\t' || *p == '\n')
        {
            if (count == 4) return -1;
            fields[count].str = start;
            fields[count].len = p - start;
            count++;
            start = p + 1;
            if (*p == '\n') break;
        }
        else if (*p < 0x20 || *p > 0x7e) return -1;
    }
    *pos = p + 1;
    return count;
}

/* the package directory of a record: a path on drive C: whose last component is the package full name; *root_rel
 * is the part after "C:\" */
static inline int wex_record_valid_root( const struct wex_record_field *root, const struct wex_record_field *full_name,
                                         struct wex_record_field *root_rel )
{
    struct wex_record_field last;

    if (root->len < 3 + full_name->len || wex_record_lower( root->str[0] ) != 'c' || root->str[1] != ':' ||
        root->str[2] != '\\')
        return 0;
    root_rel->str = root->str + 3;
    root_rel->len = root->len - 3;
    last.str = root_rel->str + root_rel->len - full_name->len;
    last.len = full_name->len;
    return wex_record_valid_relative_path( root_rel ) &&
           !(root_rel->len > full_name->len && root_rel->str[root_rel->len - full_name->len - 1] != '\\') &&
           wex_record_equal_field( &last, full_name );
}

/* the root of a record in the machine's catalog: exactly WEX_RECORD_MACHINE_STORE\full_name (ASCII case ignored),
 * nothing deeper and nothing elsewhere; 1 when it is */
static inline int wex_record_machine_root( const struct wex_record_field *root, const struct wex_record_field *full_name )
{
    static const char store[] = WEX_RECORD_MACHINE_STORE_ASCII "\\";
    const size_t store_len = sizeof(store) - 1;
    struct wex_record_field last;

    if (root->len != store_len + full_name->len) return 0;
    if (!wex_record_equal_ascii( root->str, store_len, store, store_len )) return 0;
    last.str = root->str + store_len;
    last.len = full_name->len;
    return wex_record_equal_field( &last, full_name );
}

/* a package full name, Name_Version_Architecture_ResourceId_PublisherId (the one grammar: the server's
 * split_full_name and wexappx's valid_full_name call this; split_full_name then only computes offsets): name
 * characters and exactly four underscores, a name before the first, a publisher id after the last, not starting
 * with a dot */
static inline int wex_record_valid_full_name( const struct wex_record_field *name )
{
    size_t i, count = 0, first = 0, last = 0;

    if (!name->len || name->len > WEX_RECORD_FULL_NAME_MAX || name->str[0] == '.') return 0;
    for (i = 0; i < name->len; i++)
    {
        if (name->str[i] == '_')
        {
            if (!count++) first = i;
            last = i;
        }
        else if (!wex_record_name_char( name->str[i] )) return 0;
    }
    return count == 4 && first && last + 1 < name->len;
}

/* do two package full names (good ones, wex_record_valid_full_name) belong to one family, Name_PublisherId? */
static inline int wex_record_same_family( const struct wex_record_field *a, const struct wex_record_field *b )
{
    struct wex_record_field name_a = *a, name_b = *b, id_a = *a, id_b = *b;

    for (name_a.len = 0; a->str[name_a.len] != '_'; name_a.len++) ;
    for (name_b.len = 0; b->str[name_b.len] != '_'; name_b.len++) ;
    for (id_a.len = 0; a->str[a->len - id_a.len - 1] != '_'; id_a.len++) ;
    for (id_b.len = 0; b->str[b->len - id_b.len - 1] != '_'; id_b.len++) ;
    id_a.str = a->str + a->len - id_a.len;
    id_b.str = b->str + b->len - id_b.len;
    return wex_record_equal_field( &name_a, &name_b ) && wex_record_equal_field( &id_a, &id_b );
}

/* one line after the root, on its own: 1 when its form is right (or it is a reserved line), 0 when the record is
 * corrupt */
static inline int wex_record_valid_line( const struct wex_record_field *fields, int count )
{
    /* a dependency names the package full name the dependent's context takes classes from: one that is not a full
     * name makes the record corrupt, never a dependency silently left out (review N4) */
    if (wex_record_is_keyword( &fields[0], "dependency" ))
        return count == 2 && wex_record_valid_full_name( &fields[1] );
    /* the publisher is information for the package APIs of kernelbase */
    if (wex_record_is_keyword( &fields[0], "publisher" ) || wex_record_is_keyword( &fields[0], "framework" ))
        return count == 2 && fields[1].len;
    /* an app service an application declares: information for the app-service broker */
    if (wex_record_is_keyword( &fields[0], "appservice" ))
        return count >= 3 && wex_record_valid_app_id( &fields[1] ) && fields[2].len &&
               fields[2].len <= WEX_RECORD_SERVICE_NAME_MAX &&
               (count < 4 || (fields[3].len && fields[3].len <= WEX_RECORD_ENTRY_POINT_MAX));
    /* a file type an application opens, "x-filetype", application, association, ".ext": information for the app-service
     * broker and the shell. The kind is one of the reserved ones, so that an older reader passes over it. */
    if (count > 0 && wex_record_is_keyword( &fields[0], "x-filetype" ))
        return count == 4 && wex_record_valid_app_id( &fields[1] ) && wex_record_valid_file_type_name( &fields[2] ) &&
               wex_record_valid_extension( &fields[3] );
    /* a package whose place this one takes; wex_record_valid_replaces has the rest */
    if (count > 0 && wex_record_is_keyword( &fields[0], "x-replaces" ))
        return count == 2 && wex_record_valid_full_name( &fields[1] );
    /* a protocol an application opens, "x-protocol", application, protocol: for the same readers */
    if (count > 0 && wex_record_is_keyword( &fields[0], "x-protocol" ))
        return count == 3 && wex_record_valid_app_id( &fields[1] ) && wex_record_valid_protocol( &fields[2] );
    if (count > 0 && wex_record_is_reserved( &fields[0] )) return 1;
    if (count < 3 || !wex_record_valid_relative_path( &fields[2] )) return 0;
    /* a full-trust process of an application: information for FullTrustProcessLauncher */
    if (wex_record_is_keyword( &fields[0], "fulltrust" ))
        return wex_record_valid_app_id( &fields[1] ) && (count < 4 || wex_record_valid_parameter_group( &fields[3] ));
    if (wex_record_is_keyword( &fields[0], "app" ))
        return wex_record_valid_app_id( &fields[1] ) &&
               (count < 4 || (fields[3].len && fields[3].len <= WEX_RECORD_ENTRY_POINT_MAX));
    if (wex_record_is_keyword( &fields[0], "class" )) return count == 3 && wex_record_valid_class_id( &fields[1] );
    return 0;   /* an unknown keyword */
}

struct wex_record_fulltrust
{
    struct wex_record_field app_id;
    struct wex_record_field exe;
    struct wex_record_field group;   /* the group id, empty for the default */
};

/* the working memory of a check */
struct wex_record_work
{
    struct wex_record_field     apps[WEX_RECORD_APPS_MAX];
    struct wex_record_field     services[WEX_RECORD_SERVICES_MAX], service_apps[WEX_RECORD_SERVICES_MAX];
    struct wex_record_fulltrust fulltrust[WEX_RECORD_FULLTRUST_MAX];
    struct wex_record_field     types[WEX_RECORD_FILE_TYPES_MAX], type_apps[WEX_RECORD_FILE_TYPES_MAX];
    struct wex_record_field     protocols[WEX_RECORD_PROTOCOLS_MAX], protocol_apps[WEX_RECORD_PROTOCOLS_MAX];
};

/* the x-replaces lines of a record whose lines are good each: packages of the record's own family, not itself, and not in
 * the record of a framework, whose versions stay beside each other */
static inline int wex_record_valid_replaces( const WCHAR *text, size_t text_len, const struct wex_record_field *full_name )
{
    struct wex_record_field fields[4];
    const WCHAR *pos = text, *end = text + text_len;
    int framework = 0, count = 0;

    while (wex_record_next_line( &pos, end, fields ) > 0)
    {
        if (wex_record_is_keyword( &fields[0], "framework" )) framework = 1;
        if (!wex_record_is_keyword( &fields[0], "x-replaces" )) continue;
        if (++count > WEX_RECORD_REPLACES_MAX || wex_record_equal_field( &fields[1], full_name ) ||
            !wex_record_same_family( &fields[1], full_name ))
            return 0;
    }
    return !framework || !count;
}

/* does a record (a good one, wex_record_check) say that its package takes the place of the package other? */
static inline int wex_record_replaces( const WCHAR *text, size_t text_len, const struct wex_record_field *other )
{
    struct wex_record_field fields[4];
    const WCHAR *pos = text, *end = text + text_len;

    while (wex_record_next_line( &pos, end, fields ) > 0)
        if (wex_record_is_keyword( &fields[0], "x-replaces" ) && wex_record_equal_field( &fields[1], other )) return 1;
    return 0;
}

/* THE RULE for several registered packages of one family in one catalog: replaced[i] says whether the record of another
 * one of them names package i in an x-replaces line. The one that counts is the only one that nobody replaces; -1 when
 * there is none or more than one (packages that do not know of each other, or that name each other): then nothing says
 * which one is meant, and a start fails. Who lists packages leaves out the replaced ones and lists the rest, all of them
 * when nothing would be left. */
static inline int wex_record_pick( const unsigned char *replaced, unsigned int count )
{
    unsigned int i;
    int found = -1;

    for (i = 0; i < count; i++)
    {
        if (replaced[i]) continue;
        if (found != -1) return -1;
        found = i;
    }
    return found;
}

/* the declarations of a record must agree with each other (its lines are already checked one by one): unique
 * application ids and service names (ignoring case, as Windows does), app service and full-trust lines only for
 * declared applications, one executable per application's full-trust lines, one default group and unique group
 * ids per application, file types and protocols only for declared applications and each once per application. */
static inline int wex_record_valid_declarations( const WCHAR *text, size_t text_len, struct wex_record_work *work )
{
    struct wex_record_field *apps = work->apps, *services = work->services, *service_apps = work->service_apps, fields[4];
    struct wex_record_fulltrust *fulltrust = work->fulltrust;
    struct wex_record_field *types = work->types, *type_apps = work->type_apps;
    struct wex_record_field *protocols = work->protocols, *protocol_apps = work->protocol_apps;
    size_t app_count = 0, service_count = 0, fulltrust_count = 0, type_count = 0, protocol_count = 0, i, j;
    const WCHAR *pos = text, *end = text + text_len;
    int ret;

    wex_record_next_line( &pos, end, fields );   /* the magic */
    wex_record_next_line( &pos, end, fields );   /* the root */
    while ((ret = wex_record_next_line( &pos, end, fields )) > 0)
    {
        if (wex_record_is_keyword( &fields[0], "app" ))
        {
            if (app_count == WEX_RECORD_APPS_MAX) return 0;
            for (i = 0; i < app_count; i++) if (wex_record_equal_field( &apps[i], &fields[1] )) return 0;
            apps[app_count++] = fields[1];
        }
        else if (wex_record_is_keyword( &fields[0], "appservice" ))
        {
            if (service_count == WEX_RECORD_SERVICES_MAX) return 0;
            for (i = 0; i < service_count; i++) if (wex_record_equal_field( &services[i], &fields[2] )) return 0;
            service_apps[service_count] = fields[1];
            services[service_count++] = fields[2];
        }
        else if (wex_record_is_keyword( &fields[0], "x-filetype" ))
        {
            if (type_count == WEX_RECORD_FILE_TYPES_MAX) return 0;
            for (i = 0; i < type_count; i++)
                if (wex_record_equal_field( &types[i], &fields[3] ) && wex_record_equal_field( &type_apps[i], &fields[1] )) return 0;
            type_apps[type_count] = fields[1];
            types[type_count++] = fields[3];
        }
        else if (wex_record_is_keyword( &fields[0], "x-protocol" ))
        {
            if (protocol_count == WEX_RECORD_PROTOCOLS_MAX) return 0;
            for (i = 0; i < protocol_count; i++)
                if (wex_record_equal_field( &protocols[i], &fields[2] ) && wex_record_equal_field( &protocol_apps[i], &fields[1] )) return 0;
            protocol_apps[protocol_count] = fields[1];
            protocols[protocol_count++] = fields[2];
        }
        else if (wex_record_is_keyword( &fields[0], "fulltrust" ))
        {
            struct wex_record_fulltrust *decl;

            if (fulltrust_count == WEX_RECORD_FULLTRUST_MAX) return 0;
            decl = &fulltrust[fulltrust_count++];
            decl->app_id = fields[1];
            decl->exe = fields[2];
            decl->group.str = ret == 4 ? fields[3].str : NULL;
            decl->group.len = 0;
            /* the group id ends at the '=' that wex_record_valid_parameter_group found when the line was checked:
             * this runs only on a record whose lines wex_record_check has already passed */
            if (ret == 4) while (fields[3].str[decl->group.len] != '=') decl->group.len++;
        }
    }

    for (i = 0; i < service_count; i++)
    {
        for (j = 0; j < app_count; j++) if (wex_record_equal_field( &service_apps[i], &apps[j] )) break;
        if (j == app_count) return 0;
    }
    for (i = 0; i < type_count; i++)
    {
        for (j = 0; j < app_count; j++) if (wex_record_equal_field( &type_apps[i], &apps[j] )) break;
        if (j == app_count) return 0;
    }
    for (i = 0; i < protocol_count; i++)
    {
        for (j = 0; j < app_count; j++) if (wex_record_equal_field( &protocol_apps[i], &apps[j] )) break;
        if (j == app_count) return 0;
    }
    for (i = 0; i < fulltrust_count; i++)
    {
        for (j = 0; j < app_count; j++) if (wex_record_equal_field( &fulltrust[i].app_id, &apps[j] )) break;
        if (j == app_count) return 0;
        for (j = 0; j < i; j++)
        {
            if (!wex_record_equal_field( &fulltrust[i].app_id, &fulltrust[j].app_id )) continue;
            if (!wex_record_equal_field( &fulltrust[i].exe, &fulltrust[j].exe )) return 0;
            if (wex_record_equal_field( &fulltrust[i].group, &fulltrust[j].group )) return 0;   /* also two defaults */
        }
    }
    return 1;
}

/* A whole record of the package full_name: the magic line, the root line (*root, and *root_rel after "C:\"),
 * every further line's form, then the declarations' agreement. 1 when the record is good, 0 when it is corrupt. */
static inline int wex_record_check_with( const WCHAR *text, size_t text_len, const struct wex_record_field *full_name,
                                         struct wex_record_field *root, struct wex_record_field *root_rel,
                                         struct wex_record_work *work )
{
    const WCHAR *pos = text, *end = text + text_len;
    struct wex_record_field fields[4];
    int ret;

    if (wex_record_next_line( &pos, end, fields ) != 1 ||
        !wex_record_equal_ascii( fields[0].str, fields[0].len, WEX_RECORD_MAGIC, sizeof(WEX_RECORD_MAGIC) - 1 ))
        return 0;
    if (wex_record_next_line( &pos, end, fields ) != 2 || !wex_record_is_keyword( &fields[0], "root" )) return 0;
    *root = fields[1];
    if (!wex_record_valid_root( root, full_name, root_rel )) return 0;
    while ((ret = wex_record_next_line( &pos, end, fields )))
        if (ret < 0 || !wex_record_valid_line( fields, ret )) return 0;
    return wex_record_valid_replaces( text, text_len, full_name ) && wex_record_valid_declarations( text, text_len, work );
}

/* the same with the working memory on the stack */
static inline int wex_record_check( const WCHAR *text, size_t text_len, const struct wex_record_field *full_name,
                                    struct wex_record_field *root, struct wex_record_field *root_rel )
{
    struct wex_record_work work;

    return wex_record_check_with( text, text_len, full_name, root, root_rel, &work );
}

#endif /* __WINE_WEX_APPX_RECORD_H */
