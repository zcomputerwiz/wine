/*
 * Wine private named pipe controls
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef __WINE_PIPE_H
#define __WINE_PIPE_H

#include "winioctl.h"

/* Returns a 32-bit, query-only identification token handle for the client
 * recorded when it opened the connection. The pipe server owns the handle. */
#define FSCTL_WINE_PIPE_GET_CLIENT_TOKEN \
    CTL_CODE(FILE_DEVICE_NAMED_PIPE, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#endif
