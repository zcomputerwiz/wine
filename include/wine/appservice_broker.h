/*
 * The protocol of the app-service broker (appservicebroker.exe), the system role behind
 * Windows.ApplicationModel.AppService (WineExplorer docs/uwp/APP_SERVICES.md, §2 and §3)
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

#ifndef __WINE_WINE_APPSERVICE_BROKER_H
#define __WINE_WINE_APPSERVICE_BROKER_H

/*
 * One broker per user and session, never in session 0, on the message-mode pipe APPSERVICE_PIPE_PREFIX followed by
 * the user's SID and "-" and the session id in decimal. The pipe admits the user and AppContainers; the broker also
 * refuses a caller whose token user or session differs from its own. A client checks the pipe's server with
 * wex_pipe_server_is( pipe, L"appservicebroker.exe" ).
 *
 * Every pipe message is one struct appservice_header followed by hdr.size - sizeof(hdr) bytes of payload, at most
 * APPSERVICE_PIPE_MESSAGE in all. Who the sender is comes from the pipe (the caller binding), never from a message.
 *
 * Opening (client end):
 *   OPEN       payload: family name, then service name (UTF-16, no terminators; hdr.total = the family's length in
 *              bytes). The broker answers OPENED with hdr.status an AppServiceConnectionStatus and, on success,
 *              hdr.connection, the id of the new connection on this pipe.
 * Providing (the application that hosts the package's in-process services):
 *   HOST       no payload; the broker takes the application from the caller's token and accepts it only when that
 *              application hosts the package's in-process services. Answer: HOSTED with hdr.status 0 or an HRESULT;
 *              on success hdr.flags has APPSERVICE_HOSTED_BACKGROUND when the broker started this process itself for
 *              an open (a background start, phase 4). The process learns it only from here: the environment marker
 *              its start carries is a hint, never trusted.
 *   INCOMING   broker to provider: a new connection hdr.connection; payload: the service name as the caller wrote it,
 *              then the caller's package family name (empty for a desktop program; hdr.total = the name's length in
 *              bytes).
 *   ACCEPT     provider to broker: the activation of connection hdr.connection has reached the application (its
 *              BackgroundActivated is being raised; a XAML application's App exists), no payload. The broker answers
 *              the caller's OPEN only now: Success, or AppUnavailable when the provider's pipe goes (or it closes the
 *              connection) before it accepts. Windows answers an open once the activation reaches the application,
 *              before its handler runs; a provider whose App cannot be created never accepts.
 * Talking (both ends, per connection):
 *   DATA       one chunk of a message. FIRST on the first chunk, with hdr.total the message's whole length (at most
 *              APPSERVICE_MAX_MESSAGE); LAST on the last. RESPONSE marks the answer to the other end's message
 *              hdr.request_id, with hdr.status an AppServiceResponseStatus (its payload is empty unless the status is
 *              Success). The chunks of one message are contiguous within a connection; chunks of different
 *              connections may interleave.
 *   ACK        the receiver has consumed hdr.total more bytes of hdr.connection: the sender (the broker toward an end,
 *              an end toward the broker) may have at most APPSERVICE_WINDOW bytes unacknowledged per connection.
 *   CLOSE      an end closes the connection.
 *   CLOSED     broker to the other end: the connection is gone (hdr.status an AppServiceClosedStatus). A message
 *              whose last chunk had not arrived is dropped, never decoded.
 *
 * Full-trust processes (FullTrustProcessLauncher, phase 5):
 *   LAUNCH     payload: an application id of the caller's own package (empty: the caller's own application), then a
 *              parameter group id (empty: the default group; hdr.total = the application id's length in bytes). The
 *              package always comes from the caller's token; a desktop program is refused. The broker starts the
 *              application's full-trust executable of that group with the group's parameters as the record has them
 *              and answers LAUNCHED (hdr.request_id the LAUNCH's) with hdr.status 0 or an HRESULT: E_ACCESSDENIED for
 *              a caller without a package or with APPSERVICE_LAUNCHES_MAX launches in flight, 0x80070490 for an
 *              unknown application, 0x80080204 for an application without a full-trust process, E_INVALIDARG for
 *              an unknown group (group ids are compared exactly, application ids ignoring case).
 *
 * Activations of view applications (a link, wine/wex_activation.h; DESIGN_PROTOCOL_ACTIVATION.md):
 *   ACTIVATE   an ordinary, unelevated program asks for one: struct appservice_activation, the application's user model id, the
 *              text, in chunks (FIRST with hdr.total the whole length, at most APPSERVICE_ACTIVATION_MAX; LAST; all with the same
 *              hdr.request_id). One at a time per process. Answer: ACTIVATED (hdr.request_id the ACTIVATE's) with hdr.status 0 or
 *              an HRESULT and hdr.total the application's process id, once the application has taken it.
 *   LISTEN     no payload; the caller, a packaged application with a view, takes activations from now on. Answer: LISTENING with
 *              hdr.status 0 or an HRESULT; hdr.flags has APPSERVICE_LISTENING_STARTED when the broker started this process for
 *              an activation, which follows at once. The process learns it only from here: the environment marker of its start
 *              (APPSERVICE_ACTIVATION_VARIABLE) is a hint, never trusted.
 *   ACTIVATION broker to application: an activation, in chunks as ACTIVATE's, with the caller's package family (empty for a desktop
 *              program) in the place of the id; hdr.request_id names it.
 *   ACTIVATION_DONE  application to broker: the activation hdr.request_id has reached the application (hdr.status 0), or could
 *              not (an HRESULT).
 *
 * The payload of a message is opaque to the broker: the ends encode a ValueSet (wine/appservice_valueset.h) and
 * check every length against the bytes they actually received.
 */

