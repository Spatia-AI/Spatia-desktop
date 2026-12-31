#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spatia-desktop-internal.h"

/* The runtime of the page and its style sheet, built into the library. For a compiler without #embed, e.g. GCC before 15,
   the Makefile writes them as numbers */
#if defined( __clang__ )
   #pragma clang diagnostic push
   #pragma clang diagnostic ignored "-Wc23-extensions"
#endif
static const char script[] = {
#ifdef __has_embed
   #embed "../web/spatia-desktop.js"
#else
   #include "spatia-desktop.js.inc"
#endif
   , 0
};
static const char style[] = {
#ifdef __has_embed
   #embed "../web/spatia-desktop.css"
#else
   #include "spatia-desktop.css.inc"
#endif
   , 0
};
#if defined( __clang__ )
   #pragma clang diagnostic pop
#endif

static const char *kindNames[] = { "label", "button", "edit", "memo", "check", "combo", "browse", "column", "row", "split", "menu", "chat", "list", "choice", "account", "dialog" };

/* The open windows. The thread of the windows changes the list under driverLock(), another thread reads it so */
static WebWindow *windows;

/* Text being built, a JSON command for the page */
typedef struct
{
   char  *data;
   size_t length;
   size_t capacity;
} Json;

/* ---------------------------------------------------------------------------------------------
   Memory
   --------------------------------------------------------------------------------------------- */

void *webAlloc( size_t size )
{
   void *memory = malloc( IIF( size > 0, size, 1 ) );

   if( memory == NULL )
   {
      fputs( "Spatia-desktop: out of memory\n", stderr );
      exit( 1 );
   }

   return memory;
}

void *webRealloc( void *memory, size_t size )
{
   void *grown = realloc( memory, IIF( size > 0, size, 1 ) );

   if( grown == NULL )
   {
      fputs( "Spatia-desktop: out of memory\n", stderr );
      exit( 1 );
   }

   return grown;
}

char *webDup( const char *text )
{
   size_t length = strlen( IIF( text != NULL, text, "" ) );
   char  *copy   = ( char * )webAlloc( length + 1 );

   memcpy( copy, IIF( text != NULL, text, "" ), length + 1 );

   return copy;
}

/* ---------------------------------------------------------------------------------------------
   JSON
   --------------------------------------------------------------------------------------------- */

static void jsonAdd( Json *json, const char *text, size_t length )
{
   if( json->length + length + 1 > json->capacity )
   {
      json->capacity = ( json->length + length + 1 ) * 2;
      json->data     = ( char * )webRealloc( json->data, json->capacity );
   }

   memcpy( json->data + json->length, text, length );
   json->length += length;
   json->data[ json->length ] = '\0';
}

static void jsonText( Json *json, const char *text )
{
   jsonAdd( json, text, strlen( text ) );
}

/* A JSON string, null for NULL */
static void jsonString( Json *json, const char *text )
{
   const unsigned char *c;
   char                 escaped[ 8 ];

   if( text == NULL )
   {
      jsonText( json, "null" );
      return;
   }

   jsonText( json, "\"" );
   for( c = ( const unsigned char * )text; *c; ++c )
   {
      if( *c == '"' || *c == '\\' )
      {
         escaped[ 0 ] = '\\';
         escaped[ 1 ] = ( char )*c;
         jsonAdd( json, escaped, 2 );
      }
      else if( *c < 0x20 )
      {
         snprintf( escaped, sizeof( escaped ), "\\u%04x", *c );
         jsonText( json, escaped );
      }
      else
         jsonAdd( json, ( const char * )c, 1 );
   }

   jsonText( json, "\"" );
}

/* A number, null for NIL */
static void jsonNumber( Json *json, int number )
{
   char text[ 16 ];

   if( number == NIL )
   {
      jsonText( json, "null" );
      return;
   }

   snprintf( text, sizeof( text ), "%d", number );
   jsonText( json, text );
}

/* The name of the next field of an object */
static void jsonName( Json *json, const char *name )
{
   jsonText( json, ",\"" );
   jsonText( json, name );
   jsonText( json, "\":" );
}

/* The beginning of a command: {"cmd":command,"id":id */
static void jsonCommand( Json *json, const char *command, int id )
{
   jsonText( json, "{\"cmd\":" );
   jsonString( json, command );
   jsonName( json, "id" );
   jsonNumber( json, id );
}

/* ---------------------------------------------------------------------------------------------
   Commands for the page
   --------------------------------------------------------------------------------------------- */

