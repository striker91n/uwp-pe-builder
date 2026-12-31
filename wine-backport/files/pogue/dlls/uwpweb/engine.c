/*
 * uwpweb stub: no embedded web engine is available on this platform.
 *
 * The WebView object model, script/host APIs and event plumbing remain in
 * windows.ui.xaml; a web view created here has no window and never raises
 * page events. This file is part of the UWP PE backport overlay.
 *
 * Based on wine-pogue by Geoff Woollams, https://github.com/geoffwoollams/wine-pogue
 * (wine-pogue interfaces/glue are LGPL-3.0-or-later; this stub is LGPL-3.0-or-later).
 */

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "objbase.h"
#include "wine/debug.h"
#include "wine/uwpweb.h"

WINE_DEFAULT_DEBUG_CHANNEL(uwpweb);

struct uwpweb *WINAPI uwpweb_create( HWND parent, uwpweb_callback callback, void *context )
{
    FIXME( "web view not available (parent %p, callback %p, context %p).\n", parent, callback, context );
    return NULL;
}

struct uwpweb *WINAPI uwpweb_create_ex( HWND parent, uwpweb_callback callback, void *context,
                                        const struct uwpweb_options *options )
{
    FIXME( "web view not available (parent %p, options %p).\n", parent, options );
    return NULL;
}

void WINAPI uwpweb_destroy( struct uwpweb *web ) { }
void WINAPI uwpweb_set_bounds( struct uwpweb *web, const RECT *rect, BOOL visible ) { }
HWND WINAPI uwpweb_get_window( struct uwpweb *web ) { return NULL; }

