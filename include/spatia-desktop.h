#ifndef SPATIA_DESKTOP_H
#define SPATIA_DESKTOP_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#ifndef XBOOL_DEFINED
   #define XBOOL_DEFINED

   typedef enum xBool
   {
      F = 0,
      T = ( !0 )
   } xBool;
#endif

#define SPATIA_DESKTOP_VERSION_MAJOR      0
#define SPATIA_DESKTOP_VERSION_MINOR      0
#define SPATIA_DESKTOP_VERSION_RELEASE    0
#define SPATIA_DESKTOP_VERSION_STATUS     "Alfa"
#define SPATIA_DESKTOP_VERSION_TEXT_( n ) #n
#define SPATIA_DESKTOP_VERSION_TEXT( n )  SPATIA_DESKTOP_VERSION_TEXT_( n )

#define NIL ( -2147483647 - 1 )

#define IIF( condition, trueValue, falseValue ) ( ( condition ) ? ( trueValue ) : ( falseValue ) )

#ifndef UNUSED
   #define UNUSED( n ) ( ( void )( n ) )
#endif

   typedef struct WebWindow  WebWindow;
   typedef struct WebControl WebControl;

   typedef void ( *WebMessageBlock )( WebWindow *window, const char *json, void *cargo );
   typedef void ( *WebEventBlock )( WebControl *control, void *cargo );
   typedef int  ( *WebBrowseCountBlock )( WebControl *browse, void *cargo );

   typedef const char *( *WebBrowseCellBlock )( WebControl *browse, int row, int col, void *cargo );

   /* An item of a list, by its id */
   typedef void ( *WebItemBlock )( WebControl *list, const char *id, void *cargo );
   /* The user gave an item another text, "" when the field was empty */
   typedef void ( *WebRenameBlock )( WebControl *list, const char *id, const char *text, void *cargo );

   /* Work for the thread of the windows, see WebWindowCall() */
   typedef void ( *WebCallBlock )( WebWindow *window, void *cargo );

   /* The colors of a window: those of the system change with it */
   typedef enum
   {
      WEB_THEME_LIGHT,
      WEB_THEME_DARK,
      WEB_THEME_SYSTEM
   } WebTheme;

   /* The texts the library itself shows, English until WebWindowSetText() */
   typedef enum
   {
      WEB_TEXT_SEND,
      WEB_TEXT_STOP,
      WEB_TEXT_MORE,
      WEB_TEXT_RENAME,
      WEB_TEXT_DELETE,
      WEB_TEXT_SURE, /* "Delete?", before an item is deleted */
      WEB_TEXT_CLOSE,
      WEB_TEXTS
   } WebText;

   /* Whose a message of a chat is */
   typedef enum
   {
      WEB_ROLE_USER,
      WEB_ROLE_ASSISTANT,
      WEB_ROLE_ERROR
   } WebRole;

   typedef enum
   {
      WEB_MARK_NONE,
      WEB_MARK_SURE,
      WEB_MARK_GUESS
   } WebMark;

   /* ---------------------------------------------------------------------------------------------
      Windows
      --------------------------------------------------------------------------------------------- */

   WebWindow *WebWindowNew( const char *title, int width, int height );
   /* Show an HTML file; a relative path counts from the folder of the program. F when there is no such file */
   xBool WebWindowOpen( WebWindow *window, const char *file );
   /* Show HTML text given by the program, e.g. a page built into it */
   void WebWindowHtml( WebWindow *window, const char *html );
   /* Send JSON text to the page, which gets it in window.spatia.onmessage. It waits until the page is ready. Any thread */
   void WebWindowSend( WebWindow *window, const char *json );
   /* Run block later in the thread of the windows. Any thread, e.g. one that writes an answer; the blocks run in the
      order of the calls. F when the window is closed: the block does not run. After T it runs once; with window NULL when
      the window closed in the meantime, then it only frees its cargo */
   xBool WebWindowCall( WebWindow *window, WebCallBlock block, void *cargo );
   /* The block that receives the messages of the page */
   void  WebWindowOnMessage( WebWindow *window, WebMessageBlock block, void *cargo );
   void  WebWindowSetTitle( WebWindow *window, const char *title );
   /* A new window is light */
   void  WebWindowSetTheme( WebWindow *window, WebTheme theme );
   /* One of the texts of the library in the language of the program */
   void  WebWindowSetText( WebWindow *window, WebText which, const char *text );
   void *WebWindowGetCargo( const WebWindow *window );
   void  WebWindowSetCargo( WebWindow *window, void *cargo );
   /* Show the window and run until it closes */
   void WebWindowRun( WebWindow *window );
   /* Close the window; a running one closes after the current event */
   void WebWindowClose( WebWindow *window );

   /* Show the windows not shown yet and handle their events, waiting at most seconds (0: do not wait, -1: wait for an event). F when no
      window is open. A loop of the program, e.g. writing an answer, calls it between its steps */
   xBool WebPoll( double seconds );

   /* ---------------------------------------------------------------------------------------------
      Controls. The parent is a window or a box: a column, a row, a part of a split
      --------------------------------------------------------------------------------------------- */

   WebControl *WebLabelNew( void *parent, const char *text );
   WebControl *WebButtonNew( void *parent, const char *text );
   /* An edit field of one line with label above it */
   WebControl *WebEditNew( void *parent, const char *value, const char *label );
   /* An edit field of lines: it grows with its text up to rows lines, then a scroll bar. Enter runs OnEnter,
      Shift+Enter makes a new line. Without OnEnter Enter makes a new line too */
   WebControl *WebMemoNew( void *parent, const char *value, const char *label, int rows );
   WebControl *WebCheckNew( void *parent, const char *text, xBool checked );
   /* A drop-down list of count texts; selected counts from 1 */
   WebControl *WebComboNew( void *parent, const char *items[], int count, const char *label, int selected );
   /* The same as cards one beside another. A text may have lines, e.g. a sign above a name */
   WebControl *WebChoiceNew( void *parent, const char *items[], int count, const char *label, int selected );
   /* Other texts for a combo box or a choice; the chosen number stays */
   void WebControlSetItems( WebControl *control, const char *items[], int count );
   /* A table: the program gives the number of rows and the text of each cell */
   WebControl *WebBrowseNew( void *parent, WebBrowseCountBlock count, WebBrowseCellBlock cell, void *cargo );
   void        WebBrowseAddColumn( WebControl *browse, const char *heading, int width, int align );
   void        WebBrowseRefresh( WebControl *browse );

   /* A chat: the messages, a field for a question under them and a button. It takes the room the parent leaves. Enter or
      the button runs OnEnter, WebControlGetValue() is the question; the program adds it to the messages itself. While the
      chat is busy, the button runs OnClick: stop the answer */
   WebControl *WebChatNew( void *parent, const char *placeholder );
   /* Add a message. Its number, never used again, even after WebChatClear() */
   int WebChatAdd( WebControl *chat, WebRole role, const char *text );
   /* Add text at the end of a message. A UTF-8 character may come in parts. A cleared message ignores it */
   void WebChatAppend( WebControl *chat, int message, const char *text );
   /* The whole text of a message, valid until it changes; "" for a cleared one */
   const char *WebChatGetText( const WebControl *chat, int message );
   /* A delicate frame around a message: green for sure, orange for a guess */
   void        WebChatSetMark( WebControl *chat, int message, WebMark mark );
   void        WebChatSetBusy( WebControl *chat, xBool busy );
   void        WebChatClear( WebControl *chat );

   /* A list to choose from, e.g. the talks of a chat. It takes the room the parent leaves. An item has an id, which the
      program gives and the user does not see, and a text. WebControlGetValue() is the id of the chosen item, "" for none;
      OnChange runs when the user chooses another one */
   WebControl *WebListNew( void *parent );
   /* Show count items instead of the present ones. The chosen id stays chosen */
   void WebListSet( WebControl *list, const char *ids[], const char *texts[], int count );
   /* With a block an item has a menu where the user deletes or renames it: before the deletion the menu asks once more. The
      program changes the list itself, with WebListSet() */
   void WebListOnDelete( WebControl *list, WebItemBlock block, void *cargo );
   void WebListOnRename( WebControl *list, WebRenameBlock block, void *cargo );

   /* Boxes: a column puts its controls one under another, a row one beside another. A split has two parts, columns,
      with a line the mouse drags; position is the width of the left part */
   WebControl *WebColumnNew( void *parent );
   WebControl *WebRowNew( void *parent );
   WebControl *WebSplitNew( void *parent, int position );
   WebControl *WebSplitPart( WebControl *split, int part );

   /* The menu bar: a menu with items, or a command of the bar with OnClick. shortcut, e.g. "Ctrl+N", runs the item */
   WebControl *WebMenuNew( WebWindow *window, const char *title );
   void        WebMenuAdd( WebControl *menu, const char *text, const char *shortcut, WebEventBlock block, void *cargo );
   void        WebMenuAddSeparator( WebControl *menu );
   /* Another text for an item, counted from 1 with the separators */
   void WebMenuSetText( WebControl *menu, int item, const char *text );

   /* The user of the program: the first letter in a circle, the name and a menu that opens upwards, for the bottom of a side
      bar. WebMenuAdd() adds its items */
   WebControl *WebAccountNew( void *parent, const char *name );

   /* A dialog over the window, a column for controls under a title. Hidden until WebControlSetVisible(). The user closes it
      with the cross, Esc or a click beside it, then OnChange runs */
   WebControl *WebDialogNew( WebWindow *window, const char *title );

   /* ---------------------------------------------------------------------------------------------
      Properties and events of every control
      --------------------------------------------------------------------------------------------- */

   /* The text of a label, a button, a check box, the label of a field, the title of a menu or a dialog, the name of an account */
   const char *WebControlGetText( const WebControl *control );
   void        WebControlSetText( WebControl *control, const char *text );
   /* The text of an edit field or a memo, the question of a chat, the id of the chosen item of a list */
   const char *WebControlGetValue( const WebControl *control );
   void        WebControlSetValue( WebControl *control, const char *value );
   /* The number of a control: the chosen item of a combo box or of a choice, the current row of a browse, the position of a split */
   int   WebControlGetNumber( const WebControl *control );
   void  WebControlSetNumber( WebControl *control, int number );
   xBool WebControlGetChecked( const WebControl *control );
   void  WebControlSetChecked( WebControl *control, xBool checked );
   void  WebControlSetEnabled( WebControl *control, xBool enabled );
   void  WebControlSetVisible( WebControl *control, xBool visible );
   /* The size in logical pixels, NIL for its own size. Grow takes the room the parent leaves */
   void       WebControlSetSize( WebControl *control, int width, int height );
   void       WebControlSetGrow( WebControl *control, xBool grow );
   void       WebControlFocus( WebControl *control );
   void       WebControlDestroy( WebControl *control );
   void      *WebControlGetCargo( const WebControl *control );
   void       WebControlSetCargo( WebControl *control, void *cargo );
   WebWindow *WebControlGetWindow( const WebControl *control );

   void WebControlOnClick( WebControl *control, WebEventBlock block, void *cargo );
   void WebControlOnChange( WebControl *control, WebEventBlock block, void *cargo );
   /* Enter in a memo, a question of a chat */
   void WebControlOnEnter( WebControl *control, WebEventBlock block, void *cargo );

#ifdef __cplusplus
}
#endif

#endif