/* Post JSON text to the page, or keep it until the page is ready. The text is taken */
static void post( WebWindow *window, char *json )
{
   if( !window->ready )
   {
      window->queue                     = ( char ** )webRealloc( window->queue, ( size_t )( window->queued + 1 ) * sizeof( char * ) );
      window->queue[ window->queued++ ] = json;
      return;
   }

   driverWindowPost( window->driver, json );
   free( json );
}

/* Finish a command and post it */
static void send( WebWindow *window, Json *json )
{
   jsonText( json, "}" );
   post( window, json->data );
}

/* A command setting one property of a control: {"cmd":"set","id":id,name: */
static void setBegin( Json *json, const WebControl *control, const char *name )
{
   jsonCommand( json, "set", control->id );
   jsonName( json, name );
}

static void setText( WebControl *control, const char *name, const char *text )
{
   Json json = { NULL, 0, 0 };

   setBegin( &json, control, name );
   jsonString( &json, text );
   send( control->window, &json );
}

static void setNumber( WebControl *control, const char *name, int number )
{
   Json json = { NULL, 0, 0 };

   setBegin( &json, control, name );
   jsonNumber( &json, number );
   send( control->window, &json );
}

static void setFlag( WebControl *control, const char *name, xBool flag )
{
   Json json = { NULL, 0, 0 };

   setBegin( &json, control, name );
   jsonText( &json, IIF( flag, "true", "false" ) );
   send( control->window, &json );
}

/* ---------------------------------------------------------------------------------------------
   Windows
   --------------------------------------------------------------------------------------------- */

const char *webRuntime( void )
{
   static char *runtime;
   Json         json = { NULL, 0, 0 };

   if( runtime == NULL )
   {
      jsonText( &json, script );
      jsonText( &json, "( " );
      jsonString( &json, style );
      jsonText( &json, " );\n" );
      runtime = json.data;
   }

   return runtime;
}

static xBool isOpen( const WebWindow *window )
{
   const WebWindow *open;

   for( open = windows; open != NULL; open = open->next )
   {
      if( open == window )
         return T;
   }

   return F;
}

static void controlFree( WebControl *control )
{
   int i;

   for( i = 0; i < control->columnCount; ++i )
      free( control->columns[ i ].heading );

   for( i = 0; i < control->messageCount; ++i )
      free( control->messages[ i ].text );

   control->window->controls[ control->id - 1 ] = NULL;
   free( control->columns );
   free( control->messages );
   free( control->items );
   free( control->text );
   free( control->value );
   free( control );
}

void webDestroyed( WebWindow *window )
{
   WebWindow **link;
   WebCall    *call, *next;
   int         i;

   driverLock();
   for( link = &windows; *link != NULL; link = &( *link )->next )
   {
      if( *link == window )
      {
         *link = window->next;
         break;
      }
   }

   call = window->calls;
   driverUnlock();

   for( i = 0; i < window->controlCount; ++i )
   {
      if( window->controls[ i ] != NULL )
         controlFree( window->controls[ i ] );
   }

   for( i = 0; i < window->queued; ++i )
      free( window->queue[ i ] );

   for( i = 0; i < WEB_TEXTS; ++i )
      free( window->texts[ i ] );

   free( window->controls );
   free( window->queue );
   free( window );

   /* The calls that did not make it free their cargo */
   for( ; call != NULL; call = next )
   {
      next = call->next;
      call->block( NULL, call->cargo );
      free( call );
   }
}

WebWindow *WebWindowNew( const char *title, int width, int height )
{
   WebWindow *window = ( WebWindow * )webAlloc( sizeof( WebWindow ) );

   memset( window, 0, sizeof( WebWindow ) );
   window->type = WEB_WINDOW;
   window->driver =
      driverWindowNew( window, IIF( title != NULL, title, "" ), IIF( width == NIL, 640, width ), IIF( height == NIL, 480, height ) );
   if( window->driver == NULL )
   {
      free( window );
      return NULL;
   }

   driverLock();
   window->next = windows;
   windows      = window;
   driverUnlock();

   return window;
}

/* A new page: the commands wait until it is ready */
xBool WebWindowOpen( WebWindow *window, const char *file )
{
   xBool ready = window->ready;

   window->ready = F;
   if( driverWindowFile( window->driver, file ) )
      return T;

   window->ready = ready;

   return F;
}

void WebWindowHtml( WebWindow *window, const char *html )
{
   window->ready = F;
   driverWindowHtml( window->driver, IIF( html != NULL, html, "" ) );
}

