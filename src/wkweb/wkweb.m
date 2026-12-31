/* The driver of macOS: WKWebView, the browser Safari built into the system, in a window of Cocoa. macOS 11 or later.
   Memory is counted by hand, without ARC, because the objects live in a C structure */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The headers one by one: WebKit.h brings the old WebKit too, whose names begin with Web as well */
#import <Cocoa/Cocoa.h>
#import <WebKit/WKContentWorld.h>
#import <WebKit/WKFrameInfo.h>
#import <WebKit/WKNavigationDelegate.h>
#import <WebKit/WKOpenPanelParameters.h>
#import <WebKit/WKScriptMessage.h>
#import <WebKit/WKScriptMessageHandler.h>
#import <WebKit/WKUIDelegate.h>
#import <WebKit/WKUserContentController.h>
#import <WebKit/WKUserScript.h>
#import <WebKit/WKWebView.h>
#import <WebKit/WKWebViewConfiguration.h>

#include "spatia-desktop-internal.h"

/* The object that gets the events of a window. Work that waits keeps it, so view is NULL once the window is gone */
@interface SpatiaDesktopEvents : NSObject <NSWindowDelegate, WKNavigationDelegate, WKScriptMessageHandler, WKUIDelegate>
{
@public
   WebDriverWindow *view;
}
@end

/* The object that gets Quit of the menu of the program */
@interface SpatiaDesktopProgram : NSObject <NSApplicationDelegate>
@end

/* A window with its browser, which shows the page of uri or html */
struct WebDriverWindow
{
   NSWindow            *window;
   WKWebView           *webview;
   SpatiaDesktopEvents *events;
   WebWindow           *owner;
   NSURL               *uri;
   NSString            *html;
   xBool                shown;
};

/* The page of a window without its own page */
static NSString *const blank = @"<!doctype html><html><head><meta charset=\"utf-8\"></head><body></body></html>";

static xBool started;
/* More than 0 while the page of a window is handled: a window closes after it */
static int             handling;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

/* ---------------------------------------------------------------------------------------------
   Helpers
   --------------------------------------------------------------------------------------------- */

/* UTF-8 text as an NSString, a wrong byte becomes U+FFFD */
static NSString *string( const char *text )
{
   NSString        *whole = [NSString stringWithUTF8String:text];
   NSMutableString *repaired;
   NSString        *character;
   size_t           left, length;

   if( whole != nil )
      return whole;

   repaired = [NSMutableString string];
   for( left = strlen( text ); left > 0; left -= length, text += length )
   {
      character = nil;
      for( length = 1; length <= 4 && length <= left; ++length )
      {
         character = [[[NSString alloc] initWithBytes:text length:length encoding:NSUTF8StringEncoding] autorelease];
         if( character != nil )
            break;
      }

      if( character == nil )
      {
         character = @"\uFFFD";
         length    = 1;
      }

      [repaired appendString:character];
   }

   return repaired;
}

/* End the waiting of driverPoll(): Cocoa returns from it only for an event, not for a message of a page or a timer */
static void stir( void )
{
   NSEvent *event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                       location:NSZeroPoint
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:0
                                        context:nil
                                        subtype:0
                                          data1:0
                                          data2:0];

   [NSApp postEvent:event atStart:NO];
}

/* Run action later in the thread of the windows, unless the window is gone by then. Any thread. A timer, because it runs
   also while another action handles events itself; the main queue would wait */
static xBool later( WebDriverWindow *view, void ( *action )( WebDriverWindow *view ) )
{
   SpatiaDesktopEvents *events = view->events;
   CFRunLoopTimerRef    timer;

   timer = CFRunLoopTimerCreateWithHandler( NULL, CFAbsoluteTimeGetCurrent(), 0, 0, 0, ^( CFRunLoopTimerRef fired ) {
      UNUSED( fired );
      if( events->view != NULL )
         action( events->view );

      stir();
   } );
   if( timer == NULL )
      return F;

   CFRunLoopAddTimer( CFRunLoopGetMain(), timer, kCFRunLoopCommonModes );
   CFRunLoopWakeUp( CFRunLoopGetMain() );
   CFRelease( timer );

   return T;
}

