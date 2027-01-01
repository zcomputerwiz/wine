/*
 * The list of system fonts for processes that may not read the registry
 *
 * On Windows every process has the list from the font cache service. Here a process reads it from the registry, which a sandbox
 * that has taken all rights from its process (Firefox's pages) does not let it do. So each process that can read the registry
 * leaves the list in a section of its session, and the others take it from there. The section has no access list, because nothing
 * else lets such a process in; its label keeps them from writing.
 *
 * Copyright 2027 WineExplorer Desktop Environment Project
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"

#include "dwrite_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(dwrite);

#define FONT_LIST_SIZE 0x100000

struct font_list
{
    LONG sequence;      /* odd while the list is written */
    UINT32 length;      /* of the text, in characters */
    FILETIME timestamp; /* of the registry key */
    WCHAR text[1];      /* paths and an empty string, then font_replacements() */
};

static struct font_list *map_font_list(BOOL write)
{
    static struct font_list *list;
    DECLSPEC_ALIGN(8) char label_buffer[sizeof(ACL) + sizeof(SYSTEM_MANDATORY_LABEL_ACE) + SECURITY_MAX_SID_SIZE];
    SID medium = {SID_REVISION, 1, {SECURITY_MANDATORY_LABEL_AUTHORITY}, {SECURITY_MANDATORY_MEDIUM_RID}};
    ACL *label = (ACL *)label_buffer;
    LARGE_INTEGER size = {.QuadPart = FONT_LIST_SIZE};
    OBJECT_ATTRIBUTES attr;
    SECURITY_DESCRIPTOR sd;
    UNICODE_STRING name;
    SIZE_T view_size = 0;
    WCHAR buffer[64];
    void *view = NULL;
    NTSTATUS status;
    HANDLE section;

    if (list) return list;

    swprintf(buffer, ARRAY_SIZE(buffer), L"\\Sessions\\%u\\BaseNamedObjects\\__wine_dwrite_fonts",
            NtCurrentTeb()->Peb->SessionId);
    RtlInitUnicodeString(&name, buffer);
    InitializeObjectAttributes(&attr, &name, OBJ_CASE_INSENSITIVE, 0, NULL);
    if (write)
    {
        if (!InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)
                || !SetSecurityDescriptorDacl(&sd, TRUE, NULL, FALSE)
                || !InitializeAcl(label, sizeof(label_buffer), ACL_REVISION)
                || !AddMandatoryAce(label, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, &medium)
                || !SetSecurityDescriptorSacl(&sd, TRUE, label, FALSE))
            return NULL;
        attr.Attributes |= OBJ_OPENIF;
        attr.SecurityDescriptor = &sd;
        status = NtCreateSection(&section, SECTION_MAP_READ | SECTION_MAP_WRITE, &attr, &size, PAGE_READWRITE, SEC_COMMIT, 0);
    }
    else status = NtOpenSection(&section, SECTION_MAP_READ, &attr);
    if (status < 0)
    {
        WARN("No shared font list, status %#lx.\n", status);
        return NULL;
    }
    status = NtMapViewOfSection(section, GetCurrentProcess(), &view, 0, 0, NULL, &view_size, ViewUnmap, 0,
            write ? PAGE_READWRITE : PAGE_READONLY);
    if (status < 0 || view_size < FONT_LIST_SIZE)
    {
        if (status >= 0) NtUnmapViewOfSection(GetCurrentProcess(), view);
        NtClose(section);
        return NULL;
    }
    /* The handle stays open: it keeps the name. */
    if (InterlockedCompareExchangePointer((void **)&list, view, NULL))
    {
        NtUnmapViewOfSection(GetCurrentProcess(), view);
        NtClose(section);
    }
    return list;
}

void publish_font_list(WCHAR * const *paths, unsigned int count, const FILETIME *timestamp)
{
    size_t length = 1, replacements_length;
    WCHAR *replacements, *ptr;
    struct font_list *list;
    unsigned int i;
    LONG sequence;

    if (!(list = map_font_list(TRUE))) return;
    if (!(replacements = font_replacements(&replacements_length))) return;
    for (i = 0; i < count; ++i) length += wcslen(paths[i]) + 1;
    length += replacements_length;

    sequence = ReadAcquire(&list->sequence);
    if (length * sizeof(WCHAR) > FONT_LIST_SIZE - offsetof(struct font_list, text))
        WARN("%Iu characters do not fit.\n", length);
    else if (!(sequence & 1) && CompareFileTime(timestamp, &list->timestamp) > 0
            && InterlockedCompareExchange(&list->sequence, sequence + 1, sequence) == sequence)
    {
        for (i = 0, ptr = list->text; i < count; ptr += wcslen(paths[i++]) + 1) wcscpy(ptr, paths[i]);
        *ptr++ = 0;
        memcpy(ptr, replacements, replacements_length * sizeof(WCHAR));
        list->length = length;
        list->timestamp = *timestamp;
        InterlockedIncrement(&list->sequence);
    }
    free(replacements);
}

/* A copy of the list, which ends with three zeros whatever was in the section; the caller frees it. */
WCHAR *read_font_list(FILETIME *timestamp)
{
    struct font_list *list = map_font_list(FALSE);
    unsigned int attempt;
    WCHAR *text = NULL;
    UINT32 length;
    LONG sequence;

    for (attempt = 0; list && attempt < 100; ++attempt)
    {
        if (!((sequence = ReadAcquire(&list->sequence)) & 1))
        {
            length = min(*(volatile UINT32 *)&list->length, (FONT_LIST_SIZE - offsetof(struct font_list, text)) / sizeof(WCHAR));
            if (!length || !(text = malloc((length + 3) * sizeof(WCHAR)))) return NULL;
            memcpy(text, list->text, length * sizeof(WCHAR));
            memset(text + length, 0, 3 * sizeof(WCHAR));
            *timestamp = list->timestamp;
            MemoryBarrier();
            if (ReadAcquire(&list->sequence) == sequence) return text;
            free(text);
        }
        Sleep(1);
    }
    return NULL;
}