xBool WebWindowCall( WebWindow *window, WebCallBlock block, void *cargo )
{
   WebCall *call = ( WebCall * )webAlloc( sizeof( WebCall ) );
   xBool    taken;

   call->block = block;
   call->cargo = cargo;
   call->next  = NULL;

   /* While calls wait, the thread of the windows is woken already */
   driverLock();
   taken = IIF( block != NULL && isOpen( window ) && ( window->calls != NULL || driverWake( window->driver ) ), T, F );
   if( taken )
   {
      if( window->calls == NULL )
         window->calls = call;
      else
         window->lastCall->next = call;

      window->lastCall = call;
   }

   driverUnlock();
   if( !taken )
      free( call );

   return taken;
}

/* The next call gets its own waking before the block runs, because the block may handle events itself */
void webWoken( WebWindow *window )
{
   WebCall *call;

   driverLock();
   call = window->calls;
   if( call != NULL )
   {
      window->calls = call->next;
      if( window->calls != NULL )
         driverWake( window->driver );
   }

   driverUnlock();
   if( call != NULL )
   {
      call->block( window, call->cargo );
      free( call );
   }
}

/* JSON text of WebWindowSend() from another thread */
static void sendCall( WebWindow *window, void *cargo )
{
   if( window != NULL )
      post( window, ( char * )cargo );
   else
      free( cargo );
}

void WebWindowSend( WebWindow *window, const char *json )
{
   Json command = { NULL, 0, 0 };

   jsonText( &command, "{\"cmd\":\"user\",\"data\":" );
   jsonText( &command, IIF( json != NULL && *json, json, "null" ) );
   jsonText( &command, "}" );
   if( driverOwnThread() )
      post( window, command.data );
   else if( !WebWindowCall( window, sendCall, command.data ) )
      free( command.data );
}

void WebWindowOnMessage( WebWindow *window, WebMessageBlock block, void *cargo )
{
   window->onMessage    = block;
   window->messageCargo = cargo;
}

void WebWindowSetTitle( WebWindow *window, const char *title )
{
   driverWindowTitle( window->driver, IIF( title != NULL, title, "" ) );
}

/* Every new page begins light and English, so a page that is ready gets the theme and the texts of its window */
static void postTheme( WebWindow *window )
{
   static const char *themes[] = { "light", "dark", "system" };
   Json               json     = { NULL, 0, 0 };

   jsonText( &json, "{\"cmd\":\"theme\",\"value\":" );
   jsonString( &json, themes[ window->theme ] );
   send( window, &json );
}

void WebWindowSetTheme( WebWindow *window, WebTheme theme )
{
   window->theme = IIF( theme == WEB_THEME_DARK || theme == WEB_THEME_SYSTEM, theme, WEB_THEME_LIGHT );
   if( window->ready )
      postTheme( window );
}

static void postText( WebWindow *window, WebText which )
{
   static const char *names[] = { "send", "stop", "more", "rename", "delete", "sure", "close" };
   Json               json    = { NULL, 0, 0 };

   jsonText( &json, "{\"cmd\":\"text\",\"name\":" );
   jsonString( &json, names[ which ] );
   jsonName( &json, "value" );
   jsonString( &json, window->texts[ which ] );
   send( window, &json );
}

void WebWindowSetText( WebWindow *window, WebText which, const char *text )
{
   if( ( int )which < 0 || which >= WEB_TEXTS )
      return;

   free( window->texts[ which ] );
   window->texts[ which ] = webDup( text );
   if( window->ready )
      postText( window, which );
}

void *WebWindowGetCargo( const WebWindow *window )
{
   return window->cargo;
}

void WebWindowSetCargo( WebWindow *window, void *cargo )
{
   window->cargo = cargo;
}

void WebWindowRun( WebWindow *window )
{
   while( isOpen( window ) )
      WebPoll( -1 );
}

void WebWindowClose( WebWindow *window )
{
   driverWindowClose( window->driver );
}

xBool WebPoll( double seconds )
{
   WebWindow *window;

   for( window = windows; window != NULL; window = window->next )
   {
      if( !window->shown )
      {
         window->shown = T;
         driverWindowShow( window->driver );
      }
   }

   if( windows == NULL )
      return F;

   driverPoll( seconds );

   return IIF( windows != NULL, T, F );
}

/* ---------------------------------------------------------------------------------------------
   Messages of the page: spatia:ready, spatia:event:<id>:<event>:<value>, spatia:user:<json>,
   spatia:dark:<T or F>
   --------------------------------------------------------------------------------------------- */

