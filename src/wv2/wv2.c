/* The driver of Windows: WebView2, the browser Edge built into the system */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef UNICODE
   #define UNICODE
#endif
#include <windows.h>
#include <objbase.h>
#include <shlwapi.h>

#if defined( __clang__ )
   #pragma clang diagnostic push
   #pragma clang diagnostic ignored "-Wunknown-pragmas"
   #pragma clang diagnostic ignored "-Wc23-extensions"
#endif
#include <WebView2.h>
#if defined( __clang__ )
   #pragma clang diagnostic pop
#endif

#include "spatia-desktop-internal.h"

/* The message that wakes the thread of the windows for a call of WebWindowCall() */
#define WV2_WAKE ( WM_APP + 1 )

/* The functions of WebView2Loader.dll */
typedef HRESULT( STDAPICALLTYPE *CreateBlock )( PCWSTR browser, PCWSTR data, ICoreWebView2EnvironmentOptions *options,
                                                ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *handler );
typedef HRESULT( STDAPICALLTYPE *VersionBlock )( PCWSTR browser, LPWSTR *version );

/* A handler given to WebView2: a COM object with its table of methods and the window it serves. It is freed when
   WebView2 and the driver release it */
typedef struct
{
   const void *methods;
   LONG        references;
   HWND        hwnd;
} Handler;

/* The methods of a handler told that WebView2 made an object */
typedef struct
{
   HRESULT( STDMETHODCALLTYPE *QueryInterface )( Handler *self, REFIID id, void **object );
   ULONG( STDMETHODCALLTYPE *AddRef )( Handler *self );
   ULONG( STDMETHODCALLTYPE *Release )( Handler *self );
   HRESULT( STDMETHODCALLTYPE *Invoke )( Handler *self, HRESULT result, void *made );
} MadeMethods;

/* The methods of a handler of an event of the browser */
typedef struct
{
   HRESULT( STDMETHODCALLTYPE *QueryInterface )( Handler *self, REFIID id, void **object );
   ULONG( STDMETHODCALLTYPE *AddRef )( Handler *self );
   ULONG( STDMETHODCALLTYPE *Release )( Handler *self );
   HRESULT( STDMETHODCALLTYPE *Invoke )( Handler *self, ICoreWebView2 *sender, IUnknown *args );
} EventMethods;

/* A window with its browser: the controller places the browser in the window, the browser shows the page of uri or
   html */
struct WebDriverWindow
{
   HWND                     hwnd;
   WebWindow               *owner;
   ICoreWebView2Controller *controller;
   ICoreWebView2           *webview;
   EventRegistrationToken   titleToken;
   EventRegistrationToken   closeToken;
   EventRegistrationToken   messageToken;
   wchar_t                 *uri;
   wchar_t                 *html;
};

/* The page of a window without its own page */
static const wchar_t blank[]     = L"<!doctype html><html><head><meta charset=\"utf-8\"></head><body></body></html>";
static const wchar_t className[] = L"Spatia.Desktop.Window";

static ATOM        windowClass;
static CreateBlock createEnvironment;
static DWORD       uiThread;
/* More than 0 while the page of a window is handled: a window closes after it */
static int     handling;
static SRWLOCK lock = SRWLOCK_INIT;

/* ---------------------------------------------------------------------------------------------
   Text
   --------------------------------------------------------------------------------------------- */

static wchar_t *wide( const char *text )
{
   int      length = MultiByteToWideChar( CP_UTF8, 0, text, -1, NULL, 0 );
   wchar_t *result = ( wchar_t * )webAlloc( ( size_t )IIF( length > 0, length, 1 ) * sizeof( wchar_t ) );

   result[ 0 ] = L'\0';
   if( length > 0 )
      MultiByteToWideChar( CP_UTF8, 0, text, -1, result, length );

   return result;
}

static char *narrow( const wchar_t *text )
{
   int   length = WideCharToMultiByte( CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL );
   char *result = ( char * )webAlloc( ( size_t )IIF( length > 0, length, 1 ) );

   result[ 0 ] = '\0';
   if( length > 0 )
      WideCharToMultiByte( CP_UTF8, 0, text, -1, result, length, NULL, NULL );

   return result;
}