#define APPSERVICE_PIPE_PREFIX      L"\\\\.\\pipe\\WexAppService-"
#define APPSERVICE_BROKER_IMAGE     L"appservicebroker.exe"
#define APPSERVICE_MAGIC            0x53415857  /* "WXAS" */
#define APPSERVICE_VERSION          1
#define APPSERVICE_PIPE_MESSAGE     (64 * 1024)
#define APPSERVICE_MAX_MESSAGE      (128 * 1024 * 1024)
#define APPSERVICE_WINDOW           (1024 * 1024)
#define APPSERVICE_NAME_MAX         255     /* a service name, in characters (the catalog's limit) */
#define APPSERVICE_FAMILY_MAX       127     /* a package family name, in characters */

enum appservice_kind
{
    APPSERVICE_HELLO = 1,   /* no payload; the answer is HELLO with status 0 */
    APPSERVICE_OPEN,
    APPSERVICE_OPENED,
    APPSERVICE_HOST,
    APPSERVICE_HOSTED,
    APPSERVICE_INCOMING,
    APPSERVICE_DATA,
    APPSERVICE_ACK,
    APPSERVICE_CLOSE,
    APPSERVICE_CLOSED,
    APPSERVICE_LAUNCH,
    APPSERVICE_LAUNCHED,
    APPSERVICE_ACCEPT,
    APPSERVICE_ACTIVATE,
    APPSERVICE_ACTIVATED,
    APPSERVICE_LISTEN,
    APPSERVICE_LISTENING,
    APPSERVICE_ACTIVATION,
    APPSERVICE_ACTIVATION_DONE,
};

struct appservice_activation
{
    UINT32 kind;            /* APPSERVICE_ACTIVATION_PROTOCOL */
    UINT32 id_len;          /* characters of the first string, not terminated */
    UINT32 text_len;        /* characters of the second */
    UINT32 reserved;        /* 0 */
};

#define APPSERVICE_ACTIVATION_PROTOCOL  4       /* ActivationKind_Protocol: the text is a link (wine/wex_link.h) */
#define APPSERVICE_ACTIVATION_ID_MAX    130     /* APPLICATION_USER_MODEL_ID_MAX_LENGTH */
#define APPSERVICE_ACTIVATION_MAX       (sizeof(struct appservice_activation) + (APPSERVICE_ACTIVATION_ID_MAX + 32767) * sizeof(WCHAR))

/* the longest parameter group id, in characters (the catalog's limit) */
#define APPSERVICE_GROUP_MAX        255
/* the full-trust launches one caller process may have in flight at once (LAUNCH) */
#define APPSERVICE_LAUNCHES_MAX     4

#define APPSERVICE_FLAG_FIRST       0x0001
#define APPSERVICE_FLAG_LAST        0x0002
#define APPSERVICE_FLAG_RESPONSE    0x0004

#define APPSERVICE_HOSTED_BACKGROUND    0x0001  /* HOSTED: a process the broker started for an open */

/* The environment marker of a background start (a hint: "ask the broker"); twinapi.appcore reads and removes it */
#define APPSERVICE_BACKGROUND_VARIABLE  L"WINE_APPSERVICE_BACKGROUND"

#define APPSERVICE_LISTENING_STARTED    0x0001  /* LISTENING: a process the broker started for an activation */
/* the environment marker of a start for an activation, a hint as well */
#define APPSERVICE_ACTIVATION_VARIABLE  L"WINE_APPSERVICE_ACTIVATION"

struct appservice_header
{
    UINT32 magic;
    UINT16 version;
    UINT16 kind;
    UINT32 size;            /* this pipe message, header included */
    UINT32 connection;
    UINT32 request_id;
    UINT32 status;
    UINT32 flags;
    UINT32 reserved;        /* 0 */
    UINT64 total;
};

/* Windows.ApplicationModel.AppService.AppServiceConnectionStatus */
#define APPSERVICE_STATUS_SUCCESS                   0
#define APPSERVICE_STATUS_APP_NOT_INSTALLED         1
#define APPSERVICE_STATUS_APP_UNAVAILABLE           2
#define APPSERVICE_STATUS_APP_SERVICE_UNAVAILABLE   3
#define APPSERVICE_STATUS_UNKNOWN                   4

/* AppServiceResponseStatus */
#define APPSERVICE_RESPONSE_SUCCESS                 0
#define APPSERVICE_RESPONSE_FAILURE                 1
#define APPSERVICE_RESPONSE_RESOURCE_LIMITS         2
#define APPSERVICE_RESPONSE_UNKNOWN                 3
#define APPSERVICE_RESPONSE_MESSAGE_TOO_LARGE       5

/* AppServiceClosedStatus */
#define APPSERVICE_CLOSED_COMPLETED                 0
#define APPSERVICE_CLOSED_CANCELED                  1
#define APPSERVICE_CLOSED_RESOURCE_LIMITS           2
#define APPSERVICE_CLOSED_UNKNOWN                   3

#endif /* __WINE_WINE_APPSERVICE_BROKER_H */