static void ready( WebWindow *window )
{
   int i;

   window->ready = T;
   postTheme( window );
   for( i = 0; i < WEB_TEXTS; ++i )
   {
      if( window->texts[ i ] != NULL )
         postText( window, ( WebText )i );
   }

   for( i = 0; i < window->queued; ++i )
   {
      driverWindowPost( window->driver, window->queue[ i ] );
      free( window->queue[ i ] );
   }

   free( window->queue );
   window->queue  = NULL;
   window->queued = 0;
}

static void call( WebControl *control, const WebEvent *event )
{
   if( event->block != NULL )
      event->block( control, event->cargo );
}

static xBool isEvent( const char *name, size_t length, const char *event )
{
   return IIF( length == strlen( event ) && strncmp( name, event, length ) == 0, T, F );
}

/* value: the id of the item, a new line, its new text */
static void renameEvent( WebControl *list, const char *value )
{
   char *id   = webDup( value );
   char *text = strchr( id, '\n' );

   if( text != NULL && list->onRename != NULL )
   {
      *text++ = '\0';
      list->onRename( list, id, text, list->renameCargo );
   }

   free( id );
}

static void controlEvent( WebWindow *window, const char *text )
{
   WebControl *control;
   const char *name, *value;
   char       *end;
   size_t      length;
   long        id = strtol( text, &end, 10 );

   if( *end != ':' || id < 1 || id > window->controlCount || window->controls[ id - 1 ] == NULL )
      return;

   control = window->controls[ id - 1 ];
   name    = end + 1;
   value   = strchr( name, ':' );
   if( value == NULL )
      return;

   length = ( size_t )( value++ - name );
   if( isEvent( name, length, "click" ) )
      call( control, &control->onClick );
   else if( isEvent( name, length, "delete" ) )
   {
      if( control->onDelete != NULL )
         control->onDelete( control, value, control->deleteCargo );
   }
   else if( isEvent( name, length, "rename" ) )
      renameEvent( control, value );
   else if( isEvent( name, length, "item" ) )
   {
      control->number = atoi( value );
      if( control->number >= 1 && control->number <= control->itemCount )
         call( control, &control->items[ control->number - 1 ] );
   }
   else if( isEvent( name, length, "change" ) || isEvent( name, length, "enter" ) )
   {
      if( control->kind == WEB_EDIT || control->kind == WEB_MEMO || control->kind == WEB_CHAT || control->kind == WEB_LIST )
      {
         free( control->value );
         control->value = webDup( value );
      }
      else if( control->kind == WEB_CHECK )
         control->checked = IIF( *value == 'T', T, F );
      else
         control->number = atoi( value );

      call( control, IIF( *name == 'c', &control->onChange, &control->onEnter ) );
   }
}

void webReceived( WebWindow *window, const char *text )
{
   if( strcmp( text, "spatia:ready" ) == 0 )
      ready( window );
   else if( strncmp( text, "spatia:event:", 13 ) == 0 )
      controlEvent( window, text + 13 );
   else if( strncmp( text, "spatia:dark:", 12 ) == 0 )
      driverWindowDark( window->driver, IIF( text[ 12 ] == 'T', T, F ) );
   else if( strncmp( text, "spatia:user:", 12 ) == 0 && window->onMessage != NULL )
      window->onMessage( window, text + 12, window->messageCargo );
}

/* ---------------------------------------------------------------------------------------------
   Controls
   --------------------------------------------------------------------------------------------- */

/* A new control of parent, a window or a box, and the beginning of its create command. NULL without a parent */
static WebControl *controlNew( void *parent, WebKind kind, const char *text, Json *json )
{
   WebControl *control, *box = NULL;
   WebWindow  *window;

   if( parent == NULL )
      return NULL;

   if( *( const WebType * )parent == WEB_WINDOW )
      window = ( WebWindow * )parent;
   else
   {
      box    = ( WebControl * )parent;
      window = box->window;
   }

   control = ( WebControl * )webAlloc( sizeof( WebControl ) );
   memset( control, 0, sizeof( WebControl ) );
   control->type    = WEB_CONTROL;
   control->window  = window;
   control->parent  = box;
   control->kind    = kind;
   control->text    = webDup( text );
   control->value   = webDup( "" );
   window->controls = ( WebControl ** )webRealloc( window->controls, ( size_t )( window->controlCount + 1 ) * sizeof( WebControl * ) );
   window->controls[ window->controlCount++ ] = control;
   control->id                                = window->controlCount;

   jsonCommand( json, "create", control->id );
   jsonName( json, "kind" );
   jsonString( json, kindNames[ kind ] );
   if( box != NULL )
   {
      jsonName( json, "parent" );
      jsonNumber( json, box->id );
   }

   jsonName( json, "text" );
   jsonString( json, control->text );

   return control;
}