static WebDriverWindow *viewOf( HWND hwnd )
{
   return ( WebDriverWindow * )GetWindowLongPtrW( hwnd, GWLP_USERDATA );
}

/* ---------------------------------------------------------------------------------------------
   Handlers of WebView2
   --------------------------------------------------------------------------------------------- */

/* A new handler with one reference, that of the caller */
static Handler *handlerNew( const void *methods, HWND hwnd )
{
   Handler *handler = ( Handler * )webAlloc( sizeof( Handler ) );

   handler->methods    = methods;
   handler->references = 1;
   handler->hwnd       = hwnd;

   return handler;
}

/* WebView2 asks only for the interface it was given */
static HRESULT STDMETHODCALLTYPE handlerQuery( Handler *self, REFIID id, void **object )
{
   UNUSED( id );
   InterlockedIncrement( &self->references );
   *object = self;

   return S_OK;
}

static ULONG STDMETHODCALLTYPE handlerAddRef( Handler *self )
{
   return ( ULONG )InterlockedIncrement( &self->references );
}

/* The last reference frees the handler */
static ULONG STDMETHODCALLTYPE handlerRelease( Handler *self )
{
   LONG left = InterlockedDecrement( &self->references );

   if( left == 0 )
      free( self );

   return ( ULONG )left;
}

/* The browser failed: the error goes to stderr and the window closes after the handler returns */
static HRESULT fail( HWND hwnd, const char *operation, HRESULT error )
{
   fprintf( stderr, "Spatia-desktop: %s failed, 0x%08lX\n", operation, ( unsigned long )error );
   PostMessageW( hwnd, WM_CLOSE, 0, 0 );

   return error;
}

/* The browser fills the client area of its window */
static void resize( const WebDriverWindow *view )
{
   RECT bounds;

   if( view == NULL || view->controller == NULL )
      return;

   GetClientRect( view->hwnd, &bounds );
   view->controller->lpVtbl->put_Bounds( view->controller, bounds );
}

static void navigate( WebDriverWindow *view )
{
   if( view->webview == NULL )
      return;

   if( view->uri != NULL )
      view->webview->lpVtbl->Navigate( view->webview, view->uri );
   else
      view->webview->lpVtbl->NavigateToString( view->webview, IIF( view->html != NULL, view->html, blank ) );
}

/* The title of the page of a file becomes the title of the window. For a page without a title the browser gives
   its address, then the window keeps its title */
static HRESULT STDMETHODCALLTYPE titleChanged( Handler *self, ICoreWebView2 *sender, IUnknown *args )
{
   WebDriverWindow *view = viewOf( self->hwnd );
   LPWSTR           title;
   size_t           length, uriLength;

   UNUSED( args );
   if( view != NULL && view->uri != NULL && SUCCEEDED( sender->lpVtbl->get_DocumentTitle( sender, &title ) ) )
   {
      length    = wcslen( title );
      uriLength = wcslen( view->uri );
      if( length > 0 && ( length > uriLength || wcscmp( view->uri + uriLength - length, title ) != 0 ) )
         SetWindowTextW( self->hwnd, title );

      CoTaskMemFree( title );
   }

   return S_OK;
}

/* window.close() of the page closes the window */
static HRESULT STDMETHODCALLTYPE closeRequested( Handler *self, ICoreWebView2 *sender, IUnknown *args )
{
   UNUSED( sender );
   UNUSED( args );
   PostMessageW( self->hwnd, WM_CLOSE, 0, 0 );

   return S_OK;
}

/* A message of the page, text, goes to the common part */
static HRESULT STDMETHODCALLTYPE messageReceived( Handler *self, ICoreWebView2 *sender, IUnknown *args )
{
   ICoreWebView2WebMessageReceivedEventArgs *message = ( ICoreWebView2WebMessageReceivedEventArgs * )args;
   WebDriverWindow                          *view    = viewOf( self->hwnd );
   LPWSTR                                    received;
   char                                     *text;

   UNUSED( sender );
   if( view == NULL || FAILED( message->lpVtbl->TryGetWebMessageAsString( message, &received ) ) )
      return S_OK;

   text = narrow( received );
   CoTaskMemFree( received );
   ++handling;
   webReceived( view->owner, text );
   --handling;
   free( text );

   return S_OK;
}