/* ---------------------------------------------------------------------------------------------
   Closing
   --------------------------------------------------------------------------------------------- */

/* The window closes, by the user or by the program. Cocoa may still use its objects in the current event, so they are
   released after it. After webDestroyed() no thread wakes the window any more */
static void destroyed( WebDriverWindow *view )
{
   WKUserContentController *controller = view->webview.configuration.userContentController;

   view->events->view = NULL;
   [view->webview removeObserver:view->events forKeyPath:@"title"];
   [NSApp removeObserver:view->events forKeyPath:@"effectiveAppearance"];
   [controller removeScriptMessageHandlerForName:@"spatia"];
   [controller removeAllUserScripts];
   view->webview.navigationDelegate = nil;
   view->webview.UIDelegate         = nil;
   view->window.delegate            = nil;
   [view->webview stopLoading];

   webDestroyed( view->owner );

   [view->webview autorelease];
   [view->window autorelease];
   [view->events autorelease];
   [view->uri release];
   [view->html release];
   free( view );
   stir();
}

static void closeNow( WebDriverWindow *view )
{
   NSWindow *window = view->window;

   window.delegate = nil;
   [window close];
   destroyed( view );
}

static void postClose( WebDriverWindow *view )
{
   later( view, closeNow );
}

/* ---------------------------------------------------------------------------------------------
   Events of the window and of the browser
   --------------------------------------------------------------------------------------------- */

/* The page keeps the colors of the system, not those of the frame, so its theme "system" sees the right ones */
static void followSystem( WebDriverWindow *view )
{
   view->webview.appearance = NSApp.effectiveAppearance;
}

@implementation SpatiaDesktopEvents

- (void)windowWillClose:(NSNotification *)notification
{
   UNUSED( notification );
   if( view != NULL )
      destroyed( view );
}

/* The title of the page of a file becomes the title of the window. A page without a title leaves it */
- (void)observeValueForKeyPath:(NSString *)path ofObject:(id)object change:(NSDictionary *)change context:(void *)context
{
   UNUSED( object );
   UNUSED( change );
   UNUSED( context );
   if( view == NULL )
      return;

   if( [path isEqualToString:@"effectiveAppearance"] )
      followSystem( view );
   else if( view->uri != nil && view->webview.title.length > 0 )
      view->window.title = view->webview.title;
}

/* A message of the page, text, goes to the common part */
- (void)userContentController:(WKUserContentController *)controller didReceiveScriptMessage:(WKScriptMessage *)message
{
   NSMutableData *text;

   UNUSED( controller );
   if( view == NULL || ![message.body isKindOfClass:[NSString class]] )
      return;

   /* Lossy, because a string of JavaScript may have half of a character */
   text = [[[( NSString * )message.body dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES] mutableCopy] autorelease];
   [text appendBytes:"" length:1];
   ++handling;
   webReceived( view->owner, ( const char * )text.bytes );
   --handling;
   stir();
}

/* window.close() of the page closes the window */
- (void)webViewDidClose:(WKWebView *)webview
{
   UNUSED( webview );
   if( view != NULL )
      postClose( view );
}

/* The browser failed: the error goes to stderr and the window closes */
- (void)webViewWebContentProcessDidTerminate:(WKWebView *)webview
{
   UNUSED( webview );
   fprintf( stderr, "Spatia-desktop: the process of WebKit ended\n" );
   if( view != NULL )
      postClose( view );
}

/* WKWebView leaves alert(), confirm(), prompt() and the choice of a file to the program */
- (void)webView:(WKWebView *)webview
   runJavaScriptAlertPanelWithMessage:(NSString *)message
                     initiatedByFrame:(WKFrameInfo *)frame
                    completionHandler:(void ( ^ )( void ))done
{
   NSAlert *alert = [[[NSAlert alloc] init] autorelease];

   UNUSED( webview );
   UNUSED( frame );
   alert.messageText = message;
   [alert runModal];
   done();
}