/* A control without more properties */
static WebControl *controlSimple( void *parent, WebKind kind, const char *text )
{
   Json        json    = { NULL, 0, 0 };
   WebControl *control = controlNew( parent, kind, text, &json );

   if( control != NULL )
      send( control->window, &json );

   return control;
}

WebControl *WebLabelNew( void *parent, const char *text )
{
   return controlSimple( parent, WEB_LABEL, text );
}

WebControl *WebButtonNew( void *parent, const char *text )
{
   return controlSimple( parent, WEB_BUTTON, text );
}

static WebControl *fieldNew( void *parent, WebKind kind, const char *value, const char *label, int rows )
{
   Json        json    = { NULL, 0, 0 };
   WebControl *control = controlNew( parent, kind, label, &json );

   if( control == NULL )
      return NULL;

   free( control->value );
   control->value = webDup( value );
   jsonName( &json, "value" );
   jsonString( &json, control->value );
   if( kind == WEB_MEMO )
   {
      jsonName( &json, "lines" );
      jsonNumber( &json, IIF( rows == NIL || rows < 1, 4, rows ) );
   }

   send( control->window, &json );

   return control;
}

WebControl *WebEditNew( void *parent, const char *value, const char *label )
{
   return fieldNew( parent, WEB_EDIT, value, label, 1 );
}

WebControl *WebMemoNew( void *parent, const char *value, const char *label, int rows )
{
   return fieldNew( parent, WEB_MEMO, value, label, rows );
}

WebControl *WebCheckNew( void *parent, const char *text, xBool checked )
{
   Json        json    = { NULL, 0, 0 };
   WebControl *control = controlNew( parent, WEB_CHECK, text, &json );

   if( control == NULL )
      return NULL;

   control->checked = checked;
   jsonName( &json, "value" );
   jsonText( &json, IIF( checked, "true", "false" ) );
   send( control->window, &json );

   return control;
}

/* The texts of a combo box or a choice as a field of a command */
static void jsonItems( Json *json, const char *items[], int count )
{
   int i;

   jsonText( json, "[" );
   for( i = 0; i < count; ++i )
   {
      if( i > 0 )
         jsonText( json, "," );

      jsonString( json, items[ i ] );
   }

   jsonText( json, "]" );
}

/* One of count texts, chosen from a list or from cards */
static WebControl *choiceNew( void *parent, WebKind kind, const char *items[], int count, const char *label, int selected )
{
   Json        json    = { NULL, 0, 0 };
   WebControl *control = controlNew( parent, kind, label, &json );

   if( control == NULL )
      return NULL;

   control->number = IIF( selected == NIL, 1, selected );
   jsonName( &json, "items" );
   jsonItems( &json, items, count );
   jsonName( &json, "value" );
   jsonNumber( &json, control->number );
   send( control->window, &json );

   return control;
}

WebControl *WebComboNew( void *parent, const char *items[], int count, const char *label, int selected )
{
   return choiceNew( parent, WEB_COMBO, items, count, label, selected );
}

WebControl *WebChoiceNew( void *parent, const char *items[], int count, const char *label, int selected )
{
   return choiceNew( parent, WEB_CHOICE, items, count, label, selected );
}

void WebControlSetItems( WebControl *control, const char *items[], int count )
{
   Json json = { NULL, 0, 0 };

   setBegin( &json, control, "items" );
   jsonItems( &json, items, count );
   jsonName( &json, "value" );
   jsonNumber( &json, control->number );
   send( control->window, &json );
}

WebControl *WebBrowseNew( void *parent, WebBrowseCountBlock count, WebBrowseCellBlock cell, void *cargo )
{
   WebControl *control = controlSimple( parent, WEB_BROWSE, "" );

   if( control != NULL )
   {
      control->count       = count;
      control->cell        = cell;
      control->browseCargo = cargo;
   }

   return control;
}

/* align: 0 left, 1 right, 2 center */
void WebBrowseAddColumn( WebControl *browse, const char *heading, int width, int align )
{
   Json       json = { NULL, 0, 0 };
   WebColumn *column;
   int        i;

   browse->columns = ( WebColumn * )webRealloc( browse->columns, ( size_t )( browse->columnCount + 1 ) * sizeof( WebColumn ) );
   column          = &browse->columns[ browse->columnCount++ ];
   column->heading = webDup( heading );
   column->width   = width;
   column->align   = IIF( align >= 0 && align <= 2, align, 0 );

   setBegin( &json, browse, "columns" );
   jsonText( &json, "[" );
   for( i = 0; i < browse->columnCount; ++i )
   {
      jsonText( &json, IIF( i > 0, ",{\"heading\":", "{\"heading\":" ) );
      jsonString( &json, browse->columns[ i ].heading );
      jsonName( &json, "width" );
      jsonNumber( &json, browse->columns[ i ].width );
      jsonName( &json, "align" );
      jsonNumber( &json, browse->columns[ i ].align );
      jsonText( &json, "}" );
   }

   jsonText( &json, "]" );
   send( browse->window, &json );
}