static const EventMethods titleMethods   = { handlerQuery, handlerAddRef, handlerRelease, titleChanged };
static const EventMethods closeMethods   = { handlerQuery, handlerAddRef, handlerRelease, closeRequested };
static const EventMethods messageMethods = { handlerQuery, handlerAddRef, handlerRelease, messageReceived };

/* Follow the events of the browser: the title, the closing and the messages of the page */
static HRESULT follow( WebDriverWindow *view )
{
   ICoreWebView2 *webview = view->webview;
   Handler       *handler;
   HRESULT        error;

   handler = handlerNew( &titleMethods, view->hwnd );
   error   = webview->lpVtbl->add_DocumentTitleChanged( webview, ( void * )handler, &view->titleToken );
   handlerRelease( handler );
   if( FAILED( error ) )
      return error;

   handler = handlerNew( &closeMethods, view->hwnd );
   error   = webview->lpVtbl->add_WindowCloseRequested( webview, ( void * )handler, &view->closeToken );
   handlerRelease( handler );
   if( FAILED( error ) )
      return error;

   handler = handlerNew( &messageMethods, view->hwnd );
   error   = webview->lpVtbl->add_WebMessageReceived( webview, ( void * )handler, &view->messageToken );
   handlerRelease( handler );

   return error;
}

/* The browser is ready: it fills the window, gets the runtime and shows the page. A window closed in the meantime
   closes the browser */
static HRESULT STDMETHODCALLTYPE controllerReady( Handler *self, HRESULT result, void *made )
{
   ICoreWebView2Controller *controller = ( ICoreWebView2Controller * )made;
   WebDriverWindow         *view       = viewOf( self->hwnd );
   wchar_t                 *runtime;
   HRESULT                  error;

   if( FAILED( result ) )
      return fail( self->hwnd, "CreateCoreWebView2Controller", result );

   if( view == NULL )
   {
      controller->lpVtbl->Close( controller );
      return S_OK;
   }

   controller->lpVtbl->AddRef( controller );
   view->controller = controller;
   error            = controller->lpVtbl->get_CoreWebView2( controller, &view->webview );
   if( SUCCEEDED( error ) )
      error = follow( view );

   if( SUCCEEDED( error ) )
   {
      runtime = wide( webRuntime() );
      error   = view->webview->lpVtbl->AddScriptToExecuteOnDocumentCreated( view->webview, runtime, NULL );
      free( runtime );
   }

   if( FAILED( error ) )
      return fail( self->hwnd, "ICoreWebView2", error );

   resize( view );
   navigate( view );

   return S_OK;
}

static const MadeMethods controllerMethods = { handlerQuery, handlerAddRef, handlerRelease, controllerReady };

/* The environment of the browser is ready: it makes the browser of the window */
static HRESULT STDMETHODCALLTYPE environmentReady( Handler *self, HRESULT result, void *made )
{
   ICoreWebView2Environment *environment = ( ICoreWebView2Environment * )made;
   Handler                  *handler;
   HRESULT                   error;

   if( FAILED( result ) )
      return fail( self->hwnd, "CreateCoreWebView2Environment", result );

   if( viewOf( self->hwnd ) == NULL )
      return S_OK;

   handler = handlerNew( &controllerMethods, self->hwnd );
   error   = environment->lpVtbl->CreateCoreWebView2Controller( environment, self->hwnd, ( void * )handler );
   handlerRelease( handler );
   if( FAILED( error ) )
      return fail( self->hwnd, "CreateCoreWebView2Controller", error );

   return S_OK;
}

static const MadeMethods environmentMethods = { handlerQuery, handlerAddRef, handlerRelease, environmentReady };

/* ---------------------------------------------------------------------------------------------
   Windows
   --------------------------------------------------------------------------------------------- */