- (void)webView:(WKWebView *)webview
   runJavaScriptConfirmPanelWithMessage:(NSString *)message
                       initiatedByFrame:(WKFrameInfo *)frame
                      completionHandler:(void ( ^ )( BOOL result ))done
{
   NSAlert *alert = [[[NSAlert alloc] init] autorelease];

   UNUSED( webview );
   UNUSED( frame );
   alert.messageText = message;
   [alert addButtonWithTitle:@"OK"];
   [alert addButtonWithTitle:@"Cancel"];
   done( [alert runModal] == NSAlertFirstButtonReturn );
}

- (void)webView:(WKWebView *)webview
   runJavaScriptTextInputPanelWithPrompt:(NSString *)prompt
                             defaultText:(NSString *)text
                        initiatedByFrame:(WKFrameInfo *)frame
                       completionHandler:(void ( ^ )( NSString *result ))done
{
   NSAlert     *alert = [[[NSAlert alloc] init] autorelease];
   NSTextField *field = [[[NSTextField alloc] initWithFrame:NSMakeRect( 0, 0, 260, 24 )] autorelease];

   UNUSED( webview );
   UNUSED( frame );
   field.stringValue                  = IIF( text != nil, text, @"" );
   alert.messageText                  = prompt;
   alert.accessoryView                = field;
   alert.window.initialFirstResponder = field;
   [alert addButtonWithTitle:@"OK"];
   [alert addButtonWithTitle:@"Cancel"];
   done( IIF( [alert runModal] == NSAlertFirstButtonReturn, field.stringValue, nil ) );
}

- (void)webView:(WKWebView *)webview
   runOpenPanelWithParameters:(WKOpenPanelParameters *)parameters
             initiatedByFrame:(WKFrameInfo *)frame
            completionHandler:(void ( ^ )( NSArray<NSURL *> *files ))done
{
   NSOpenPanel *panel = [NSOpenPanel openPanel];

   UNUSED( webview );
   UNUSED( frame );
   panel.allowsMultipleSelection = parameters.allowsMultipleSelection;
   panel.canChooseDirectories    = parameters.allowsDirectories;
   panel.canChooseFiles          = !parameters.allowsDirectories;
   done( IIF( [panel runModal] == NSModalResponseOK, panel.URLs, nil ) );
}

@end

@implementation SpatiaDesktopProgram

/* Quit closes the windows, then WebWindowRun() returns and the program ends itself. Cocoa would end it at once */
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)application
{
   for( NSWindow *window in application.windows )
   {
      if( [( id )window.delegate isKindOfClass:[SpatiaDesktopEvents class]] )
         postClose( ( ( SpatiaDesktopEvents * )window.delegate )->view );
   }

   return NSTerminateCancel;
}

@end

/* ---------------------------------------------------------------------------------------------
   Windows
   --------------------------------------------------------------------------------------------- */

static NSMenu *menuNew( NSMenu *bar, NSString *title )
{
   NSMenuItem *item = [[[NSMenuItem alloc] initWithTitle:title action:NULL keyEquivalent:@""] autorelease];
   NSMenu     *menu = [[[NSMenu alloc] initWithTitle:title] autorelease];

   item.submenu = menu;
   [bar addItem:item];

   return menu;
}

/* The menu of the program at the top of the screen. The keys of a field, e.g. Cmd+C and Cmd+V, work only through it */
static void menuBar( void )
{
   NSString *name = [NSProcessInfo processInfo].processName;
   NSMenu   *bar  = [[[NSMenu alloc] initWithTitle:@""] autorelease];
   NSMenu   *menu;

   menu = menuNew( bar, name );
   [menu addItemWithTitle:[@"Hide " stringByAppendingString:name] action:@selector( hide: ) keyEquivalent:@"h"];
   [menu addItem:[NSMenuItem separatorItem]];
   [menu addItemWithTitle:[@"Quit " stringByAppendingString:name] action:@selector( terminate: ) keyEquivalent:@"q"];

   menu = menuNew( bar, @"Edit" );
   [menu addItemWithTitle:@"Undo" action:@selector( undo: ) keyEquivalent:@"z"];
   [menu addItemWithTitle:@"Redo" action:@selector( redo: ) keyEquivalent:@"Z"];
   [menu addItem:[NSMenuItem separatorItem]];
   [menu addItemWithTitle:@"Cut" action:@selector( cut: ) keyEquivalent:@"x"];
   [menu addItemWithTitle:@"Copy" action:@selector( copy: ) keyEquivalent:@"c"];
   [menu addItemWithTitle:@"Paste" action:@selector( paste: ) keyEquivalent:@"v"];
   [menu addItemWithTitle:@"Select All" action:@selector( selectAll: ) keyEquivalent:@"a"];

   menu = menuNew( bar, @"Window" );
   [menu addItemWithTitle:@"Minimize" action:@selector( performMiniaturize: ) keyEquivalent:@"m"];
   [menu addItemWithTitle:@"Close" action:@selector( performClose: ) keyEquivalent:@"w"];

   NSApp.mainMenu = bar;
}