/* The page gets all rows again; the current row stays among them */
void WebBrowseRefresh( WebControl *browse )
{
   Json json = { NULL, 0, 0 };
   int  rows = IIF( browse->count != NULL, browse->count( browse, browse->browseCargo ), 0 );
   int  row, col;

   setBegin( &json, browse, "rows" );
   jsonText( &json, "[" );
   for( row = 1; row <= rows; ++row )
   {
      jsonText( &json, IIF( row > 1, ",[", "[" ) );
      for( col = 1; col <= browse->columnCount; ++col )
      {
         if( col > 1 )
            jsonText( &json, "," );

         jsonString( &json, IIF( browse->cell != NULL, browse->cell( browse, row, col, browse->browseCargo ), "" ) );
      }

      jsonText( &json, "]" );
   }

   jsonText( &json, "]" );
   if( browse->number > rows )
      browse->number = rows;

   jsonName( &json, "value" );
   jsonNumber( &json, browse->number );
   send( browse->window, &json );
}

WebControl *WebChatNew( void *parent, const char *placeholder )
{
   Json        json    = { NULL, 0, 0 };
   WebControl *control = controlNew( parent, WEB_CHAT, placeholder, &json );

   if( control == NULL )
      return NULL;

   jsonName( &json, "grow" );
   jsonText( &json, "true" );
   send( control->window, &json );

   return control;
}

/* A message by its number, NULL for a cleared one */
static WebChatMessage *messageOf( const WebControl *chat, int message )
{
   int index = message - chat->messagesCleared - 1;

   return IIF( index >= 0 && index < chat->messageCount, &chat->messages[ index ], NULL );
}

/* The length of text without a UTF-8 character cut at its end */
static size_t completeLength( const char *text, size_t length )
{
   size_t        back, need;
   unsigned char c;

   for( back = 1; back <= 3 && back <= length; ++back )
   {
      c = ( unsigned char )text[ length - back ];
      if( ( c & 0xC0 ) == 0x80 )
         continue;

      need = IIF( c >= 0xF0, 4, IIF( c >= 0xE0, 3, IIF( c >= 0xC0, 2, 1 ) ) );

      return IIF( need > back, length - back, length );
   }

   return length;
}

/* Add text to a message and to the command: the complete characters the page does not have yet */
static void messageText( WebChatMessage *message, const char *text, Json *json )
{
   size_t length = strlen( text );
   size_t complete;
   char   kept;

   if( message->length + length + 1 > message->capacity )
   {
      message->capacity = ( message->length + length + 1 ) * 2;
      message->text     = ( char * )webRealloc( message->text, message->capacity );
   }

   memcpy( message->text + message->length, text, length + 1 );
   message->length += length;

   complete                  = completeLength( message->text, message->length );
   kept                      = message->text[ complete ];
   message->text[ complete ] = '\0';
   jsonName( json, "text" );
   jsonString( json, message->text + IIF( message->sent < complete, message->sent, complete ) );
   message->text[ complete ] = kept;
   message->sent             = complete;
}

int WebChatAdd( WebControl *chat, WebRole role, const char *text )
{
   static const char *roles[] = { "user", "assistant", "error" };
   Json               json    = { NULL, 0, 0 };
   WebChatMessage    *message;
   int                number;

   if( chat->kind != WEB_CHAT )
      return 0;

   chat->messages = ( WebChatMessage * )webRealloc( chat->messages, ( size_t )( chat->messageCount + 1 ) * sizeof( WebChatMessage ) );
   message        = &chat->messages[ chat->messageCount++ ];
   number         = chat->messagesCleared + chat->messageCount;
   memset( message, 0, sizeof( WebChatMessage ) );

   jsonCommand( &json, "message", chat->id );
   jsonName( &json, "number" );
   jsonNumber( &json, number );
   jsonName( &json, "role" );
   jsonString( &json, roles[ IIF( role == WEB_ROLE_USER || role == WEB_ROLE_ERROR, role, WEB_ROLE_ASSISTANT ) ] );
   messageText( message, IIF( text != NULL, text, "" ), &json );
   send( chat->window, &json );

   return number;
}

