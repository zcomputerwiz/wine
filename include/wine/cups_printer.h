/*
 * Shared CUPS printer status definitions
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

#ifndef __WINE_CUPS_PRINTER_H
#define __WINE_CUPS_PRINTER_H

/* Caller must set `size` to sizeof(struct cups_printer_status_info) (or the
 * prefix size it allocated) before calling __wine_cups_get_printer_status().
 * The callee will never write more than `size` bytes. */
struct cups_printer_status_info
{
    unsigned int size;
    int exists;
    int is_default;
    int is_paused;
    int accepting_jobs;
    int pstate;
    unsigned int queued_jobs;
    WCHAR name[256];
    WCHAR comment[256];
    WCHAR location[256];
    WCHAR model[256];
    WCHAR device_uri[512];
    WCHAR state_reasons[256];
};

#endif /* __WINE_CUPS_PRINTER_H */