/* Cocoa, for a program with or without a bundle. F outside of the main thread, the only one where Cocoa has windows. A
   program that uses Cocoa itself keeps its delegate and its menu */
static xBool start( void )
{
   if( ![NSThread isMainThread] )
      return F;

   if( started )
      return T;

   [NSApplication sharedApplication];
   [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
   if( NSApp.delegate == nil )
      NSApp.delegate = [[SpatiaDesktopProgram alloc] init];

   if( NSApp.mainMenu == nil )
      menuBar();

   if( !NSApp.running )
      [NSApp finishLaunching];

   started = T;

   return T;
}

/* The browser keeps its data in the folder that macOS gives the program, in ~/Library */
WebDriverWindow *driverWindowNew( WebWindow *owner, const char *title, int width, int height )
{
   @autoreleasepool
   {
      static const NSWindowStyleMask windowStyle =
         NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
      NSRect                  page = NSMakeRect( 0, 0, width, height );
      WebDriverWindow        *view;
      WKWebViewConfiguration *configuration;
      WKUserScript           *runtime;

      if( !start() )
         return NULL;

      view = ( WebDriverWindow * )webAlloc( sizeof( WebDriverWindow ) );
      memset( view, 0, sizeof( WebDriverWindow ) );
      view->owner        = owner;
      view->events       = [[SpatiaDesktopEvents alloc] init];
      view->events->view = view;

      configuration = [[[WKWebViewConfiguration alloc] init] autorelease];
      runtime       = [[[WKUserScript alloc] initWithSource:string( webRuntime() )
                                        injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                     forMainFrameOnly:YES] autorelease];
      [configuration.userContentController addUserScript:runtime];
      [configuration.userContentController addScriptMessageHandler:view->events name:@"spatia"];

      view->webview                    = [[WKWebView alloc] initWithFrame:page configuration:configuration];
      view->webview.navigationDelegate = view->events;
      view->webview.UIDelegate         = view->events;
      [view->webview addObserver:view->events forKeyPath:@"title" options:0 context:NULL];
      [NSApp addObserver:view->events forKeyPath:@"effectiveAppearance" options:0 context:NULL];
      followSystem( view );

      view->window = [[NSWindow alloc] initWithContentRect:page styleMask:windowStyle backing:NSBackingStoreBuffered defer:NO];
      view->window.releasedWhenClosed         = NO;
      view->window.tabbingMode                = NSWindowTabbingModeDisallowed;
      view->window.titlebarAppearsTransparent = YES;
      view->window.contentView                = view->webview;
      view->window.delegate                   = view->events;
      view->window.title                      = string( title );
      driverWindowDark( view, F );
      [view->window center];

      return view;
   }
}

/* A page of a file reads the files of its folder and of the folders in it, no others */
static void navigate( WebDriverWindow *view )
{
   if( !view->shown )
      return;

   if( view->uri != nil )
      [view->webview loadFileURL:view->uri allowingReadAccessToURL:[view->uri URLByDeletingLastPathComponent]];
   else
      [view->webview loadHTMLString:IIF( view->html != nil, view->html, blank ) baseURL:nil];
}

/* The first window brings the program to the front: started in a terminal it would stay behind it */
void driverWindowShow( WebDriverWindow *view )
{
   static xBool active;

   @autoreleasepool
   {
      [view->window makeKeyAndOrderFront:nil];
      [view->window makeFirstResponder:view->webview];
      if( !active )
      {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
         [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
         active = T;
      }

      view->shown = T;
      navigate( view );
   }
}

/* The full path of an HTML file, relative to the folder of the program. nil when there is no such file */
static NSString *pagePath( NSString *name )
{
   NSString *program = [[NSBundle mainBundle].executablePath stringByResolvingSymlinksInPath];
   NSString *full    = name;
   BOOL      folder  = NO;

   if( !name.absolutePath )
      full = [[program stringByDeletingLastPathComponent] stringByAppendingPathComponent:name];

   full = [full stringByStandardizingPath];
   if( ![[NSFileManager defaultManager] fileExistsAtPath:full isDirectory:&folder] || folder )
      return nil;

   return full;
}

xBool driverWindowFile( WebDriverWindow *view, const char *file )
{
   @autoreleasepool
   {
      NSString *path = pagePath( string( IIF( file != NULL, file, "" ) ) );

      if( path == nil )
         return F;

      [view->uri release];
      [view->html release];
      view->uri  = [[NSURL fileURLWithPath:path isDirectory:NO] retain];
      view->html = nil;
      navigate( view );

      return T;
   }
}

void driverWindowHtml( WebDriverWindow *view, const char *html )
{
   @autoreleasepool
   {
      [view->uri release];
      [view->html release];
      view->uri  = nil;
      view->html = [string( html ) retain];
      navigate( view );
   }
}

/* The text goes to the page as an argument, so it is never run as a script */
void driverWindowPost( WebDriverWindow *view, const char *json )
{
   @autoreleasepool
   {
      [view->webview callAsyncJavaScript:@"window.spatia.receive( JSON.parse( json ) );"
                               arguments:@{ @"json" : string( json ) }
                                 inFrame:nil
                          inContentWorld:[WKContentWorld pageWorld]
                       completionHandler:nil];
   }
}

void driverWindowTitle( WebDriverWindow *view, const char *title )
{
   @autoreleasepool
   {
      view->window.title = string( title );
   }
}

/* The frame has the color of the page, --sd-side of web/spatia-desktop.css: #16191d or #ebeff3 */
void driverWindowDark( WebDriverWindow *view, xBool dark )
{
   @autoreleasepool
   {
      view->window.appearance = [NSAppearance appearanceNamed:IIF( dark, NSAppearanceNameDarkAqua, NSAppearanceNameAqua )];
      view->window.backgroundColor =
         IIF( dark, [NSColor colorWithSRGBRed:0x16 / 255.0 green:0x19 / 255.0 blue:0x1d / 255.0 alpha:1],
              [NSColor colorWithSRGBRed:0xeb / 255.0 green:0xef / 255.0 blue:0xf3 / 255.0 alpha:1] );
   }
}

/* A window closes at once, or after the page being handled */
void driverWindowClose( WebDriverWindow *view )
{
   @autoreleasepool
   {
      if( handling > 0 )
         postClose( view );
      else
         closeNow( view );
   }
}

/* ---------------------------------------------------------------------------------------------
   The thread of the windows
   --------------------------------------------------------------------------------------------- */

xBool driverOwnThread( void )
{
   return IIF( pthread_main_np() != 0, T, F );
}

static void woken( WebDriverWindow *view )
{
   ++handling;
   webWoken( view->owner );
   --handling;
}

xBool driverWake( WebDriverWindow *view )
{
   @autoreleasepool
   {
      return later( view, woken );
   }
}

void driverLock( void )
{
   pthread_mutex_lock( &lock );
}

void driverUnlock( void )
{
   pthread_mutex_unlock( &lock );
}

void driverPoll( double seconds )
{
   @autoreleasepool
   {
      NSDate  *until = IIF( seconds < 0, [NSDate distantFuture], [NSDate dateWithTimeIntervalSinceNow:seconds] );
      NSEvent *event;

      /* Without waiting Cocoa may look only at its events: the messages of the pages and the timers get their turn */
      if( seconds == 0 )
         CFRunLoopRunInMode( kCFRunLoopDefaultMode, 0, YES );

      event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until inMode:NSDefaultRunLoopMode dequeue:YES];
      while( event != nil )
      {
         [NSApp sendEvent:event];
         event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                    untilDate:[NSDate distantPast]
                                       inMode:NSDefaultRunLoopMode
                                      dequeue:YES];
      }

      [NSApp updateWindows];
   }
}
