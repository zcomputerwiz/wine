/*
 * CUPS functions
 *
 * Copyright 2021 Huw Davies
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

#include "config.h"

#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#ifdef HAVE_CUPS_CUPS_H
#include <cups/cups.h>
#endif
#ifdef HAVE_CUPS_PPD_H
#include <cups/ppd.h>
#endif

#ifdef __APPLE__
#define GetCurrentProcess GetCurrentProcess_Mac
#define GetCurrentThread GetCurrentThread_Mac
#define GetProcessInformation GetProcessInformation_Mac
#define LoadResource LoadResource_Mac
#define Polygon Polygon_Mac
#include <ApplicationServices/ApplicationServices.h>
#undef GetCurrentProcess
#undef GetCurrentThread
#undef GetProcessInformation
#undef LoadResource
#undef Polygon
#endif

#include "ntstatus.h"
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "winuser.h"
#include "winerror.h"
#include "winreg.h"
#include "wingdi.h"
#include "winspool.h"
#include "ddk/winsplp.h"
#include "wine/debug.h"
#include "wine/unixlib.h"

#include "wspool.h"

WINE_DEFAULT_DEBUG_CHANNEL(winspool);

#ifdef SONAME_LIBCUPS

static void *libcups_handle;

#define CUPS_FUNCS \
    DO_FUNC(cupsFreeDests); \
    DO_FUNC(cupsGetDests); \
    DO_FUNC(cupsGetOption);
#define CUPS_OPT_FUNCS \
    DO_FUNC(cupsGetPPD); \
    DO_FUNC(cupsGetPPD3); \
    DO_FUNC(cupsGetJobs); \
    DO_FUNC(cupsGetJobs2); \
    DO_FUNC(cupsFreeJobs); \
    DO_FUNC(cupsLastError); \
    DO_FUNC(cupsLastErrorString); \
    DO_FUNC(cupsDoRequest); \
    DO_FUNC(cupsUser); \
    DO_FUNC(cupsEnumDests); \
    DO_FUNC(cupsGetDests2); \
    DO_FUNC(cupsSetDests); \
    DO_FUNC(cupsSetDests2); \
    DO_FUNC(cupsGetNamedDest); \
    DO_FUNC(cupsServer); \
    DO_FUNC(cupsEncryption); \
    DO_FUNC(ippPort); \
    DO_FUNC(httpConnect2); \
    DO_FUNC(httpClose); \
    DO_FUNC(httpSetTimeout); \
    DO_FUNC(ippNewRequest); \
    DO_FUNC(ippDelete); \
    DO_FUNC(ippAddString); \
    DO_FUNC(ippAddBoolean); \
    DO_FUNC(ippFindAttribute); \
    DO_FUNC(ippGetCount); \
    DO_FUNC(ippGetString); \
    DO_FUNC(ippGetInteger); \
    DO_FUNC(ippGetBoolean); \
    DO_FUNC(ippGetStatusCode);

#define DO_FUNC(f) static typeof(f) *p##f
CUPS_FUNCS;
#undef DO_FUNC
static const char *  (*pcupsGetPPD)(const char *);
static http_status_t (*pcupsGetPPD3)(http_t *, const char *, time_t *, char *, size_t);
static int           (*pcupsGetJobs)(cups_job_t **, const char *, int, int);
static int           (*pcupsGetJobs2)(http_t *, cups_job_t **, const char *, int, int);
static void          (*pcupsFreeJobs)(int, cups_job_t *);
static ipp_status_t  (*pcupsLastError)(void);
static const char *  (*pcupsLastErrorString)(void);
static ipp_t *       (*pcupsDoRequest)(http_t *, ipp_t *, const char *);
static const char *  (*pcupsUser)(void);
static int           (*pcupsEnumDests)(unsigned int, int, int *, cups_ptype_t, cups_ptype_t,
                                       int (*)(void *, unsigned int, cups_dest_t *), void *);
static int           (*pcupsGetDests2)(http_t *, cups_dest_t **);
static void          (*pcupsSetDests)(int, cups_dest_t *);
static int           (*pcupsSetDests2)(http_t *, int, cups_dest_t *);
static cups_dest_t * (*pcupsGetNamedDest)(http_t *, const char *, const char *);
static const char *  (*pcupsServer)(void);
static http_encryption_t (*pcupsEncryption)(void);
static int           (*pippPort)(void);
static http_t *      (*phttpConnect2)(const char *, int, void *, int, http_encryption_t, int, int, int *);
static void          (*phttpClose)(http_t *);
static void          (*phttpSetTimeout)(http_t *, double, int (*)(http_t *, void *), void *);
static ipp_t *       (*pippNewRequest)(ipp_op_t);
static void          (*pippDelete)(ipp_t *);
static ipp_attribute_t *(*pippAddString)(ipp_t *, ipp_tag_t, ipp_tag_t, const char *, const char *, const char *);
static ipp_attribute_t *(*pippAddBoolean)(ipp_t *, ipp_tag_t, const char *, char);
static ipp_attribute_t *(*pippFindAttribute)(ipp_t *, const char *, ipp_tag_t);
static int           (*pippGetCount)(ipp_attribute_t *);
static const char *  (*pippGetString)(ipp_attribute_t *, int, const char **);
static int           (*pippGetInteger)(ipp_attribute_t *, int);
static int           (*pippGetBoolean)(ipp_attribute_t *, int);
static ipp_status_t  (*pippGetStatusCode)(ipp_t *);

/* Numeric IPP status and operation constants per RFC 8011 and CUPS spec */
#define WINE_IPP_STATUS_OK                  0x0000
#define WINE_IPP_STATUS_OK_EVENTS_COMPLETE  0x0007
#define WINE_IPP_STATUS_BAD_REQUEST         0x0400
#define WINE_IPP_STATUS_FORBIDDEN           0x0401
#define WINE_IPP_STATUS_NOT_AUTHORIZED      0x0403
#define WINE_IPP_STATUS_NOT_FOUND           0x0406

#define WINE_IPP_OP_CANCEL_JOB              0x0008
#define WINE_IPP_OP_GET_PRINTER_ATTRIBUTES  0x000b
#define WINE_IPP_OP_HOLD_JOB                0x000c
#define WINE_IPP_OP_RELEASE_JOB             0x000d
#define WINE_IPP_OP_RESTART_JOB             0x000e
#define WINE_IPP_OP_PAUSE_PRINTER           0x0010
#define WINE_IPP_OP_RESUME_PRINTER          0x0011
#define WINE_IPP_OP_PURGE_JOBS              0x0012
#define WINE_IPP_OP_CUPS_ADD_MODIFY_PRINTER 0x4003
#define WINE_IPP_OP_CUPS_DELETE_PRINTER     0x4004

#endif /* SONAME_LIBCUPS */