/* Release the browser of a closed window: its events, the browser and its controller */
static void viewRelease( WebDriverWindow *view )
{
   if( view->webview != NULL )
   {
      view->webview->lpVtbl->remove_DocumentTitleChanged( view->webview, view->titleToken );
      view->webview->lpVtbl->remove_WindowCloseRequested( view->webview, view->closeToken );
      view->webview->lpVtbl->remove_WebMessageReceived( view->webview, view->messageToken );
      view->webview->lpVtbl->Release( view->webview );
      view->webview = NULL;
   }

   if( view->controller != NULL )
   {
      view->controller->lpVtbl->Close( view->controller );
      view->controller->lpVtbl->Release( view->controller );
      view->controller = NULL;
   }
}

/* The browser follows the size of the window and is released with it; the common part then frees the window */
static LRESULT CALLBACK windowProc( HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam )
{
   WebDriverWindow *view = viewOf( hwnd );

   switch( message )
   {
   case WM_NCCREATE:
      view       = ( WebDriverWindow * )( ( const CREATESTRUCTW * )lParam )->lpCreateParams;
      view->hwnd = hwnd;
      SetWindowLongPtrW( hwnd, GWLP_USERDATA, ( LONG_PTR )view );
      break;

   case WM_SIZE:
      resize( view );
      return 0;

   case WM_DPICHANGED:
   {
      const RECT *frame = ( const RECT * )lParam;

      SetWindowPos( hwnd, NULL, frame->left, frame->top, frame->right - frame->left, frame->bottom - frame->top,
                    SWP_NOZORDER | SWP_NOACTIVATE );
      return 0;
   }

   case WV2_WAKE:
      if( view != NULL )
      {
         ++handling;
         webWoken( view->owner );
         --handling;
      }

      return 0;

   case WM_DESTROY:
      if( view != NULL )
         viewRelease( view );

      return 0;

   case WM_NCDESTROY:
      SetWindowLongPtrW( hwnd, GWLP_USERDATA, 0 );
      if( view != NULL )
      {
         webDestroyed( view->owner );
         free( view->uri );
         free( view->html );
         free( view );
      }

      break;
   }

   return DefWindowProcW( hwnd, message, wParam, lParam );
}

/* COM of one thread for WebView2, windows that follow the DPI of their screen, the window class and
   WebView2Loader.dll with an installed browser. F when the browser is missing */
static xBool start( void )
{
   VersionBlock version;
   LPWSTR       installed = NULL;
   HMODULE      loader;
   WNDCLASSEXW  description;

   if( windowClass != 0 )
      return T;

   loader = LoadLibraryW( L"WebView2Loader.dll" );
   if( loader == NULL )
      return F;

   createEnvironment = ( CreateBlock )( uintptr_t )GetProcAddress( loader, "CreateCoreWebView2EnvironmentWithOptions" );
   version           = ( VersionBlock )( uintptr_t )GetProcAddress( loader, "GetAvailableCoreWebView2BrowserVersionString" );
   if( createEnvironment == NULL || version == NULL || FAILED( version( NULL, &installed ) ) || installed == NULL )
   {
      FreeLibrary( loader );
      return F;
   }

   CoTaskMemFree( installed );
   if( FAILED( CoInitializeEx( NULL, COINIT_APARTMENTTHREADED ) ) )
      return F;

   SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
   memset( &description, 0, sizeof( description ) );
   description.cbSize        = sizeof( description );
   description.lpfnWndProc   = windowProc;
   description.hInstance     = GetModuleHandleW( NULL );
   description.hIcon         = LoadIconW( description.hInstance, MAKEINTRESOURCEW( 1 ) );
   description.hCursor       = LoadCursorW( NULL, IDC_ARROW );
   description.hbrBackground = ( HBRUSH )( COLOR_WINDOW + 1 );
   description.lpszClassName = className;
   if( description.hIcon == NULL )
      description.hIcon = LoadIconW( NULL, IDI_APPLICATION );

   windowClass = RegisterClassExW( &description );
   uiThread    = GetCurrentThreadId();

   return IIF( windowClass != 0, T, F );
}

