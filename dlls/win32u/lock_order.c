/*
 * The order in which the locks of windows and their surfaces are taken
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

#if 0
#pragma makedep unix
#endif

#include <pthread.h>

#include "ntstatus.h"
#include "win32u_private.h"
#include "wine/debug.h"

/* A deadlock needs two threads at the wrong moment, the two orders that make it possible need only be used once, by anybody. With
 * WINEDEBUG=trace+lockorder each thread knows what it holds, and the process which lock was taken with which one held. The first
 * time that two kinds of locks are taken in both orders, also by way of others, that is reported with the functions. A lock that is
 * held where none may be, before a message is sent or waited for, is reported as well: a fault in win32u or a driver ends the call
 * for the program, and what it had locked stays so. */

WINE_DEFAULT_DEBUG_CHANNEL(lockorder);

static const char *const lock_names[WINE_LOCK_COUNT] =
{
    "the user lock", "the client surfaces' lock", "the window surfaces' list lock", "a window surface's lock", "the driver's window lock",
    "the driver's layers' lock"
};

static __thread struct
{
    unsigned int count;
    const char *func;
} held_locks[WINE_LOCK_COUNT];

static pthread_mutex_t order_mutex = PTHREAD_MUTEX_INITIALIZER;
static unsigned int taken_after[WINE_LOCK_COUNT];   /* a bit for each lock that was taken with this one held */
static const char *order_funcs[WINE_LOCK_COUNT][WINE_LOCK_COUNT][2];

/* the first step from one lock to the other in the orders seen so far, or -1 */
static int find_order( unsigned int from, unsigned int to )
{
    unsigned int reach[WINE_LOCK_COUNT], i, j;

    memcpy( reach, taken_after, sizeof(reach) );
    for (j = 0; j < WINE_LOCK_COUNT; j++)
        for (i = 0; i < WINE_LOCK_COUNT; i++) if (reach[i] & (1u << j)) reach[i] |= reach[j];
    if (!(reach[from] & (1u << to))) return -1;
    if (taken_after[from] & (1u << to)) return to;
    for (i = 0; i < WINE_LOCK_COUNT; i++) if (i != from && (taken_after[from] & (1u << i)) && (reach[i] & (1u << to))) return i;
    return -1;
}

/* before the lock is waited for, which may be for good */
void lock_order_acquire( enum wine_lock_kind lock, const char *func )
{
    unsigned int i;
    int step;

    if (!TRACE_ON(lockorder)) return;
    if (held_locks[lock].count++)
    {
        /* not recursive: it waits for itself, or a fault left it locked */
        if (lock == WINE_LOCK_CLIENT_SURFACES || lock == WINE_LOCK_SURFACE_LIST)
            ERR( "%s takes %s again, which the thread has already (by %s)\n", func, lock_names[lock], held_locks[lock].func );
        return;
    }
    held_locks[lock].func = func;
    for (i = 0; i < WINE_LOCK_COUNT; i++)
    {
        if (i == lock || !held_locks[i].count || (ReadNoFence( (LONG *)&taken_after[i] ) & (1u << lock))) continue;
        pthread_mutex_lock( &order_mutex );
        if ((step = find_order( lock, i )) >= 0)
            ERR( "%s takes %s with %s held (by %s), but %s was taken with %s held (%s, by %s)\n", func, lock_names[lock],
                 lock_names[i], held_locks[i].func, lock_names[step], lock_names[lock], order_funcs[lock][step][0],
                 order_funcs[lock][step][1] );
        else TRACE( "%s takes %s with %s held (by %s)\n", func, lock_names[lock], lock_names[i], held_locks[i].func );
        order_funcs[i][lock][0] = func;
        order_funcs[i][lock][1] = held_locks[i].func;
        taken_after[i] |= 1u << lock;
        pthread_mutex_unlock( &order_mutex );
    }
}

void lock_order_release( enum wine_lock_kind lock )
{
    if (held_locks[lock].count) held_locks[lock].count--;
}

/* a message is sent or waited for: the thread may run anything, or nothing for long */
void lock_order_check_none( const char *func )
{
    static LONG reported[WINE_LOCK_COUNT];
    unsigned int i;

    if (!TRACE_ON(lockorder)) return;
    for (i = 0; i < WINE_LOCK_COUNT; i++)
        if (held_locks[i].count && !InterlockedExchange( &reported[i], 1 ))
            ERR( "%s is entered with %s held (by %s, %u times)\n", func, lock_names[i], held_locks[i].func, held_locks[i].count );
}