HRESULT WINAPI uwpweb_navigate( struct uwpweb *web, const WCHAR *url, const WCHAR *method, const WCHAR *headers,
                                const void *body, DWORD body_size )
{
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_navigate_to_string( struct uwpweb *web, const WCHAR *html )
{
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_eval( struct uwpweb *web, const WCHAR *script, BOOL json, BSTR *result )
{
    if (result) *result = NULL;
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_invoke( struct uwpweb *web, const WCHAR *name, UINT32 count, const WCHAR **args, BSTR *result )
{
    if (result) *result = NULL;
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_add_document_script( struct uwpweb *web, const WCHAR *script, UINT32 *id )
{
    if (id) *id = 0;
    return E_NOTIMPL;
}

void WINAPI uwpweb_remove_document_script( struct uwpweb *web, UINT32 id ) { }

HRESULT WINAPI uwpweb_post_message( struct uwpweb *web, const WCHAR *message, BOOL as_string )
{
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_add_host_object( struct uwpweb *web, const WCHAR *name, IDispatch *object, BOOL on_window )
{
    return E_NOTIMPL;
}

void WINAPI uwpweb_remove_host_object( struct uwpweb *web, const WCHAR *name ) { }
void WINAPI uwpweb_go_back( struct uwpweb *web ) { }
void WINAPI uwpweb_go_forward( struct uwpweb *web ) { }
void WINAPI uwpweb_reload( struct uwpweb *web ) { }
void WINAPI uwpweb_stop( struct uwpweb *web ) { }
BOOL WINAPI uwpweb_can_go_back( struct uwpweb *web ) { return FALSE; }
BOOL WINAPI uwpweb_can_go_forward( struct uwpweb *web ) { return FALSE; }
BOOL WINAPI uwpweb_is_loading( struct uwpweb *web ) { return FALSE; }
BSTR WINAPI uwpweb_get_title( struct uwpweb *web ) { return NULL; }
BSTR WINAPI uwpweb_get_url( struct uwpweb *web ) { return NULL; }
void WINAPI uwpweb_set_background( struct uwpweb *web, COLORREF color, BYTE alpha ) { }
void WINAPI uwpweb_set_script_enabled( struct uwpweb *web, BOOL enabled ) { }
void WINAPI uwpweb_set_zoom( struct uwpweb *web, double factor ) { }
void WINAPI uwpweb_focus( struct uwpweb *web ) { }

HRESULT WINAPI uwpweb_capture( struct uwpweb *web, IStream *stream, BOOL jpeg )
{
    return E_NOTIMPL;
}

void WINAPI uwpweb_set_resource_callback( struct uwpweb *web, uwpweb_resource_callback callback, void *context ) { }

HRESULT WINAPI uwpweb_map_host_to_folder( struct uwpweb *web, const WCHAR *host, const WCHAR *folder )
{
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_map_host( struct uwpweb *web, const WCHAR *host, const WCHAR *folder, BOOL allow_cors )
{
    return E_NOTIMPL;
}

void WINAPI uwpweb_intercept( struct uwpweb *web, BOOL all ) { }

HRESULT WINAPI uwpweb_get_cookies( struct uwpweb *web, const WCHAR *url, struct uwpweb_cookie **cookies, UINT32 *count )
{
    if (cookies) *cookies = NULL;
    if (count) *count = 0;
    return S_OK;
}

void WINAPI uwpweb_free_cookies( struct uwpweb_cookie *cookies, UINT32 count ) { }

HRESULT WINAPI uwpweb_set_cookie( struct uwpweb *web, const struct uwpweb_cookie *cookie )
{
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_delete_cookies( struct uwpweb *web, const WCHAR *name, const WCHAR *url, const WCHAR *domain,
                                      const WCHAR *path )
{
    return S_OK;
}

HRESULT WINAPI uwpweb_clear_data( struct uwpweb *web, UINT32 kinds ) { return S_OK; }
void WINAPI uwpweb_set_menus( struct uwpweb *web, BOOL enabled ) { }
void WINAPI uwpweb_edit( struct uwpweb *web, const WCHAR *command ) { }

HRESULT WINAPI uwpweb_devtools( struct uwpweb *web, const WCHAR *method, const WCHAR *params, BSTR *result )
{
    if (result) *result = NULL;
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_print_to_pdf( struct uwpweb *web, IStream *stream ) { return E_NOTIMPL; }
void WINAPI uwpweb_set_muted( struct uwpweb *web, BOOL muted ) { }
void WINAPI uwpweb_exit_full_screen( struct uwpweb *web ) { }
void WINAPI uwpweb_send_touch( struct uwpweb *web, const struct uwpweb_touch *touches, UINT32 count ) { }
void WINAPI uwpweb_pinch( struct uwpweb *web, int x, int y, double factor ) { }
void WINAPI uwpweb_send_input( struct uwpweb *web, UINT msg, WPARAM wparam, LPARAM lparam ) { }

HRESULT WINAPI uwpweb_extra_post( struct uwpweb *web, UINT32 type, const void *data, UINT32 size )
{
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_extra_call( struct uwpweb *web, UINT32 type, const void *data, UINT32 size, void **reply,
                                  UINT32 *reply_size )
{
    if (reply) *reply = NULL;
    if (reply_size) *reply_size = 0;
    return E_NOTIMPL;
}

HRESULT WINAPI uwpweb_extra_reply( struct uwpweb *web, UINT32 id, HRESULT status, const void *data, UINT32 size )
{
    return E_NOTIMPL;
}

UINT32 WINAPI uwpweb_page_id( struct uwpweb *web ) { return 0; }
BOOL WINAPI uwpweb_unix_path( const WCHAR *path, WCHAR *buffer, UINT32 size ) { return FALSE; }
void WINAPI uwpweb_watch_keys( struct uwpweb *web, BOOL enabled ) { }
void WINAPI uwpweb_set_scale( struct uwpweb *web, double scale ) { }
void WINAPI uwpweb_set_parent( struct uwpweb *web, HWND parent ) { }
void WINAPI uwpweb_set_page_user_agent( struct uwpweb *web, const WCHAR *agent ) { }
HCURSOR WINAPI uwpweb_get_cursor( struct uwpweb *web ) { return NULL; }

HRESULT WINAPI uwpweb_drag( struct uwpweb *web, enum uwpweb_drag how, IDataObject *data, DWORD keys, POINT pt, DWORD *effect )
{
    if (effect) *effect = 0;
    return E_NOTIMPL;
}

void WINAPI uwpweb_allow_drop( struct uwpweb *web, BOOL allow ) { }
void WINAPI uwpweb_set_user_agent( const WCHAR *agent ) { }

const WCHAR *WINAPI uwpweb_get_user_agent(void)
{
    return L"Mozilla/5.0 (Windows NT 6.3; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) uwpweb/0";
}

BOOL WINAPI uwpweb_gamepad( struct uwpweb *web, WORD buttons, short lx, short ly, short rx, short ry )
{
    return FALSE;
}

BOOL WINAPI uwpweb_is_blocked( const WCHAR *url ) { return FALSE; }
