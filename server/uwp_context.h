/*
 * Package context of a token (WineExplorer UWP compatibility)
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

#ifndef __WINE_SERVER_UWP_CONTEXT_H
#define __WINE_SERVER_UWP_CONTEXT_H

#include "object.h"

struct fd;

/* the largest catalog record is WEX_RECORD_MAX_BYTES (wine/wex_appx_record.h), the one cap of every reader */
/* the largest class table of a context (the classes of the package and of its dependencies), in bytes */
#define UWP_CLASSES_MAX_BYTES (1024 * 1024)
/* the dependencies of a package whose classes are taken */
#define UWP_MAX_DEPENDENCIES 16

/*
 * An immutable package context. The server builds it from a record of the
 * package catalog of its own prefix, never from strings a client supplies: the
 * client names an application (family name and application id) and everything
 * else comes from the record. The context remembers the device and inode of
 * the application's executable, so that the first process started with it can
 * be checked against the file it actually maps.
 *
 * The catalog is the directory "appx-catalog" of the prefix. A package
 * PackageFullName is published by the record file "PackageFullName.wexappx"
 * in it. A record is UTF-16LE text limited to printable ASCII, with lines
 * ending in a line feed and fields separated by a tab:
 *
 *   WEXAPPX 1
 *   root <tab> package directory: a path on drive C: ending in PackageFullName
 *   app <tab> ApplicationId <tab> relative path of the executable [<tab> entry point]
 *   class <tab> ActivatableClassId <tab> relative path of the in-process server
 *
 *   dependency <tab> PackageFullName of a package this one depends on (a framework package)
 *   appservice <tab> ApplicationId <tab> app service name [<tab> entry point of a background task]
 *   fulltrust <tab> ApplicationId <tab> relative path of the executable [<tab> GroupId=Parameters]
 *   x-replaces <tab> PackageFullName of the version whose place this package takes
 *
 * "appservice" lines are information for the app-service broker; the server checks their form and does not use
 * them. A "fulltrust" line is the executable of an application's full-trust process, bound by the context of a
 * full-trust token (TOKEN_PACKAGE_FULLTRUST); its parameters are the broker's. Only wexappx writes records, and it
 * writes "fulltrust" lines only for a package that declares the runFullTrust capability (MakeAppx refuses the
 * extension without it), so a "fulltrust" line also stands for that capability. A line whose keyword starts with "x-" is reserved for later
 * additions and ignored, so that a new kind of line can be written before every reader knows it; a reader that later
 * gives such a keyword a meaning checks it as strictly as any other. Any other unknown keyword makes the record
 * corrupt.
 *
 * A family has one registered package. When there are more, the one counts whose place no other one takes
 * (wex_record_pick: an update that was cut off before the old version was gone); if that is not one, a start fails with
 * STATUS_OBJECT_NAME_COLLISION, and so with more than WEX_RECORD_VERSIONS_MAX. A package that is only staged has a record
 * "PackageFullName.wexstaged", which the server does not look at: such a package cannot be started.
 *
 * The grammar is checked by include/wine/wex_appx_record.h, which the app-service broker uses too.
 *
 * The lines must agree with each other, or the record is corrupt:
 * - application ids and app service names are unique in the package, compared ignoring case (as on Windows);
 * - an "appservice" or "fulltrust" line names an application of an "app" line;
 * - the "fulltrust" lines of one application name one executable, with at most one line without a group and
 *   unique group ids;
 * - at most 100 applications (the manifest schema's limit), 256 app services and 256 full-trust lines.
 * A relative path never has a DOS device name (CON, PRN, AUX, NUL, COM1-9, LPT1-9, CONIN$, CONOUT$) as a component,
 * with or without an extension.
 *
 * The class table of a context holds the classes of the package, then those of its dependencies: the "class" lines
 * of the dependencies' own records (frameworks only), each with the path made absolute (the dependency's directory
 * and the relative path). A class the package declares itself is never taken from a dependency, a dependency that is
 * missing, malformed or would make the table too large is left out, and the first dependency that declares a class
 * wins.
 *
 * Paths use backslashes; the relative ones stay inside the package directory.
 * The package directory is in the user's profile for a per-user package
 * (Program Files belongs to the machine and is not writable by a standard
 * user).
 */
struct uwp_context;

/* the sizes, in bytes, of the strings of a context, in the order they are stored */
struct uwp_context_sizes
{
    data_size_t full_name;    /* package full name */
    data_size_t family_name;  /* package family name */
    data_size_t app_id;       /* application id */
    data_size_t root;         /* DOS path of the package directory */
    data_size_t executable;   /* executable, relative to the package directory */
    data_size_t entry_point;  /* the EntryPoint of the application in the manifest, may be empty */
    data_size_t classes;      /* class table: class, NUL, path, NUL, ...; the path is relative to the package
                               * directory, or absolute (X:\...) for a class of a dependency */
};

/* build the context of an application ("FamilyName!ApplicationId") from the catalog; NULL with the error set. With
 * a group (not NULL; group_len 0 for the default group) the context of the application's full-trust process: the
 * application's identity, with the record's full-trust executable for that group as the executable. */
extern struct uwp_context *uwp_context_from_aumid( const WCHAR *aumid, data_size_t len, const WCHAR *group,
                                                   data_size_t group_len );
extern struct uwp_context *uwp_context_retain( struct uwp_context *ctx );
extern void uwp_context_release( struct uwp_context *ctx );
/* is this file the executable of the context's application? */
extern int uwp_context_is_executable( const struct uwp_context *ctx, struct fd *fd );
/* the strings of the context, back to back; returns their total size */
extern data_size_t uwp_context_get_data( const struct uwp_context *ctx, struct uwp_context_sizes *sizes,
                                         const void **data );

#endif  /* __WINE_SERVER_UWP_CONTEXT_H */
