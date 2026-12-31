/* The driver of Linux: WebKitGTK, the browser of GNOME, in a window of GTK 4 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gtk/gtk.h>
#include <webkit/webkit.h>

#include "spatia-desktop-internal.h"

/* A window with its browser, which shows the page of uri or html */
struct WebDriverWindow
{
   GtkWindow     *window;
   WebKitWebView *webview;
   WebWindow     *owner;
   char          *uri;
   char          *html;
   int            width;
   int            height;
   xBool          shown;
};

/* The page of a window without its own page */
static const char blank[] = "<!doctype html><html><head><meta charset=\"utf-8\"></head><body></body></html>";

/* The frame of a window has the colors of its page, --sd-side and --sd-text of web/spatia-desktop.css. The setting of
   GTK for a dark frame would change every window, and the pages would take it for the theme of the system */
static const char frames[] =
   "window.spatia-light > .titlebar { background: #ebeff3; color: #2f3a45; border-color: #dbe2e8; }"
   "window.spatia-dark > .titlebar { background: #16191d; color: #dde3e9; border-color: #373e47; }"
   "window.spatia-light > .titlebar windowcontrols > button { color: #2f3a45; }"
   "window.spatia-light > .titlebar windowcontrols > button > image { background-color: #2f3a451a; border-radius: 50%; }"
   "window.spatia-light > .titlebar windowcontrols > button:hover > image { background-color: #2f3a4533; }"
   "window.spatia-dark > .titlebar windowcontrols > button { color: #dde3e9; }"
   "window.spatia-dark > .titlebar windowcontrols > button > image { background-color: #dde3e91a; border-radius: 50%; }"
   "window.spatia-dark > .titlebar windowcontrols > button:hover > image { background-color: #dde3e933; }";

static WebKitNetworkSession *session;
static GThread              *uiThread;
/* More than 0 while the page of a window is handled: a window closes after it */
static int    handling;
static GMutex lock;

/* ---------------------------------------------------------------------------------------------
   Events of the browser
   --------------------------------------------------------------------------------------------- */

static gboolean closeLater( gpointer cargo )
{
   gtk_window_destroy( ( ( WebDriverWindow * )cargo )->window );

   return G_SOURCE_REMOVE;
}

static void postClose( WebDriverWindow *view )
{
   g_idle_add( closeLater, view );
}

static void navigate( WebDriverWindow *view )
{
   if( !view->shown )
      return;

   if( view->uri != NULL )
      webkit_web_view_load_uri( view->webview, view->uri );
   else
      webkit_web_view_load_html( view->webview, IIF( view->html != NULL, view->html, blank ), NULL );
}

/* The title of the page of a file becomes the title of the window. A page without a title leaves it */
static void titleChanged( WebKitWebView *webview, GParamSpec *property, gpointer cargo )
{
   WebDriverWindow *view  = ( WebDriverWindow * )cargo;
   const char      *title = webkit_web_view_get_title( webview );

   UNUSED( property );
   if( view->uri != NULL && title != NULL && *title != '\0' )
      gtk_window_set_title( view->window, title );
}

/* window.close() of the page closes the window */
static void closeRequested( WebKitWebView *webview, gpointer cargo )
{
   UNUSED( webview );
   postClose( ( WebDriverWindow * )cargo );
}

/* The browser failed: the error goes to stderr and the window closes */
static void processEnded( WebKitWebView *webview, WebKitWebProcessTerminationReason reason, gpointer cargo )
{
   UNUSED( webview );
   fprintf( stderr, "Spatia-desktop: the process of WebKit ended, reason %d\n", ( int )reason );
   postClose( ( WebDriverWindow * )cargo );
}

/* A message of the page, text, goes to the common part */
static void messageReceived( WebKitUserContentManager *manager, JSCValue *message, gpointer cargo )
{
   char *text;

   UNUSED( manager );
   if( !jsc_value_is_string( message ) )
      return;

   text = jsc_value_to_string( message );
   ++handling;
   webReceived( ( ( WebDriverWindow * )cargo )->owner, text );
   --handling;
   g_free( text );
}

/* ---------------------------------------------------------------------------------------------
   Windows
   --------------------------------------------------------------------------------------------- */