void WebChatAppend( WebControl *chat, int message, const char *text )
{
   Json            json  = { NULL, 0, 0 };
   WebChatMessage *found = messageOf( chat, message );

   if( found == NULL || text == NULL || *text == '\0' )
      return;

   jsonCommand( &json, "append", chat->id );
   jsonName( &json, "number" );
   jsonNumber( &json, message );
   messageText( found, text, &json );
   send( chat->window, &json );
}

const char *WebChatGetText( const WebControl *chat, int message )
{
   const WebChatMessage *found = messageOf( chat, message );

   return IIF( found != NULL, found->text, "" );
}

void WebChatSetMark( WebControl *chat, int message, WebMark mark )
{
   Json json = { NULL, 0, 0 };

   if( messageOf( chat, message ) == NULL )
      return;

   jsonCommand( &json, "mark", chat->id );
   jsonName( &json, "number" );
   jsonNumber( &json, message );
   jsonName( &json, "mark" );
   jsonString( &json, IIF( mark == WEB_MARK_SURE, "sure", IIF( mark == WEB_MARK_GUESS, "guess", "" ) ) );
   send( chat->window, &json );
}

void WebChatSetBusy( WebControl *chat, xBool busy )
{
   setFlag( chat, "busy", busy );
}

void WebChatClear( WebControl *chat )
{
   Json json = { NULL, 0, 0 };
   int  i;

   for( i = 0; i < chat->messageCount; ++i )
      free( chat->messages[ i ].text );

   chat->messagesCleared += chat->messageCount;
   chat->messageCount = 0;
   jsonCommand( &json, "clear", chat->id );
   send( chat->window, &json );
}

WebControl *WebListNew( void *parent )
{
   Json        json    = { NULL, 0, 0 };
   WebControl *control = controlNew( parent, WEB_LIST, "", &json );

   if( control == NULL )
      return NULL;

   jsonName( &json, "grow" );
   jsonText( &json, "true" );
   send( control->window, &json );

   return control;
}

void WebListSet( WebControl *list, const char *ids[], const char *texts[], int count )
{
   Json json = { NULL, 0, 0 };
   int  i;

   setBegin( &json, list, "entries" );
   jsonText( &json, "[" );
   for( i = 0; i < count; ++i )
   {
      jsonText( &json, IIF( i > 0, ",{\"id\":", "{\"id\":" ) );
      jsonString( &json, IIF( ids[ i ] != NULL, ids[ i ], "" ) );
      jsonName( &json, "text" );
      jsonString( &json, IIF( texts[ i ] != NULL, texts[ i ], "" ) );
      jsonText( &json, "}" );
   }

   jsonText( &json, "]" );
   send( list->window, &json );
}

/* The page learns whether the items can be deleted, renamed */
void WebListOnDelete( WebControl *list, WebItemBlock block, void *cargo )
{
   list->onDelete    = block;
   list->deleteCargo = cargo;
   setFlag( list, "deletable", IIF( block != NULL, T, F ) );
}

void WebListOnRename( WebControl *list, WebRenameBlock block, void *cargo )
{
   list->onRename    = block;
   list->renameCargo = cargo;
   setFlag( list, "renamable", IIF( block != NULL, T, F ) );
}

WebControl *WebColumnNew( void *parent )
{
   return controlSimple( parent, WEB_COLUMN, "" );
}

WebControl *WebRowNew( void *parent )
{
   return controlSimple( parent, WEB_ROW, "" );
}

WebControl *WebSplitNew( void *parent, int position )
{
   Json        json    = { NULL, 0, 0 };
   WebControl *control = controlNew( parent, WEB_SPLIT, "", &json );

   if( control == NULL )
      return NULL;

   control->number = IIF( position == NIL, 300, position );
   jsonName( &json, "value" );
   jsonNumber( &json, control->number );
   send( control->window, &json );
   control->parts[ 0 ] = WebColumnNew( control );
   control->parts[ 1 ] = WebColumnNew( control );

   return control;
}

/* part 1 is the left part, 2 the right one */
WebControl *WebSplitPart( WebControl *split, int part )
{
   return IIF( part == 1 || part == 2, split->parts[ part - 1 ], NULL );
}

WebControl *WebMenuNew( WebWindow *window, const char *title )
{
   return controlSimple( window, WEB_MENU, title );
}

WebControl *WebAccountNew( void *parent, const char *name )
{
   return controlSimple( parent, WEB_ACCOUNT, name );
}

WebControl *WebDialogNew( WebWindow *window, const char *title )
{
   return controlSimple( window, WEB_DIALOG, title );
}