static NTSTATUS process_attach( void *args )
{
#ifdef SONAME_LIBCUPS
    libcups_handle = dlopen( SONAME_LIBCUPS, RTLD_NOW );
    TRACE( "%p: %s loaded\n", libcups_handle, SONAME_LIBCUPS );
    if (!libcups_handle) return STATUS_DLL_NOT_FOUND;

#define DO_FUNC(x) \
    p##x = dlsym( libcups_handle, #x ); \
    if (!p##x) \
    { \
        ERR( "failed to load symbol %s\n", #x ); \
        libcups_handle = NULL; \
        return STATUS_ENTRYPOINT_NOT_FOUND; \
    }
    CUPS_FUNCS;
#undef DO_FUNC
#define DO_FUNC(x) p##x = dlsym( libcups_handle, #x )
    CUPS_OPT_FUNCS;
#undef DO_FUNC
    return STATUS_SUCCESS;
#else /* SONAME_LIBCUPS */
    return STATUS_NOT_SUPPORTED;
#endif /* SONAME_LIBCUPS */
}


#ifdef SONAME_LIBCUPS
static WCHAR *cups_get_optionW( const char *opt_name, int num_options, cups_option_t *options )
{
    const char *value;
    WCHAR *ret;
    int len;

    value = pcupsGetOption( opt_name, num_options, options );
    if (!value) return NULL;

    len = strlen( value ) + 1;
    ret = malloc( len * sizeof(WCHAR) );
    if (ret) ntdll_umbstowcs( value, len, ret, len );

    return ret;
}

static cups_ptype_t cups_get_printer_type( const cups_dest_t *dest )
{
    const char *value;
    cups_ptype_t ret;
    char *end;

    value = pcupsGetOption( "printer-type", dest->num_options, dest->options );
    if (!value) return 0;
    ret = (cups_ptype_t)strtoul( value, &end, 10 );
    if (*end) ret = 0;
    return ret;
}

#define WINE_CUPS_CONNECT_TIMEOUT_MS 3000
#define WINE_CUPS_READ_TIMEOUT_SEC   5.0
#define WINE_CUPS_WRITE_TIMEOUT_SEC  60.0

static BOOL cups_server_reachable( void )
{
    if (pcupsServer)
    {
        const char *srv = pcupsServer();
        /* Fail immediately when the configured local unix socket does not exist. */
        if (srv && srv[0] == '/' && access( srv, F_OK ) != 0)
            return FALSE;
    }
    return TRUE;
}

/* Open a bounded HTTP/IPP connection to the configured CUPS server.
 * Returns FALSE if the server is unreachable or the connect attempt timed out/failed.
 * *out_http may stay CUPS_HTTP_DEFAULT only when libcups lacks httpConnect2/httpSetTimeout. */
static BOOL cups_connect( http_t **out_http, BOOL *need_close, double io_timeout_sec )
{
    *out_http = CUPS_HTTP_DEFAULT;
    *need_close = FALSE;
    if (!cups_server_reachable()) return FALSE;

    if (phttpConnect2 && phttpSetTimeout && phttpClose && pippPort && pcupsServer)
    {
        const char *srv = pcupsServer();
        http_t *http;

        if (!srv || !srv[0]) return FALSE;
        http = phttpConnect2( srv, pippPort(), NULL, 0 /* AF_UNSPEC */,
                              pcupsEncryption ? pcupsEncryption() : (http_encryption_t)0,
                              1 /* blocking */, WINE_CUPS_CONNECT_TIMEOUT_MS, NULL );
        if (!http) return FALSE;
        phttpSetTimeout( http, io_timeout_sec, NULL, NULL );
        *out_http = http;
        *need_close = TRUE;
    }
    return TRUE;
}

static BOOL cups_is_scanner( cups_dest_t *dest )
{
    return cups_get_printer_type( dest ) & 0x2000000 /* CUPS_PRINTER_SCANNER */;
}

/* Exclude only dynamically discovered or temporary queues.
 * Do not test CUPS_PRINTER_REMOTE (0x0002): a permanent queue explicitly
 * configured to point at another CUPS server also sets CUPS_PRINTER_REMOTE. */
static BOOL cups_is_discovered( const cups_dest_t *dest )
{
    const char *val;
    cups_ptype_t ptype = cups_get_printer_type( dest );

    if (ptype & 0x1000000 /* CUPS_PRINTER_DISCOVERED */)
        return TRUE;
    val = pcupsGetOption( "printer-is-temporary", dest->num_options, dest->options );
    if (val && (!strcmp( val, "true" ) || !strcmp( val, "1" )))
        return TRUE;
    return FALSE;
}

static BOOL copy_file( const char *src, const char *dst )
{
    int fds[2] = { -1, -1 }, num;
    char buf[1024];
    BOOL ret = FALSE;

    fds[0] = open( src, O_RDONLY );
    fds[1] = open( dst, O_CREAT | O_TRUNC | O_WRONLY, 0666 );
    if (fds[0] == -1 || fds[1] == -1) goto fail;

    while ((num = read( fds[0], buf, sizeof(buf) )) != 0)
    {
        if (num == -1) goto fail;
        if (write( fds[1], buf, num ) != num) goto fail;
    }
    ret = TRUE;

fail:
    if (fds[1] != -1) close( fds[1] );
    if (fds[0] != -1) close( fds[0] );
    return ret;
}

static http_status_t cupsGetPPD3_wrapper( http_t *http, const char *name, time_t *modtime,
                                          char *buffer, size_t bufsize )
{
    const char *ppd;

    if (pcupsGetPPD3) return pcupsGetPPD3( http, name, modtime, buffer, bufsize );
    if (!pcupsGetPPD) return HTTP_NOT_FOUND;

    TRACE( "No cupsGetPPD3 implementation, so calling cupsGetPPD\n" );

    *modtime = 0;
    ppd = pcupsGetPPD( name );

    TRACE( "cupsGetPPD returns %s\n", debugstr_a(ppd) );

    if (!ppd) return HTTP_NOT_FOUND;

    if (rename( ppd, buffer ) == -1)
    {
        BOOL res = copy_file( ppd, buffer );
        unlink( ppd );
        if (!res) return HTTP_NOT_FOUND;
    }
    return HTTP_OK;
}
#endif /* SONAME_LIBCUPS */

static NTSTATUS enum_printers( void *args )
{
    const struct enum_printers_params *params = args;
#ifdef SONAME_LIBCUPS
    int num;
    unsigned int i, name_len, comment_len, location_len, needed;
    WCHAR *comment, *location, *ptr;
    struct printer_info *info;
    http_t *http = CUPS_HTTP_DEFAULT;
    BOOL need_close = FALSE;
    cups_dest_t *dests = NULL;

    *params->num = 0;
    if (!pcupsGetDests) return STATUS_NOT_SUPPORTED;
    if (!cups_connect( &http, &need_close, WINE_CUPS_READ_TIMEOUT_SEC ))
        return STATUS_DEVICE_UNREACHABLE;

    num = pcupsGetDests2 ? pcupsGetDests2( http, &dests ) : pcupsGetDests( &dests );
    if (num <= 0)
    {
        int err = pcupsLastError ? (int)pcupsLastError() : WINE_IPP_STATUS_OK;
        if (dests) pcupsFreeDests( 0, dests );
        if (need_close) phttpClose( http );
        /* Treat I/O timeout / server errors as unreachable so callers do not prune entries.
         * IPP_STATUS_ERROR_NOT_FOUND (0x0406) means the server answered with zero queues. */
        if (err >= WINE_IPP_STATUS_BAD_REQUEST && err != WINE_IPP_STATUS_NOT_FOUND)
            return STATUS_DEVICE_UNREACHABLE;
        return STATUS_SUCCESS;
    }

    for (i = 0; i < (unsigned int)num; i++)
    {
        if (cups_is_scanner( dests + i ))
        {
            TRACE( "Printer %u: %s - skipping scanner\n", i, debugstr_a( dests[i].name ) );
            continue;
        }
        TRACE( "Printer %u: %s\n", i, debugstr_a( dests[i].name ) );
        (*params->num)++;
    }

    needed = sizeof( *info ) * *params->num;
    info = params->printers;
    ptr = info ? (WCHAR *)(info + *params->num) : NULL;

    for (i = 0; i < (unsigned int)num; i++)
    {
        if (cups_is_scanner( dests + i )) continue;

        comment = cups_get_optionW( "printer-info", dests[i].num_options, dests[i].options );
        location = cups_get_optionW( "printer-location", dests[i].num_options, dests[i].options );

        name_len = strlen( dests[i].name ) + 1;
        comment_len = comment ? wcslen( comment ) + 1 : 0;
        location_len = location ? wcslen( location ) + 1 : 0;
        needed += (name_len + comment_len + location_len) * sizeof(WCHAR);

        if (info && ptr && needed <= *params->size)
        {
            info->name = ptr;
            ntdll_umbstowcs( dests[i].name, name_len, info->name, name_len );
            info->comment = comment ? ptr + name_len : NULL;
            if (comment) memcpy( info->comment, comment, comment_len * sizeof(WCHAR) );
            info->location = location ? ptr + name_len + comment_len : NULL;
            if (location) memcpy( info->location, location, location_len * sizeof(WCHAR) );
            info->is_default = dests[i].is_default;
            info->is_remote = cups_is_discovered( dests + i );
            info++;
            ptr += name_len + comment_len + location_len;
        }
        free( comment );
        free( location );
    }
    pcupsFreeDests( num, dests );
    if (need_close) phttpClose( http );

    if (needed > *params->size)
    {
        *params->size = needed;
        return STATUS_BUFFER_OVERFLOW;
    }
    return STATUS_SUCCESS;
#else
    *params->num = 0;
    return STATUS_NOT_SUPPORTED;
#endif /* SONAME_LIBCUPS */
}

static NTSTATUS get_ppd( void *args )
{
    const struct get_ppd_params *params = args;
    char *unix_ppd, *new_ppd;
    NTSTATUS status = ntdll_get_unix_file_name( params->ppd, &unix_ppd, FILE_OPEN_IF );

    TRACE( "(%s, %s)\n", debugstr_w( params->printer ), debugstr_w( params->ppd ) );

    if (status == STATUS_NO_SUCH_FILE) status = STATUS_SUCCESS;
    if (status) return status;

    if (!params->printer) /* unlink */
    {
        unlink( unix_ppd );
    }
    else
    {
#ifdef SONAME_LIBCUPS
        http_status_t http_status;
        time_t modtime = 0;
        char *printer_name;
        int len;

        len = wcslen( params->printer );
        printer_name = malloc( len * 3 + 1 );
        ntdll_wcstoumbs( params->printer, len + 1, printer_name, len * 3 + 1, FALSE );

        /* another program may be reading the old one: made beside it, then put in its place */
        if (!(new_ppd = malloc( strlen( unix_ppd ) + 32 ))) status = STATUS_NO_MEMORY;
        else if (!pcupsGetPPD3 && !pcupsGetPPD)
        {
            status = STATUS_NOT_SUPPORTED;
            free( new_ppd );
        }
        else
        {
            http_t *http = CUPS_HTTP_DEFAULT;
            BOOL need_close = FALSE;

            if (!cups_connect( &http, &need_close, WINE_CUPS_READ_TIMEOUT_SEC ))
            {
                status = STATUS_DEVICE_UNREACHABLE;
            }
            else
            {
                sprintf( new_ppd, "%s.%d", unix_ppd, (int)getpid() );
                unlink( new_ppd );
                http_status = cupsGetPPD3_wrapper( http, printer_name, &modtime, new_ppd, strlen( new_ppd ) + 1 );
                if (need_close) phttpClose( http );
                if (http_status != HTTP_OK)
                {
                    int hs = (int)http_status;
                    if (hs == HTTP_NOT_FOUND)
                    {
                        unlink( unix_ppd );
                        status = STATUS_OBJECT_NAME_NOT_FOUND;
                    }
                    else if (hs <= 0 || hs == 408 || hs == 502 || hs == 503 || hs == 504)
                    {
                        status = STATUS_DEVICE_UNREACHABLE;
                    }
                    else if (hs == 401 || hs == 403)
                    {
                        status = STATUS_ACCESS_DENIED;
                    }
                    else if (hs == 400)
                    {
                        status = STATUS_INVALID_PARAMETER;
                    }
                    else
                    {
                        status = STATUS_UNSUCCESSFUL;
                    }
                }
                else if (rename( new_ppd, unix_ppd )) status = STATUS_ACCESS_DENIED;
                if (status) unlink( new_ppd );
            }
            free( new_ppd );
        }
        free( printer_name );
#else
        status = STATUS_NOT_SUPPORTED;
#endif
    }
    free( unix_ppd );
    return status;
}

static NTSTATUS get_default_page_size( void *args )
{
#ifdef __APPLE__
    const struct get_default_page_size_params *params = args;
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    PMPrintSession session = NULL;
    PMPageFormat format = NULL;
    CFStringRef paper_name;
    PMPaper paper;
    CFRange range;
    int size;

    if (PMCreateSession( &session )) goto end;
    if (PMCreatePageFormat( &format )) goto end;
    if (PMSessionDefaultPageFormat( session, format )) goto end;
    if (PMGetPageFormatPaper( format, &paper )) goto end;
    if (PMPaperGetPPDPaperName( paper, &paper_name )) goto end;

    range.location = 0;
    range.length = CFStringGetLength( paper_name );
    size = (range.length + 1) * sizeof(WCHAR);

    if (*params->name_size >= size)
    {
        CFStringGetCharacters( paper_name, range, (UniChar*)params->name );
        params->name[range.length] = 0;
        status = STATUS_SUCCESS;
    }
    else
        status = STATUS_BUFFER_OVERFLOW;
    *params->name_size = size;

end:
    if (format) PMRelease( format );
    if (session) PMRelease( session );
    return status;
#else
    return STATUS_NOT_IMPLEMENTED;
#endif
}

#ifdef SONAME_LIBCUPS
static void copy_utf8_to_wstr( const char *src, WCHAR *dst, unsigned int dst_len )
{
    size_t src_len;

    if (!dst || !dst_len) return;
    dst[0] = 0;
    if (!src || !src[0]) return;
    src_len = strlen( src );
    ntdll_umbstowcs( src, src_len + 1, dst, dst_len );
    dst[dst_len - 1] = 0;
}

static char *wstr_to_utf8( const WCHAR *src )
{
    size_t len;
    char *dst;

    if (!src) return NULL;
    len = wcslen( src );
    dst = malloc( len * 3 + 1 );
    if (!dst) return NULL;
    ntdll_wcstoumbs( src, len + 1, dst, len * 3 + 1, FALSE );
    return dst;
}

static NTSTATUS map_ipp_status( int status, int *out_ipp, WCHAR *error_msg, unsigned int error_msg_len )
{
    const char *err;

    if (out_ipp) *out_ipp = status;
    if (error_msg && error_msg_len)
    {
        err = pcupsLastErrorString ? pcupsLastErrorString() : NULL;
        copy_utf8_to_wstr( err, error_msg, error_msg_len );
    }

    if (status >= WINE_IPP_STATUS_OK && status <= WINE_IPP_STATUS_OK_EVENTS_COMPLETE)
        return STATUS_SUCCESS;
    if (status == WINE_IPP_STATUS_NOT_AUTHORIZED || status == WINE_IPP_STATUS_FORBIDDEN)
        return STATUS_ACCESS_DENIED;
    if (status == WINE_IPP_STATUS_NOT_FOUND)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    if (status == WINE_IPP_STATUS_BAD_REQUEST)
        return STATUS_INVALID_PARAMETER;
    return STATUS_UNSUCCESSFUL;
}

static void percent_encode_uri_segment( const char *src, char *dst, size_t size )
{
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;

    if (!size) return;
    while (*src && pos + 1 < size)
    {
        unsigned char c = (unsigned char)*src++;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~')
        {
            dst[pos++] = (char)c;
        }
        else if (pos + 4 <= size)
        {
            dst[pos++] = '%';
            dst[pos++] = hex[c >> 4];
            dst[pos++] = hex[c & 0x0f];
        }
        else
        {
            break;
        }
    }
    dst[pos] = 0;
}

static void build_printer_uri( const char *name, char *buf, size_t size )
{
    char enc[384];

    percent_encode_uri_segment( name, enc, sizeof( enc ) );
    snprintf( buf, size, "ipp://localhost/printers/%s", enc );
}

static void build_printer_resource( const char *name, char *buf, size_t size )
{
    char enc[384];

    percent_encode_uri_segment( name, enc, sizeof( enc ) );
    snprintf( buf, size, "/printers/%s", enc );
}

static void build_job_uri( unsigned int job_id, char *buf, size_t size )
{
    snprintf( buf, size, "ipp://localhost/jobs/%u", job_id );
}

static BOOL have_ipp_funcs( void )
{
    return pcupsDoRequest && pippNewRequest && pippDelete && pippAddString && pippGetStatusCode;
}

static NTSTATUS set_cups_user_default( http_t *http, const char *name )
{
    cups_dest_t *dests = NULL;
    int num, i;
    BOOL found = FALSE;

    if (!pcupsGetDests || !pcupsSetDests) return STATUS_NOT_SUPPORTED;
    num = pcupsGetDests2 ? pcupsGetDests2( http, &dests ) : pcupsGetDests( &dests );
    for (i = 0; i < num; i++)
    {
        if (!strcasecmp( dests[i].name, name ) && !dests[i].instance)
        {
            dests[i].is_default = 1;
            found = TRUE;
        }
        else
        {
            dests[i].is_default = 0;
        }
    }
    if (found)
    {
        if (pcupsSetDests2) pcupsSetDests2( http, num, dests );
        else pcupsSetDests( num, dests );
    }
    if (dests) pcupsFreeDests( num, dests );
    return found ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

static void fill_status_from_dest( struct cups_printer_status_info *info, const cups_dest_t *dest )
{
    const char *val;

    info->exists = 1;
    info->is_default = dest->is_default;
    copy_utf8_to_wstr( dest->name, info->name, ARRAY_SIZE( info->name ) );

    val = pcupsGetOption( "printer-info", dest->num_options, dest->options );
    if (val) copy_utf8_to_wstr( val, info->comment, ARRAY_SIZE( info->comment ) );

    val = pcupsGetOption( "printer-location", dest->num_options, dest->options );
    if (val) copy_utf8_to_wstr( val, info->location, ARRAY_SIZE( info->location ) );

    val = pcupsGetOption( "printer-make-and-model", dest->num_options, dest->options );
    if (val) copy_utf8_to_wstr( val, info->model, ARRAY_SIZE( info->model ) );

    val = pcupsGetOption( "device-uri", dest->num_options, dest->options );
    if (val) copy_utf8_to_wstr( val, info->device_uri, ARRAY_SIZE( info->device_uri ) );

    val = pcupsGetOption( "printer-state-reasons", dest->num_options, dest->options );
    if (val) copy_utf8_to_wstr( val, info->state_reasons, ARRAY_SIZE( info->state_reasons ) );

    val = pcupsGetOption( "printer-state", dest->num_options, dest->options );
    if (val)
    {
        info->pstate = atoi( val );
        info->is_paused = (info->pstate == 5);
    }
    else
    {
        info->pstate = 3;
    }

    val = pcupsGetOption( "printer-is-accepting-jobs", dest->num_options, dest->options );
    info->accepting_jobs = (!val || !strcmp( val, "true" ) || !strcmp( val, "1" ));
}

struct discover_ctx
{
    struct cups_discovered_printer *buf;
    unsigned int buf_size;
    unsigned int count;
    unsigned int needed;
    char **seen;
    unsigned int seen_count;
    unsigned int seen_cap;
};

static BOOL discover_seen_add( struct discover_ctx *ctx, const char *name )
{
    unsigned int i;

    for (i = 0; i < ctx->seen_count; i++)
    {
        if (!strcmp( ctx->seen[i], name )) return FALSE;
    }
    if (ctx->seen_count == ctx->seen_cap)
    {
        unsigned int new_cap = ctx->seen_cap ? ctx->seen_cap * 2 : 16;
        char **next = realloc( ctx->seen, new_cap * sizeof( *next ) );
        if (!next) return TRUE;
        ctx->seen = next;
        ctx->seen_cap = new_cap;
    }
    ctx->seen[ctx->seen_count] = strdup( name );
    if (ctx->seen[ctx->seen_count]) ctx->seen_count++;
    return TRUE;
}

static void discover_seen_free( struct discover_ctx *ctx )
{
    unsigned int i;

    for (i = 0; i < ctx->seen_count; i++)
        free( ctx->seen[i] );
    free( ctx->seen );
    ctx->seen = NULL;
    ctx->seen_count = 0;
    ctx->seen_cap = 0;
}

static int discover_cb( void *user_data, unsigned int flags, cups_dest_t *dest )
{
    struct discover_ctx *ctx = user_data;
    struct cups_discovered_printer *entry;
    const char *uri, *val;

    if (!dest || !dest->name) return 1;
    if (cups_is_scanner( dest )) return 1;

    uri = pcupsGetOption( "device-uri", dest->num_options, dest->options );
    if (!uri || !uri[0]) return 1;

    /* Deduplicate across both size-query and fill passes */
    if (!discover_seen_add( ctx, dest->name )) return 1;

    ctx->needed += sizeof( *entry );
    if (ctx->buf && ctx->needed <= ctx->buf_size)
    {
        entry = &ctx->buf[ctx->count];
        memset( entry, 0, sizeof( *entry ) );
        copy_utf8_to_wstr( dest->name, entry->name, ARRAY_SIZE( entry->name ) );
        copy_utf8_to_wstr( uri, entry->device_uri, ARRAY_SIZE( entry->device_uri ) );

        val = pcupsGetOption( "printer-make-and-model", dest->num_options, dest->options );
        if (val) copy_utf8_to_wstr( val, entry->make_and_model, ARRAY_SIZE( entry->make_and_model ) );

        val = pcupsGetOption( "printer-info", dest->num_options, dest->options );
        if (val) copy_utf8_to_wstr( val, entry->info, ARRAY_SIZE( entry->info ) );

        val = pcupsGetOption( "printer-location", dest->num_options, dest->options );
        if (val) copy_utf8_to_wstr( val, entry->location, ARRAY_SIZE( entry->location ) );

        entry->is_network = (strncmp( uri, "usb:", 4 ) != 0 &&
                             strncmp( uri, "parallel:", 9 ) != 0 &&
                             strncmp( uri, "serial:", 7 ) != 0 &&
                             strncmp( uri, "file:", 5 ) != 0);
        ctx->count++;
    }
    return 1;
}
#endif /* SONAME_LIBCUPS */

static NTSTATUS enum_jobs( void *args )
{
    const struct enum_jobs_params *params = args;
#ifdef SONAME_LIBCUPS
    cups_job_t *jobs = NULL;
    http_t *http = CUPS_HTTP_DEFAULT;
    BOOL need_close = FALSE;
    char *printer_name;
    int num_jobs, i;
    unsigned int needed;
    NTSTATUS status = STATUS_SUCCESS;

    *params->count = 0;
    if (params->ipp_status) *params->ipp_status = 0;
    if (params->error_msg && params->error_msg_len) params->error_msg[0] = 0;
    if (!pcupsGetJobs || !pcupsFreeJobs) return STATUS_NOT_SUPPORTED;
    if (!params->printer || !params->printer[0]) return STATUS_INVALID_PARAMETER;
    if (!cups_connect( &http, &need_close, WINE_CUPS_READ_TIMEOUT_SEC )) return STATUS_DEVICE_UNREACHABLE;

    printer_name = wstr_to_utf8( params->printer );
    if (!printer_name)
    {
        if (need_close) phttpClose( http );
        return STATUS_NO_MEMORY;
    }

    num_jobs = pcupsGetJobs2 ? pcupsGetJobs2( http, &jobs, printer_name, 0, CUPS_WHICHJOBS_ACTIVE )
                             : pcupsGetJobs( &jobs, printer_name, 0, CUPS_WHICHJOBS_ACTIVE );
    if (need_close) phttpClose( http );
    free( printer_name );
    if (num_jobs < 0 || (num_jobs == 0 && pcupsLastError && (int)pcupsLastError() >= WINE_IPP_STATUS_BAD_REQUEST))
    {
        int err = pcupsLastError ? (int)pcupsLastError() : WINE_IPP_STATUS_BAD_REQUEST;
        if (err >= WINE_IPP_STATUS_OK && err <= WINE_IPP_STATUS_OK_EVENTS_COMPLETE)
            err = WINE_IPP_STATUS_BAD_REQUEST;
        return map_ipp_status( err, params->ipp_status, params->error_msg, params->error_msg_len );
    }

    needed = (unsigned int)num_jobs * sizeof( struct cups_job_entry );
    if (needed > *params->size || (needed && !params->jobs))
    {
        *params->size = needed;
        *params->count = (unsigned int)num_jobs;
        status = STATUS_BUFFER_OVERFLOW;
    }
    else
    {
        for (i = 0; i < num_jobs; i++)
        {
            struct cups_job_entry *dst = &params->jobs[i];

            memset( dst, 0, sizeof( *dst ) );
            dst->job_id = (unsigned int)jobs[i].id;
            dst->state = jobs[i].state;
            dst->size_kb = (unsigned int)(jobs[i].size > 0 ? jobs[i].size : 0);
            dst->creation_time = (INT64)jobs[i].creation_time;
            copy_utf8_to_wstr( jobs[i].title, dst->title, ARRAY_SIZE( dst->title ) );
            copy_utf8_to_wstr( jobs[i].user, dst->user, ARRAY_SIZE( dst->user ) );
            copy_utf8_to_wstr( jobs[i].format, dst->format, ARRAY_SIZE( dst->format ) );
        }
        *params->size = needed;
        *params->count = (unsigned int)num_jobs;
    }

    if (jobs) pcupsFreeJobs( num_jobs, jobs );
    return status;
#else
    *params->count = 0;
    *params->size = 0;
    return STATUS_NOT_SUPPORTED;
#endif
}

static NTSTATUS printer_op( void *args )
{
    const struct printer_op_params *params = args;
#ifdef SONAME_LIBCUPS
    char *printer_name, *comment = NULL, *location = NULL;
    char uri[512];
    const char *user;
    http_t *http = CUPS_HTTP_DEFAULT;
    BOOL need_close = FALSE;
    ipp_t *req, *resp;
    ipp_op_t ipp_op;
    int err;
    NTSTATUS status;

    if (params->ipp_status) *params->ipp_status = 0;
    if (params->error_msg && params->error_msg_len) params->error_msg[0] = 0;
    if (!params->printer || !params->printer[0]) return STATUS_INVALID_PARAMETER;
    if (!cups_connect( &http, &need_close, WINE_CUPS_WRITE_TIMEOUT_SEC )) return STATUS_DEVICE_UNREACHABLE;

    printer_name = wstr_to_utf8( params->printer );
    if (!printer_name)
    {
        if (need_close) phttpClose( http );
        return STATUS_NO_MEMORY;
    }

    if (params->op == CUPS_OP_SET_DEFAULT)
    {
        status = set_cups_user_default( http, printer_name );
        if (need_close) phttpClose( http );
        free( printer_name );
        return status;
    }

    if (!have_ipp_funcs())
    {
        if (need_close) phttpClose( http );
        free( printer_name );
        return STATUS_NOT_SUPPORTED;
    }

    switch (params->op)
    {
    case CUPS_OP_PAUSE:    ipp_op = (ipp_op_t)WINE_IPP_OP_PAUSE_PRINTER; break;
    case CUPS_OP_RESUME:   ipp_op = (ipp_op_t)WINE_IPP_OP_RESUME_PRINTER; break;
    case CUPS_OP_PURGE:    ipp_op = (ipp_op_t)WINE_IPP_OP_PURGE_JOBS; break;
    case CUPS_OP_DELETE:   ipp_op = (ipp_op_t)WINE_IPP_OP_CUPS_DELETE_PRINTER; break;
    case CUPS_OP_SET_INFO: ipp_op = (ipp_op_t)WINE_IPP_OP_CUPS_ADD_MODIFY_PRINTER; break;
    default:
        if (need_close) phttpClose( http );
        free( printer_name );
        return STATUS_INVALID_PARAMETER;
    }

    build_printer_uri( printer_name, uri, sizeof( uri ) );
    req = pippNewRequest( ipp_op );
    if (!req)
    {
        if (need_close) phttpClose( http );
        free( printer_name );
        return STATUS_NO_MEMORY;
    }

    pippAddString( req, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", NULL, uri );
    user = pcupsUser ? pcupsUser() : NULL;
    if (user && user[0])
        pippAddString( req, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", NULL, user );

    if (params->op == CUPS_OP_SET_INFO)
    {
        if (params->comment)
        {
            comment = wstr_to_utf8( params->comment );
            if (comment) pippAddString( req, IPP_TAG_PRINTER, IPP_TAG_TEXT, "printer-info", NULL, comment );
        }
        if (params->location)
        {
            location = wstr_to_utf8( params->location );
            if (location) pippAddString( req, IPP_TAG_PRINTER, IPP_TAG_TEXT, "printer-location", NULL, location );
        }
    }

    resp = pcupsDoRequest( http, req, "/admin/" );
    if (resp)
        err = (int)pippGetStatusCode( resp );
    else
    {
        err = pcupsLastError ? (int)pcupsLastError() : WINE_IPP_STATUS_BAD_REQUEST;
        if (err >= WINE_IPP_STATUS_OK && err <= WINE_IPP_STATUS_OK_EVENTS_COMPLETE)
            err = WINE_IPP_STATUS_BAD_REQUEST;
    }
    status = map_ipp_status( err, params->ipp_status, params->error_msg, params->error_msg_len );
    if (resp) pippDelete( resp );
    if (need_close) phttpClose( http );

    free( comment );
    free( location );
    free( printer_name );
    return status;
#else
    return STATUS_NOT_SUPPORTED;
#endif
}

static NTSTATUS job_op( void *args )
{
    const struct job_op_params *params = args;
#ifdef SONAME_LIBCUPS
    char uri[128];
    const char *user;
    http_t *http = CUPS_HTTP_DEFAULT;
    BOOL need_close = FALSE;
    ipp_t *req, *resp;
    ipp_op_t ipp_op;
    int err;
    NTSTATUS status;

    if (params->ipp_status) *params->ipp_status = 0;
    if (params->error_msg && params->error_msg_len) params->error_msg[0] = 0;
    if (!params->job_id) return STATUS_INVALID_PARAMETER;
    if (!have_ipp_funcs()) return STATUS_NOT_SUPPORTED;
    if (!cups_connect( &http, &need_close, WINE_CUPS_WRITE_TIMEOUT_SEC )) return STATUS_DEVICE_UNREACHABLE;

    switch (params->op)
    {
    case CUPS_JOB_PAUSE:   ipp_op = (ipp_op_t)WINE_IPP_OP_HOLD_JOB; break;
    case CUPS_JOB_RESUME:  ipp_op = (ipp_op_t)WINE_IPP_OP_RELEASE_JOB; break;
    case CUPS_JOB_CANCEL:  ipp_op = (ipp_op_t)WINE_IPP_OP_CANCEL_JOB; break;
    case CUPS_JOB_RESTART: ipp_op = (ipp_op_t)WINE_IPP_OP_RESTART_JOB; break;
    default:
        if (need_close) phttpClose( http );
        return STATUS_INVALID_PARAMETER;
    }

    build_job_uri( params->job_id, uri, sizeof( uri ) );
    req = pippNewRequest( ipp_op );
    if (!req)
    {
        if (need_close) phttpClose( http );
        return STATUS_NO_MEMORY;
    }

    pippAddString( req, IPP_TAG_OPERATION, IPP_TAG_URI, "job-uri", NULL, uri );
    user = pcupsUser ? pcupsUser() : NULL;
    if (user && user[0])
        pippAddString( req, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", NULL, user );

    resp = pcupsDoRequest( http, req, "/jobs/" );
    if (resp)
        err = (int)pippGetStatusCode( resp );
    else
    {
        err = pcupsLastError ? (int)pcupsLastError() : WINE_IPP_STATUS_BAD_REQUEST;
        if (err >= WINE_IPP_STATUS_OK && err <= WINE_IPP_STATUS_OK_EVENTS_COMPLETE)
            err = WINE_IPP_STATUS_BAD_REQUEST;
    }
    status = map_ipp_status( err, params->ipp_status, params->error_msg, params->error_msg_len );
    if (resp) pippDelete( resp );
    if (need_close) phttpClose( http );
    return status;
#else
    return STATUS_NOT_SUPPORTED;
#endif
}

#ifdef SONAME_LIBCUPS
static void copy_status_bounded( struct cups_printer_status_info *dst,
                                 const struct cups_printer_status_info *src,
                                 unsigned int out_size )
{
#define COPY_FIELD(f) \
    do { \
        if (out_size >= FIELD_OFFSET( struct cups_printer_status_info, f ) + sizeof( dst->f )) \
            dst->f = src->f; \
    } while (0)
#define COPY_ARRAY(f) \
    do { \
        if (out_size >= FIELD_OFFSET( struct cups_printer_status_info, f ) + sizeof( dst->f )) \
            memcpy( dst->f, src->f, sizeof( dst->f ) ); \
    } while (0)

    memset( dst, 0, out_size );
    dst->size = out_size;
    COPY_FIELD( exists );
    COPY_FIELD( is_default );
    COPY_FIELD( is_paused );
    COPY_FIELD( accepting_jobs );
    COPY_FIELD( pstate );
    COPY_FIELD( queued_jobs );
    COPY_ARRAY( name );
    COPY_ARRAY( comment );
    COPY_ARRAY( location );
    COPY_ARRAY( model );
    COPY_ARRAY( device_uri );
    COPY_ARRAY( state_reasons );

#undef COPY_FIELD
#undef COPY_ARRAY
}
#endif /* SONAME_LIBCUPS */

static NTSTATUS get_printer_status( void *args )
{
    const struct get_printer_status_params *params = args;
#ifdef SONAME_LIBCUPS
    struct cups_printer_status_info *info = params->info;
    struct cups_printer_status_info full;
    unsigned int out_size;
    http_t *http = CUPS_HTTP_DEFAULT;
    BOOL need_close = FALSE;
    BOOL need_ipp;
    cups_dest_t *dests = NULL;
    char *printer_name;
    int num, i;

    if (!info || !params->printer || !params->printer[0]) return STATUS_INVALID_PARAMETER;
    out_size = info->size;
    if (out_size < FIELD_OFFSET( struct cups_printer_status_info, exists ) + sizeof( info->exists ))
        return STATUS_INVALID_PARAMETER;
    if (out_size > sizeof( *info )) out_size = sizeof( *info );
    memset( &full, 0, sizeof( full ) );
    copy_status_bounded( info, &full, out_size );

    if (!pcupsGetDests) return STATUS_NOT_SUPPORTED;
    if (!cups_connect( &http, &need_close, WINE_CUPS_READ_TIMEOUT_SEC )) return STATUS_DEVICE_UNREACHABLE;

    printer_name = wstr_to_utf8( params->printer );
    if (!printer_name)
    {
        if (need_close) phttpClose( http );
        return STATUS_NO_MEMORY;
    }

    if (pcupsGetNamedDest)
    {
        cups_dest_t *dest = pcupsGetNamedDest( http, printer_name, NULL );
        if (dest)
        {
            fill_status_from_dest( &full, dest );
            pcupsFreeDests( 1, dest );
        }
        else if (pcupsLastError)
        {
            int err = (int)pcupsLastError();
            if (err >= WINE_IPP_STATUS_BAD_REQUEST && err != WINE_IPP_STATUS_NOT_FOUND)
            {
                if (need_close) phttpClose( http );
                free( printer_name );
                return STATUS_DEVICE_UNREACHABLE;
            }
        }
    }
    if (!full.exists)
    {
        num = pcupsGetDests2 ? pcupsGetDests2( http, &dests ) : pcupsGetDests( &dests );
        if (num <= 0)
        {
            int err = pcupsLastError ? (int)pcupsLastError() : WINE_IPP_STATUS_OK;
            if (dests) pcupsFreeDests( 0, dests );
            if (err >= WINE_IPP_STATUS_BAD_REQUEST && err != WINE_IPP_STATUS_NOT_FOUND)
            {
                if (need_close) phttpClose( http );
                free( printer_name );
                return STATUS_DEVICE_UNREACHABLE;
            }
        }
        else
        {
            for (i = 0; i < num; i++)
            {
                if (!strcasecmp( dests[i].name, printer_name ) && !dests[i].instance)
                {
                    fill_status_from_dest( &full, &dests[i] );
                    break;
                }
            }
            if (dests) pcupsFreeDests( num, dests );
        }
    }

    need_ipp = out_size > FIELD_OFFSET( struct cups_printer_status_info, is_default );
    if (need_ipp && full.exists && have_ipp_funcs() && pippFindAttribute)
    {
        char uri[512], resource[512];
        ipp_t *req, *resp;
        ipp_attribute_t *attr;

        build_printer_uri( printer_name, uri, sizeof( uri ) );
        build_printer_resource( printer_name, resource, sizeof( resource ) );
        req = pippNewRequest( (ipp_op_t)WINE_IPP_OP_GET_PRINTER_ATTRIBUTES );
        if (req)
        {
            pippAddString( req, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", NULL, uri );
            resp = pcupsDoRequest( http, req, resource );
            if (resp)
            {
                if (pippGetInteger)
                {
                    if ((attr = pippFindAttribute( resp, "printer-state", IPP_TAG_ENUM )))
                    {
                        full.pstate = pippGetInteger( attr, 0 );
                        full.is_paused = (full.pstate == 5);
                    }
                    if ((attr = pippFindAttribute( resp, "queued-job-count", IPP_TAG_INTEGER )))
                    {
                        int q = pippGetInteger( attr, 0 );
                        full.queued_jobs = (unsigned int)(q > 0 ? q : 0);
                    }
                }
                if (pippGetBoolean)
                {
                    if ((attr = pippFindAttribute( resp, "printer-is-accepting-jobs", IPP_TAG_BOOLEAN )))
                        full.accepting_jobs = pippGetBoolean( attr, 0 ) ? 1 : 0;
                }
                if (pippGetString)
                {
                    const char *s;
                    /* Use IPP_TAG_ZERO so textWithLanguage / nameWithLanguage also match. */
                    if ((attr = pippFindAttribute( resp, "printer-info", IPP_TAG_ZERO )) && (s = pippGetString( attr, 0, NULL )))
                        copy_utf8_to_wstr( s, full.comment, ARRAY_SIZE( full.comment ) );
                    if ((attr = pippFindAttribute( resp, "printer-location", IPP_TAG_ZERO )) && (s = pippGetString( attr, 0, NULL )))
                        copy_utf8_to_wstr( s, full.location, ARRAY_SIZE( full.location ) );
                    if ((attr = pippFindAttribute( resp, "printer-make-and-model", IPP_TAG_ZERO )) && (s = pippGetString( attr, 0, NULL )))
                        copy_utf8_to_wstr( s, full.model, ARRAY_SIZE( full.model ) );
                    if ((attr = pippFindAttribute( resp, "device-uri", IPP_TAG_URI )) && (s = pippGetString( attr, 0, NULL )))
                        copy_utf8_to_wstr( s, full.device_uri, ARRAY_SIZE( full.device_uri ) );
                    if ((attr = pippFindAttribute( resp, "printer-state-reasons", IPP_TAG_KEYWORD )))
                    {
                        char combined[256];
                        int n = pippGetCount ? pippGetCount( attr ) : 1;
                        int idx;
                        size_t pos = 0;

                        combined[0] = 0;
                        for (idx = 0; idx < n && pos + 2 < sizeof( combined ); idx++)
                        {
                            s = pippGetString( attr, idx, NULL );
                            if (!s || !s[0]) continue;
                            if (pos) combined[pos++] = ' ';
                            pos += snprintf( combined + pos, sizeof( combined ) - pos, "%s", s );
                            if (pos >= sizeof( combined )) pos = sizeof( combined ) - 1;
                        }
                        if (combined[0])
                            copy_utf8_to_wstr( combined, full.state_reasons, ARRAY_SIZE( full.state_reasons ) );
                    }
                }
                pippDelete( resp );
            }
        }
    }

    if (need_close) phttpClose( http );
    free( printer_name );
    copy_status_bounded( info, &full, out_size );
    return full.exists ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
#else
    if (params->info && params->info->size >= sizeof( params->info->size ))
    {
        unsigned int out_size = params->info->size;
        if (out_size > sizeof( *params->info )) out_size = sizeof( *params->info );
        memset( params->info, 0, out_size );
        params->info->size = out_size;
    }
    return STATUS_NOT_SUPPORTED;
#endif
}

static NTSTATUS discover_printers( void *args )
{
    const struct discover_printers_params *params = args;
#ifdef SONAME_LIBCUPS
    struct discover_ctx ctx;
    int timeout_ms;

    *params->count = 0;
    if (params->has_smb_backend)
        *params->has_smb_backend = (access( "/usr/lib/cups/backend/smb", X_OK ) == 0) ? 1 : 0;
    if (params->ipp_status) *params->ipp_status = 0;
    if (params->error_msg && params->error_msg_len) params->error_msg[0] = 0;
    if (!pcupsEnumDests) return STATUS_NOT_SUPPORTED;
    if (!cups_server_reachable()) return STATUS_DEVICE_UNREACHABLE;

    memset( &ctx, 0, sizeof( ctx ) );
    ctx.buf = params->printers;
    ctx.buf_size = *params->size;
    timeout_ms = params->timeout_ms > 0 ? params->timeout_ms : 5000;

    if (!pcupsEnumDests( 0, timeout_ms, NULL, 0, 0, discover_cb, &ctx ))
    {
        int err = pcupsLastError ? (int)pcupsLastError() : WINE_IPP_STATUS_BAD_REQUEST;
        if (err >= WINE_IPP_STATUS_OK && err <= WINE_IPP_STATUS_OK_EVENTS_COMPLETE)
            err = WINE_IPP_STATUS_BAD_REQUEST;
        discover_seen_free( &ctx );
        return map_ipp_status( err, params->ipp_status, params->error_msg, params->error_msg_len );
    }
    discover_seen_free( &ctx );

    *params->count = ctx.count;
    if (ctx.needed > *params->size)
    {
        *params->size = ctx.needed;
        return STATUS_BUFFER_OVERFLOW;
    }
    *params->size = ctx.needed;
    return STATUS_SUCCESS;
#else
    *params->count = 0;
    *params->size = 0;
    if (params->has_smb_backend) *params->has_smb_backend = 0;
    return STATUS_NOT_SUPPORTED;
#endif
}

static NTSTATUS add_printer( void *args )
{
    const struct add_printer_params *params = args;
#ifdef SONAME_LIBCUPS
    char *name, *device_uri, *desc = NULL, *location = NULL, *ppd_name = NULL;
    char printer_uri[512];
    const char *user, *model;
    http_t *http = CUPS_HTTP_DEFAULT;
    BOOL need_close = FALSE;
    ipp_t *req, *resp;
    int err;
    NTSTATUS status;

    if (params->ipp_status) *params->ipp_status = 0;
    if (params->error_msg && params->error_msg_len) params->error_msg[0] = 0;
    if (!have_ipp_funcs() || !pippAddBoolean) return STATUS_NOT_SUPPORTED;
    if (!params->name || !params->name[0] || !params->device_uri || !params->device_uri[0])
        return STATUS_INVALID_PARAMETER;
    if (!cups_connect( &http, &need_close, WINE_CUPS_WRITE_TIMEOUT_SEC )) return STATUS_DEVICE_UNREACHABLE;

    name = wstr_to_utf8( params->name );
    device_uri = wstr_to_utf8( params->device_uri );
    if (!name || !device_uri)
    {
        if (need_close) phttpClose( http );
        free( name );
        free( device_uri );
        return STATUS_NO_MEMORY;
    }

    if (params->description && params->description[0]) desc = wstr_to_utf8( params->description );
    if (params->location && params->location[0]) location = wstr_to_utf8( params->location );
    if (params->ppd_name && params->ppd_name[0]) ppd_name = wstr_to_utf8( params->ppd_name );
    model = (ppd_name && ppd_name[0]) ? ppd_name : "everywhere";

    build_printer_uri( name, printer_uri, sizeof( printer_uri ) );
    req = pippNewRequest( WINE_IPP_OP_CUPS_ADD_MODIFY_PRINTER );
    if (!req)
    {
        if (need_close) phttpClose( http );
        free( name );
        free( device_uri );
        free( desc );
        free( location );
        free( ppd_name );
        return STATUS_NO_MEMORY;
    }

    pippAddString( req, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", NULL, printer_uri );
    user = pcupsUser ? pcupsUser() : NULL;
    if (user && user[0])
        pippAddString( req, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", NULL, user );

    pippAddString( req, IPP_TAG_PRINTER, IPP_TAG_URI, "device-uri", NULL, device_uri );
    pippAddString( req, IPP_TAG_PRINTER, IPP_TAG_NAME, "ppd-name", NULL, model );
    if (desc) pippAddString( req, IPP_TAG_PRINTER, IPP_TAG_TEXT, "printer-info", NULL, desc );
    if (location) pippAddString( req, IPP_TAG_PRINTER, IPP_TAG_TEXT, "printer-location", NULL, location );
    pippAddBoolean( req, IPP_TAG_PRINTER, "printer-is-accepting-jobs", 1 );
    pippAddString( req, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, "printer-state-reasons", NULL, "none" );

    resp = pcupsDoRequest( http, req, "/admin/" );
    if (resp)
        err = (int)pippGetStatusCode( resp );
    else
    {
        err = pcupsLastError ? (int)pcupsLastError() : WINE_IPP_STATUS_BAD_REQUEST;
        if (err >= WINE_IPP_STATUS_OK && err <= WINE_IPP_STATUS_OK_EVENTS_COMPLETE)
            err = WINE_IPP_STATUS_BAD_REQUEST;
    }
    status = map_ipp_status( err, params->ipp_status, params->error_msg, params->error_msg_len );
    if (resp) pippDelete( resp );

    if (status == STATUS_SUCCESS && params->make_default)
        set_cups_user_default( http, name );
    if (need_close) phttpClose( http );

    free( name );
    free( device_uri );
    free( desc );
    free( location );
    free( ppd_name );
    return status;
#else
    return STATUS_NOT_SUPPORTED;
#endif
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
    process_attach,
    enum_printers,
    get_default_page_size,
    get_ppd,
    enum_jobs,
    printer_op,
    job_op,
    get_printer_status,
    discover_printers,
    add_printer,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_funcs) == unix_funcs_count );

#ifdef _WIN64

typedef ULONG PTR32;

struct printer_info32
{
    PTR32 name;
    PTR32 comment;
    PTR32 location;
    BOOL  is_default;
    BOOL  is_remote;
};

static NTSTATUS wow64_enum_printers( void *args )
{
    struct
    {
        PTR32 printers;
        PTR32 size;
        PTR32 num;
    } const *params32 = args;

    NTSTATUS status;
    unsigned int i;
    struct enum_printers_params params =
    {
        ULongToPtr( params32->printers ),
        ULongToPtr( params32->size ),
        ULongToPtr( params32->num )
    };

    if (!(status = enum_printers( &params )))
    {
        /* convert structures in place */
        struct printer_info *info = ULongToPtr( params32->printers );
        struct printer_info32 *info32 = (struct printer_info32 *)info;
        unsigned int num = *(unsigned int *)ULongToPtr( params32->num );

        for (i = 0; i < num; i++)
        {
            info32[i].name = PtrToUlong(info[i].name);
            info32[i].comment = PtrToUlong(info[i].comment);
            info32[i].location = PtrToUlong(info[i].location);
            info32[i].is_default = info[i].is_default;
            info32[i].is_remote = info[i].is_remote;
        }
    }
    return status;
}

static NTSTATUS wow64_get_default_page_size( void *args )
{
    struct
    {
        PTR32 name;
        PTR32 name_size;
    } const *params32 = args;

    struct get_default_page_size_params params =
    {
        ULongToPtr( params32->name ),
        ULongToPtr( params32->name_size )
    };

    return get_default_page_size( &params );
}

static NTSTATUS wow64_get_ppd( void *args )
{
    struct
    {
        PTR32 printer;
        PTR32 ppd;
    } const *params32 = args;

    struct get_ppd_params params =
    {
        ULongToPtr( params32->printer ),
        ULongToPtr( params32->ppd )
    };

    return get_ppd( &params );
}

static NTSTATUS wow64_enum_jobs( void *args )
{
    struct
    {
        PTR32 printer;
        PTR32 jobs;
        PTR32 size;
        PTR32 count;
        PTR32 ipp_status;
        PTR32 error_msg;
        unsigned int error_msg_len;
    } const *params32 = args;

    struct enum_jobs_params params =
    {
        ULongToPtr( params32->printer ),
        ULongToPtr( params32->jobs ),
        ULongToPtr( params32->size ),
        ULongToPtr( params32->count ),
        ULongToPtr( params32->ipp_status ),
        ULongToPtr( params32->error_msg ),
        params32->error_msg_len,
    };

    return enum_jobs( &params );
}

static NTSTATUS wow64_printer_op( void *args )
{
    struct
    {
        unsigned int op;
        PTR32 printer;
        PTR32 comment;
        PTR32 location;
        PTR32 ipp_status;
        PTR32 error_msg;
        unsigned int error_msg_len;
    } const *params32 = args;

    struct printer_op_params params =
    {
        params32->op,
        ULongToPtr( params32->printer ),
        ULongToPtr( params32->comment ),
        ULongToPtr( params32->location ),
        ULongToPtr( params32->ipp_status ),
        ULongToPtr( params32->error_msg ),
        params32->error_msg_len,
    };

    return printer_op( &params );
}

static NTSTATUS wow64_job_op( void *args )
{
    struct
    {
        unsigned int op;
        PTR32 printer;
        unsigned int job_id;
        PTR32 ipp_status;
        PTR32 error_msg;
        unsigned int error_msg_len;
    } const *params32 = args;

    struct job_op_params params =
    {
        params32->op,
        ULongToPtr( params32->printer ),
        params32->job_id,
        ULongToPtr( params32->ipp_status ),
        ULongToPtr( params32->error_msg ),
        params32->error_msg_len,
    };

    return job_op( &params );
}

static NTSTATUS wow64_get_printer_status( void *args )
{
    struct
    {
        PTR32 printer;
        PTR32 info;
    } const *params32 = args;

    struct get_printer_status_params params =
    {
        ULongToPtr( params32->printer ),
        ULongToPtr( params32->info ),
    };

    return get_printer_status( &params );
}

static NTSTATUS wow64_discover_printers( void *args )
{
    struct
    {
        int timeout_ms;
        PTR32 printers;
        PTR32 size;
        PTR32 count;
        PTR32 has_smb_backend;
        PTR32 ipp_status;
        PTR32 error_msg;
        unsigned int error_msg_len;
    } const *params32 = args;

    struct discover_printers_params params =
    {
        params32->timeout_ms,
        ULongToPtr( params32->printers ),
        ULongToPtr( params32->size ),
        ULongToPtr( params32->count ),
        ULongToPtr( params32->has_smb_backend ),
        ULongToPtr( params32->ipp_status ),
        ULongToPtr( params32->error_msg ),
        params32->error_msg_len,
    };

    return discover_printers( &params );
}

static NTSTATUS wow64_add_printer( void *args )
{
    struct
    {
        PTR32 name;
        PTR32 device_uri;
        PTR32 description;
        PTR32 location;
        PTR32 ppd_name;
        int make_default;
        PTR32 ipp_status;
        PTR32 error_msg;
        unsigned int error_msg_len;
    } const *params32 = args;

    struct add_printer_params params =
    {
        ULongToPtr( params32->name ),
        ULongToPtr( params32->device_uri ),
        ULongToPtr( params32->description ),
        ULongToPtr( params32->location ),
        ULongToPtr( params32->ppd_name ),
        params32->make_default,
        ULongToPtr( params32->ipp_status ),
        ULongToPtr( params32->error_msg ),
        params32->error_msg_len,
    };

    return add_printer( &params );
}

const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
    process_attach,
    wow64_enum_printers,
    wow64_get_default_page_size,
    wow64_get_ppd,
    wow64_enum_jobs,
    wow64_printer_op,
    wow64_job_op,
    wow64_get_printer_status,
    wow64_discover_printers,
    wow64_add_printer,
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_wow64_funcs) == unix_funcs_count );

#endif  /* _WIN64 */
