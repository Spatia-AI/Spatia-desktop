#ifndef SPATIA_DESKTOP_INTERNAL_H
#define SPATIA_DESKTOP_INTERNAL_H

#include "spatia-desktop.h"

/* ---------------------------------------------------------------------------------------------
   The common part keeps the windows and their controls, builds the commands for the page and reads its events.
   A driver, one folder of src, shows the page in the browser of its system
   --------------------------------------------------------------------------------------------- */

/* The first field of a window and of a control: a parent given as void * tells what it is */
typedef enum
{
   WEB_WINDOW  = 0x57454257,
   WEB_CONTROL = 0x57454243
} WebType;

typedef enum
{
   WEB_LABEL,
   WEB_BUTTON,
   WEB_EDIT,
   WEB_MEMO,
   WEB_CHECK,
   WEB_COMBO,
   WEB_BROWSE,
   WEB_COLUMN,
   WEB_ROW,
   WEB_SPLIT,
   WEB_MENU,
   WEB_CHAT,
   WEB_LIST,
   WEB_CHOICE,
   WEB_ACCOUNT,
   WEB_DIALOG
} WebKind;

/* A block with its cargo */
typedef struct
{
   WebEventBlock block;
   void         *cargo;
} WebEvent;

typedef struct
{
   char *heading;
   int   width;
   int   align;
} WebColumn;

/* A message of a chat. The page has the first sent bytes of the text, the rest is a character not complete yet */
typedef struct
{
   char  *text;
   size_t length;
   size_t capacity;
   size_t sent;
} WebChatMessage;

/* A block of WebWindowCall() waiting for the thread of the windows */
typedef struct WebCall
{
   WebCallBlock    block;
   void           *cargo;
   struct WebCall *next;
} WebCall;

/* The window of a driver, known only to the driver */
typedef struct WebDriverWindow WebDriverWindow;

struct WebControl
{
   WebType     type;
   WebWindow  *window;
   int         id;
   WebKind     kind;
   WebControl *parent;
   char       *text;
   char       *value;
   int         number;
   xBool       checked;
   void       *cargo;
   WebEvent    onClick;
   WebEvent    onChange;
   WebEvent    onEnter;
   /* The items of a menu, a separator without a block */
   WebEvent *items;
   int       itemCount;
   /* A browse: its rows come from the program */
   WebBrowseCountBlock count;
   WebBrowseCellBlock  cell;
   void               *browseCargo;
   WebColumn          *columns;
   int                 columnCount;
   /* The two parts of a split */
   WebControl *parts[ 2 ];
   /* A chat: its messages and the number of the messages cleared before them */
   WebChatMessage *messages;
   int             messageCount;
   int             messagesCleared;
   /* A list: the blocks that delete and rename an item */
   WebItemBlock   onDelete;
   void          *deleteCargo;
   WebRenameBlock onRename;
   void          *renameCargo;
};

struct WebWindow
{
   WebType          type;
   WebDriverWindow *driver;
   WebMessageBlock  onMessage;
   void            *messageCargo;
   WebTheme         theme;
   char            *texts[ WEB_TEXTS ]; /* NULL for the English one */
   void            *cargo;
   /* The controls by number, NULL for a destroyed one */
   WebControl **controls;
   int          controlCount;
   /* Commands waiting until the page is ready */
   char     **queue;
   int        queued;
   xBool      ready;
   xBool      shown;
   /* The blocks of WebWindowCall(), the oldest first. Any thread adds them, under driverLock() */
   WebCall   *calls;
   WebCall   *lastCall;
   WebWindow *next;
};

/* ---------------------------------------------------------------------------------------------
   The common part, for the drivers
   --------------------------------------------------------------------------------------------- */

/* The runtime of the page, web/spatia-desktop.js called with web/spatia-desktop.css: a script for every page */
const char *webRuntime( void );
/* A message of the page, UTF-8 text */
void webReceived( WebWindow *window, const char *text );
/* The window is gone: its controls and the window are freed */
void webDestroyed( WebWindow *window );
/* The thread of the windows woken by driverWake(): run the oldest block of WebWindowCall() */
void webWoken( WebWindow *window );

/* Memory: the end of the program when it runs out */
void *webAlloc( size_t size );
void *webRealloc( void *memory, size_t size );
char *webDup( const char *text );

/* ---------------------------------------------------------------------------------------------
   A driver
   --------------------------------------------------------------------------------------------- */

/* A hidden window for owner; NULL when the browser of the system is missing */
WebDriverWindow *driverWindowNew( WebWindow *owner, const char *title, int width, int height );
/* Show the window and start its browser */
void driverWindowShow( WebDriverWindow *window );
/* Show an HTML file, a path relative to the folder of the program. F when there is no such file */
xBool driverWindowFile( WebDriverWindow *window, const char *file );
void  driverWindowHtml( WebDriverWindow *window, const char *html );
/* Post JSON text to the ready page */
void driverWindowPost( WebDriverWindow *window, const char *json );
void driverWindowTitle( WebDriverWindow *window, const char *title );
void driverWindowClose( WebDriverWindow *window );
/* The frame of the window dark as its page, or light */
void driverWindowDark( WebDriverWindow *window, xBool dark );
/* Whether the caller runs in the thread of the windows */
xBool driverOwnThread( void );
/* Make the thread of the windows run webWoken(), later. Any thread, under driverLock(). F when it fails */
xBool driverWake( WebDriverWindow *window );
/* The lock of the list of the windows and of their calls */
void driverLock( void );
void driverUnlock( void );
/* Handle the events of the system, waiting at most seconds; a negative value waits for an event */
void driverPoll( double seconds );

#endif