/* The window is gone, closed by the user or by the program. After webDestroyed() no thread wakes it any more, then its
   waiting sources go */
static void windowDestroyed( GtkWidget *widget, gpointer cargo )
{
   WebDriverWindow *view = ( WebDriverWindow * )cargo;

   UNUSED( widget );
   g_signal_handlers_disconnect_by_data( webkit_web_view_get_user_content_manager( view->webview ), view );
   g_signal_handlers_disconnect_by_data( view->webview, view );
   g_object_unref( view->webview );
   webDestroyed( view->owner );
   while( g_source_remove_by_user_data( view ) )
      ;

   free( view->uri );
   free( view->html );
   free( view );
}

/* GTK, the colors of the frames and the folders of the data of the browser. F without a display */
static xBool start( void )
{
   GtkCssProvider *colors;
   char           *data, *cache;

   if( session != NULL )
      return T;

   if( !gtk_init_check() )
      return F;

   colors = gtk_css_provider_new();
   gtk_css_provider_load_from_string( colors, frames );
   gtk_style_context_add_provider_for_display( gdk_display_get_default(), GTK_STYLE_PROVIDER( colors ),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION );
   g_object_unref( colors );

   data     = g_build_filename( g_get_user_data_dir(), "spatia-desktop", "webkitgtk", NULL );
   cache    = g_build_filename( g_get_user_cache_dir(), "spatia-desktop", "webkitgtk", NULL );
   session  = webkit_network_session_new( data, cache );
   uiThread = g_thread_self();
   g_free( data );
   g_free( cache );

   return T;
}

WebDriverWindow *driverWindowNew( WebWindow *owner, const char *title, int width, int height )
{
   WebDriverWindow          *view;
   WebKitUserContentManager *manager;
   WebKitUserScript         *runtime;

   if( !start() )
      return NULL;

   view = ( WebDriverWindow * )webAlloc( sizeof( WebDriverWindow ) );
   memset( view, 0, sizeof( WebDriverWindow ) );
   view->owner  = owner;
   view->width  = width;
   view->height = height;

   manager = webkit_user_content_manager_new();
   runtime = webkit_user_script_new( webRuntime(), WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
                                     NULL, NULL );
   webkit_user_content_manager_add_script( manager, runtime );
   webkit_user_script_unref( runtime );
   g_signal_connect( manager, "script-message-received::spatia", G_CALLBACK( messageReceived ), view );
   webkit_user_content_manager_register_script_message_handler( manager, "spatia", NULL );

   view->webview = WEBKIT_WEB_VIEW( g_object_ref_sink(
      g_object_new( WEBKIT_TYPE_WEB_VIEW, "network-session", session, "user-content-manager", manager, NULL ) ) );
   g_object_unref( manager );
   g_signal_connect( view->webview, "notify::title", G_CALLBACK( titleChanged ), view );
   g_signal_connect( view->webview, "close", G_CALLBACK( closeRequested ), view );
   g_signal_connect( view->webview, "web-process-terminated", G_CALLBACK( processEnded ), view );

   view->window = GTK_WINDOW( gtk_window_new() );
   gtk_window_set_child( view->window, GTK_WIDGET( view->webview ) );
   g_signal_connect( view->window, "destroy", G_CALLBACK( windowDestroyed ), view );
   driverWindowTitle( view, title );

   return view;
}

/* The size of the window is that of the page with the frame, which GTK may draw itself: it is measured around a page of
   the given size */
void driverWindowShow( WebDriverWindow *view )
{
   GtkWidget *window = GTK_WIDGET( view->window );
   GtkWidget *page   = GTK_WIDGET( view->webview );
   int        width, height;

   gtk_widget_realize( window );
   gtk_widget_set_size_request( page, view->width, view->height );
   gtk_widget_measure( window, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &width, NULL, NULL );
   gtk_widget_measure( window, GTK_ORIENTATION_VERTICAL, width, NULL, &height, NULL, NULL );
   gtk_widget_set_size_request( page, -1, -1 );
   gtk_window_set_default_size( view->window, width, height );
   gtk_window_present( view->window );
   gtk_widget_grab_focus( page );
   view->shown = T;
   navigate( view );
}