void WebMenuAdd( WebControl *menu, const char *text, const char *shortcut, WebEventBlock block, void *cargo )
{
   Json json = { NULL, 0, 0 };

   menu->items                            = ( WebEvent * )webRealloc( menu->items, ( size_t )( menu->itemCount + 1 ) * sizeof( WebEvent ) );
   menu->items[ menu->itemCount ].block   = block;
   menu->items[ menu->itemCount++ ].cargo = cargo;
   jsonCommand( &json, "item", menu->id );
   if( text != NULL )
   {
      jsonName( &json, "text" );
      jsonString( &json, text );
      jsonName( &json, "shortcut" );
      jsonString( &json, shortcut );
   }

   send( menu->window, &json );
}

void WebMenuAddSeparator( WebControl *menu )
{
   WebMenuAdd( menu, NULL, NULL, NULL, NULL );
}

void WebMenuSetText( WebControl *menu, int item, const char *text )
{
   Json json = { NULL, 0, 0 };

   setBegin( &json, menu, "item" );
   jsonNumber( &json, item );
   jsonName( &json, "itemText" );
   jsonString( &json, IIF( text != NULL, text, "" ) );
   send( menu->window, &json );
}

/* ---------------------------------------------------------------------------------------------
   Properties and events
   --------------------------------------------------------------------------------------------- */

const char *WebControlGetText( const WebControl *control )
{
   return control->text;
}

/* text may be the present text of the control */
void WebControlSetText( WebControl *control, const char *text )
{
   char *copy = webDup( text );

   free( control->text );
   control->text = copy;
   setText( control, "text", control->text );
}

const char *WebControlGetValue( const WebControl *control )
{
   return control->value;
}

/* value may be the present value of the control */
void WebControlSetValue( WebControl *control, const char *value )
{
   char *copy = webDup( value );

   free( control->value );
   control->value = copy;
   setText( control, "value", control->value );
}

int WebControlGetNumber( const WebControl *control )
{
   return control->number;
}

void WebControlSetNumber( WebControl *control, int number )
{
   control->number = number;
   setNumber( control, "value", number );
}

xBool WebControlGetChecked( const WebControl *control )
{
   return control->checked;
}

void WebControlSetChecked( WebControl *control, xBool checked )
{
   control->checked = checked;
   setFlag( control, "value", checked );
}

void WebControlSetEnabled( WebControl *control, xBool enabled )
{
   setFlag( control, "enabled", enabled );
}

void WebControlSetVisible( WebControl *control, xBool visible )
{
   setFlag( control, "visible", visible );
}

void WebControlSetSize( WebControl *control, int width, int height )
{
   Json json = { NULL, 0, 0 };

   setBegin( &json, control, "width" );
   jsonNumber( &json, width );
   jsonName( &json, "height" );
   jsonNumber( &json, height );
   send( control->window, &json );
}

void WebControlSetGrow( WebControl *control, xBool grow )
{
   setFlag( control, "grow", grow );
}

void WebControlFocus( WebControl *control )
{
   Json json = { NULL, 0, 0 };

   jsonCommand( &json, "focus", control->id );
   send( control->window, &json );
}

/* The control goes with the controls inside it */
static void destroyTree( WebControl *control )
{
   WebWindow *window = control->window;
   int        i;

   for( i = 0; i < window->controlCount; ++i )
   {
      if( window->controls[ i ] != NULL && window->controls[ i ]->parent == control )
         destroyTree( window->controls[ i ] );
   }

   controlFree( control );
}

void WebControlDestroy( WebControl *control )
{
   Json       json   = { NULL, 0, 0 };
   WebWindow *window = control->window;

   jsonCommand( &json, "destroy", control->id );
   destroyTree( control );
   send( window, &json );
}

void *WebControlGetCargo( const WebControl *control )
{
   return control->cargo;
}

void WebControlSetCargo( WebControl *control, void *cargo )
{
   control->cargo = cargo;
}

WebWindow *WebControlGetWindow( const WebControl *control )
{
   return control->window;
}

void WebControlOnClick( WebControl *control, WebEventBlock block, void *cargo )
{
   control->onClick.block = block;
   control->onClick.cargo = cargo;
}

void WebControlOnChange( WebControl *control, WebEventBlock block, void *cargo )
{
   control->onChange.block = block;
   control->onChange.cargo = cargo;
}

/* The page learns whether Enter of a memo goes to the program */
void WebControlOnEnter( WebControl *control, WebEventBlock block, void *cargo )
{
   control->onEnter.block = block;
   control->onEnter.cargo = cargo;
   setFlag( control, "enter", IIF( block != NULL, T, F ) );
}
