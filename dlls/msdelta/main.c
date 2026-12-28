/*
 * Delta compression API (msdelta)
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

/* Applying a delta is not implemented: the calls fail, with Windows' error for a delta that cannot be used, so that
 * the caller can report it or fetch the whole file. As plain stubs they ended the thread that called them, and
 * Office's update waited for it for ever (WineExplorer B439). */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "msdelta.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(msdelta);

static BOOL unusable_delta(void)
{
    SetLastError( ERROR_INVALID_DATA );
    return FALSE;
}

BOOL WINAPI ApplyDeltaA( DELTA_FLAG_TYPE flags, const char *source, const char *delta, const char *target )
{
    FIXME( "%s, %s, %s, %s: stub\n", wine_dbgstr_longlong(flags), debugstr_a(source), debugstr_a(delta), debugstr_a(target) );
    return unusable_delta();
}

BOOL WINAPI ApplyDeltaW( DELTA_FLAG_TYPE flags, const WCHAR *source, const WCHAR *delta, const WCHAR *target )
{
    FIXME( "%s, %s, %s, %s: stub\n", wine_dbgstr_longlong(flags), debugstr_w(source), debugstr_w(delta), debugstr_w(target) );
    return unusable_delta();
}

BOOL WINAPI ApplyDeltaB( DELTA_FLAG_TYPE flags, DELTA_INPUT source, DELTA_INPUT delta, DELTA_OUTPUT *target )
{
    FIXME( "%s, %Iu bytes, %Iu bytes, %p: stub\n", wine_dbgstr_longlong(flags), source.uSize, delta.uSize, target );
    return unusable_delta();
}

BOOL WINAPI ApplyDeltaProvidedB( DELTA_FLAG_TYPE flags, DELTA_INPUT source, DELTA_INPUT delta, void *target, SIZE_T size )
{
    FIXME( "%s, %Iu bytes, %Iu bytes, %p, %Iu: stub\n", wine_dbgstr_longlong(flags), source.uSize, delta.uSize, target, size );
    return unusable_delta();
}

BOOL WINAPI GetDeltaInfoA( const char *delta, DELTA_HEADER_INFO *info )
{
    FIXME( "%s, %p: stub\n", debugstr_a(delta), info );
    return unusable_delta();
}

BOOL WINAPI GetDeltaInfoW( const WCHAR *delta, DELTA_HEADER_INFO *info )
{
    FIXME( "%s, %p: stub\n", debugstr_w(delta), info );
    return unusable_delta();
}

BOOL WINAPI GetDeltaInfoB( DELTA_INPUT delta, DELTA_HEADER_INFO *info )
{
    FIXME( "%Iu bytes, %p: stub\n", delta.uSize, info );
    return unusable_delta();
}

/* frees what a successful ApplyDeltaB or CreateDeltaB returned; neither returns anything yet */
BOOL WINAPI DeltaFree( void *memory )
{
    TRACE( "%p\n", memory );
    return HeapFree( GetProcessHeap(), 0, memory );
}