/* The full path of an HTML file, relative to the folder of the program. NULL when there is no such file */
static char *pagePath( const char *name )
{
   char *program = g_file_read_link( "/proc/self/exe", NULL );
   char *folder  = IIF( program != NULL, g_path_get_dirname( program ), NULL );
   char *full    = g_canonicalize_filename( name, folder );

   g_free( program );
   g_free( folder );
   if( !g_file_test( full, G_FILE_TEST_EXISTS ) || g_file_test( full, G_FILE_TEST_IS_DIR ) )
   {
      g_free( full );
      return NULL;
   }

   return full;
}

xBool driverWindowFile( WebDriverWindow *view, const char *file )
{
   char *path = pagePath( IIF( file != NULL, file, "" ) );
   char *uri;

   if( path == NULL )
      return F;

   uri = g_filename_to_uri( path, NULL, NULL );
   g_free( path );
   if( uri == NULL )
      return F;

   free( view->uri );
   free( view->html );
   view->uri  = webDup( uri );
   view->html = NULL;
   g_free( uri );
   navigate( view );

   return T;
}

void driverWindowHtml( WebDriverWindow *view, const char *html )
{
   char *copy = webDup( html );

   free( view->uri );
   free( view->html );
   view->uri  = NULL;
   view->html = copy;
   navigate( view );
}

/* The text goes to the page as an argument, so it is never run as a script */
void driverWindowPost( WebDriverWindow *view, const char *json )
{
   static const char script[] = "window.spatia.receive( JSON.parse( json ) );";
   GVariantBuilder   arguments;

   g_variant_builder_init( &arguments, G_VARIANT_TYPE_VARDICT );
   g_variant_builder_add( &arguments, "{sv}", "json", g_variant_new_take_string( g_utf8_make_valid( json, -1 ) ) );
   webkit_web_view_call_async_javascript_function( view->webview, script, -1, g_variant_builder_end( &arguments ), NULL, NULL, NULL,
                                                   NULL, NULL );
}

void driverWindowTitle( WebDriverWindow *view, const char *title )
{
   char *text = g_utf8_make_valid( title, -1 );

   gtk_window_set_title( view->window, text );
   g_free( text );
}

/* A frame drawn by the window manager, not by GTK, keeps its colors */
void driverWindowDark( WebDriverWindow *view, xBool dark )
{
   GtkWidget *window = GTK_WIDGET( view->window );

   gtk_widget_remove_css_class( window, IIF( dark, "spatia-light", "spatia-dark" ) );
   gtk_widget_add_css_class( window, IIF( dark, "spatia-dark", "spatia-light" ) );
}

/* A window closes at once, or after the page being handled */
void driverWindowClose( WebDriverWindow *view )
{
   if( handling > 0 )
      postClose( view );
   else
      gtk_window_destroy( view->window );
}

/* ---------------------------------------------------------------------------------------------
   The thread of the windows
   --------------------------------------------------------------------------------------------- */

xBool driverOwnThread( void )
{
   return IIF( g_thread_self() == uiThread, T, F );
}

static gboolean woken( gpointer cargo )
{
   ++handling;
   webWoken( ( ( WebDriverWindow * )cargo )->owner );
   --handling;

   return G_SOURCE_REMOVE;
}

/* An idle source lets GTK draw between the calls */
xBool driverWake( WebDriverWindow *view )
{
   return IIF( g_idle_add( woken, view ) != 0, T, F );
}

void driverLock( void )
{
   g_mutex_lock( &lock );
}

void driverUnlock( void )
{
   g_mutex_unlock( &lock );
}

/* The time of driverPoll() is over */
static gboolean expired( gpointer cargo )
{
   *( guint * )cargo = 0;

   return G_SOURCE_REMOVE;
}

void driverPoll( double seconds )
{
   guint timer = 0;

   if( seconds > 0 && seconds * 1000.0 < ( double )G_MAXUINT )
      timer = g_timeout_add( ( guint )( seconds * 1000.0 ), expired, &timer );

   g_main_context_iteration( NULL, IIF( seconds != 0, TRUE, FALSE ) );
   while( g_main_context_pending( NULL ) )
      g_main_context_iteration( NULL, FALSE );

   if( timer != 0 )
      g_source_remove( timer );
}