WebDriverWindow *driverWindowNew( WebWindow *owner, const char *title, int width, int height )
{
   static const DWORD windowStyle = WS_OVERLAPPEDWINDOW;
   WebDriverWindow   *view;
   wchar_t           *text;
   UINT               dpi;
   RECT               frame;

   if( !start() )
      return NULL;

   dpi   = GetDpiForSystem();
   frame = ( RECT ){ 0, 0, MulDiv( width, ( int )dpi, USER_DEFAULT_SCREEN_DPI ), MulDiv( height, ( int )dpi, USER_DEFAULT_SCREEN_DPI ) };
   AdjustWindowRectExForDpi( &frame, windowStyle, FALSE, 0, dpi );
   view = ( WebDriverWindow * )webAlloc( sizeof( WebDriverWindow ) );
   memset( view, 0, sizeof( WebDriverWindow ) );
   view->owner = owner;
   text        = wide( title );
   CreateWindowExW( 0, className, text, windowStyle, CW_USEDEFAULT, CW_USEDEFAULT, frame.right - frame.left, frame.bottom - frame.top, NULL,
                    NULL, GetModuleHandleW( NULL ), view );
   free( text );
   if( view->hwnd == NULL )
   {
      free( view );
      return NULL;
   }

   return view;
}

/* The folder of the data of the browser, %LOCALAPPDATA%\Spatia-desktop\WebView2. NULL for the folder next to the program */
static wchar_t *dataFolder( void )
{
   static const wchar_t tail[] = L"\\Spatia-desktop\\WebView2";
   DWORD                length = GetEnvironmentVariableW( L"LOCALAPPDATA", NULL, 0 );
   wchar_t             *folder;

   if( length == 0 )
      return NULL;

   folder = ( wchar_t * )webAlloc( ( length + sizeof( tail ) / sizeof( tail[ 0 ] ) ) * sizeof( wchar_t ) );
   GetEnvironmentVariableW( L"LOCALAPPDATA", folder, length );
   wcscat( folder, tail );

   return folder;
}

void driverWindowShow( WebDriverWindow *view )
{
   Handler *handler = handlerNew( &environmentMethods, view->hwnd );
   wchar_t *folder  = dataFolder();
   HRESULT  error;

   ShowWindow( view->hwnd, SW_SHOW );
   UpdateWindow( view->hwnd );
   error = createEnvironment( NULL, folder, NULL, ( void * )handler );
   handlerRelease( handler );
   free( folder );
   if( FAILED( error ) )
      fail( view->hwnd, "CreateCoreWebView2EnvironmentWithOptions", error );
}

/* The full path of an HTML file, relative to the folder of the program. NULL when there is no such file */
static wchar_t *pagePath( const wchar_t *name )
{
   wchar_t *program = ( wchar_t * )webAlloc( 32768 * sizeof( wchar_t ) );
   wchar_t *joined = NULL, *full = NULL, *slash;
   DWORD    length, attributes;

   if( PathIsRelativeW( name ) && GetModuleFileNameW( NULL, program, 32768 ) < 32768 )
   {
      slash = wcsrchr( program, L'\\' );
      if( slash != NULL )
         slash[ 1 ] = L'\0';

      joined = ( wchar_t * )webAlloc( ( wcslen( program ) + wcslen( name ) + 1 ) * sizeof( wchar_t ) );
      wcscpy( joined, program );
      wcscat( joined, name );
      name = joined;
   }

   length = GetFullPathNameW( name, 0, NULL, NULL );
   if( length > 0 )
   {
      full = ( wchar_t * )webAlloc( length * sizeof( wchar_t ) );
      GetFullPathNameW( name, length, full, NULL );
      attributes = GetFileAttributesW( full );
      if( attributes == INVALID_FILE_ATTRIBUTES || ( attributes & FILE_ATTRIBUTE_DIRECTORY ) )
      {
         free( full );
         full = NULL;
      }
   }

   free( joined );
   free( program );

   return full;
}

xBool driverWindowFile( WebDriverWindow *view, const char *file )
{
   wchar_t *name = wide( IIF( file != NULL, file, "" ) );
   wchar_t *path = pagePath( name );
   wchar_t *uri;
   DWORD    length;

   free( name );
   if( path == NULL )
      return F;

   /* An escaped character takes three characters in the URI */
   length = ( DWORD )wcslen( path ) * 3 + 16;
   uri    = ( wchar_t * )webAlloc( length * sizeof( wchar_t ) );
   if( FAILED( UrlCreateFromPathW( path, uri, &length, 0 ) ) )
   {
      free( path );
      free( uri );
      return F;
   }

   free( path );
   free( view->uri );
   free( view->html );
   view->uri  = uri;
   view->html = NULL;
   navigate( view );

   return T;
}

void driverWindowHtml( WebDriverWindow *view, const char *html )
{
   free( view->uri );
   free( view->html );
   view->uri  = NULL;
   view->html = wide( html );
   navigate( view );
}

void driverWindowPost( WebDriverWindow *view, const char *json )
{
   wchar_t *text;

   if( view->webview == NULL )
      return;

   text = wide( json );
   view->webview->lpVtbl->PostWebMessageAsJson( view->webview, text );
   free( text );
}

void driverWindowTitle( WebDriverWindow *view, const char *title )
{
   wchar_t *text = wide( title );

   SetWindowTextW( view->hwnd, text );
   free( text );
}

/* The attribute exists since Windows 10 2004, an older one keeps the light frame. Windows 10 paints the frame again only
   when its window becomes active or not */
void driverWindowDark( WebDriverWindow *view, xBool dark )
{
   typedef HRESULT( WINAPI * AttributeBlock )( HWND hwnd, DWORD attribute, LPCVOID value, DWORD size );
   static const DWORD    darkFrame = 20;
   static AttributeBlock setAttribute;
   HMODULE               manager;
   BOOL                  value  = IIF( dark, TRUE, FALSE );
   BOOL                  active = IIF( GetForegroundWindow() == view->hwnd, TRUE, FALSE );

   if( setAttribute == NULL )
   {
      manager = LoadLibraryW( L"dwmapi.dll" );
      if( manager != NULL )
         setAttribute = ( AttributeBlock )( uintptr_t )GetProcAddress( manager, "DwmSetWindowAttribute" );
   }

   if( setAttribute == NULL || FAILED( setAttribute( view->hwnd, darkFrame, &value, sizeof( value ) ) ) )
      return;

   DefWindowProcW( view->hwnd, WM_NCACTIVATE, !active, 0 );
   DefWindowProcW( view->hwnd, WM_NCACTIVATE, active, 0 );
}

/* A window closes at once, or after the page being handled */
void driverWindowClose( WebDriverWindow *view )
{
   if( handling > 0 )
      PostMessageW( view->hwnd, WM_CLOSE, 0, 0 );
   else
      DestroyWindow( view->hwnd );
}

xBool driverOwnThread( void )
{
   return IIF( GetCurrentThreadId() == uiThread, T, F );
}

xBool driverWake( WebDriverWindow *view )
{
   return IIF( PostMessageW( view->hwnd, WV2_WAKE, 0, 0 ), T, F );
}

void driverLock( void )
{
   AcquireSRWLockExclusive( &lock );
}

void driverUnlock( void )
{
   ReleaseSRWLockExclusive( &lock );
}

void driverPoll( double seconds )
{
   DWORD wait = INFINITE;
   MSG   message;

   if( seconds >= 0 && seconds * 1000.0 < ( double )INFINITE )
      wait = ( DWORD )( seconds * 1000.0 );

   if( !PeekMessageW( &message, NULL, 0, 0, PM_NOREMOVE ) )
      MsgWaitForMultipleObjectsEx( 0, NULL, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE );

   while( PeekMessageW( &message, NULL, 0, 0, PM_REMOVE ) )
   {
      if( message.message == WM_QUIT )
         continue;

      TranslateMessage( &message );
      DispatchMessageW( &message );
   }
}
