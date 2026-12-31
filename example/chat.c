/* Chats with a pretended model: the answer is written piece by piece in another thread, so the window works all the time
   and the button stops the answer. The list on the left opens, renames and deletes the talks, kept only in memory */

#ifndef _POSIX_C_SOURCE
   #define _POSIX_C_SOURCE 200809L
#endif

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "spatia-desktop.h"

/* The model gives so many bytes at a time, as a real one does: a piece may end inside a character */
#define PIECE 3

/* A talk: its messages in turn. The number of the talk is its id in the list */
typedef struct
{
   WebRole role;
   char   *text;
} Message;

typedef struct
{
   int      number;
   char    *title; /* NULL: the first question */
   Message *messages;
   int      count;
} Talk;

static WebWindow  *window;
static WebControl *list;
static WebControl *chat;

/* The talks, the oldest first; current: the number of the open one, 0 for a new one without messages */
static Talk *talks;
static int   talkCount;
static int   lastNumber;
static int   current;

/* The thread of the model and the answer it writes. The thread of the windows changes them only while it does not run */
static pthread_t  model;
static xBool      running;
static atomic_int stopped;
static char      *question;
static int        answer;

typedef struct
{
   int  message;
   char text[ PIECE + 1 ];
} Piece;

/* ---------------------------------------------------------------------------------------------
   The talks
   --------------------------------------------------------------------------------------------- */

static void *grow( void *memory, size_t size )
{
   memory = realloc( memory, size );
   if( memory == NULL )
      exit( 1 );

   return memory;
}

static char *copyOf( const char *text )
{
   size_t size = strlen( text ) + 1;

   return ( char * )memcpy( grow( NULL, size ), text, size );
}

/* A talk by its number, NULL when there is none */
static Talk *talkOf( int number )
{
   for( int i = 0; i < talkCount; ++i )
      if( talks[ i ].number == number )
         return &talks[ i ];

   return NULL;
}

/* Keep a message in the open talk. The first message begins the talk */
static void keep( WebRole role, const char *text )
{
   Talk *talk = talkOf( current );

   if( talk == NULL )
   {
      talks   = ( Talk * )grow( talks, ( size_t )( talkCount + 1 ) * sizeof( Talk ) );
      talk    = &talks[ talkCount++ ];
      current = ++lastNumber;
      *talk   = ( Talk ){ current, NULL, NULL, 0 };
   }

   talk->messages                  = ( Message * )grow( talk->messages, ( size_t )( talk->count + 1 ) * sizeof( Message ) );
   talk->messages[ talk->count++ ] = ( Message ){ role, copyOf( text ) };
}

static void forget( Talk *talk )
{
   for( int i = 0; i < talk->count; ++i )
      free( talk->messages[ i ].text );

   free( talk->messages );
   free( talk->title );
   --talkCount;
   memmove( talk, talk + 1, ( size_t )( &talks[ talkCount ] - talk ) * sizeof( Talk ) );
}

/* The list of the talks, the newest first */
static void showList( void )
{
   size_t       room  = ( size_t )talkCount + 1;
   char       ( *numbers )[ 16 ] = grow( NULL, room * sizeof( *numbers ) );
   const char **ids   = ( const char ** )grow( NULL, room * sizeof( char * ) );
   const char **texts = ( const char ** )grow( NULL, room * sizeof( char * ) );
   char         open[ 16 ];

   for( int i = 0; i < talkCount; ++i )
   {
      const Talk *talk = &talks[ talkCount - 1 - i ];

      snprintf( numbers[ i ], sizeof( numbers[ i ] ), "%d", talk->number );
      ids[ i ]   = numbers[ i ];
      texts[ i ] = IIF( talk->title != NULL, talk->title, talk->messages[ 0 ].text );
   }

   snprintf( open, sizeof( open ), "%d", current );
   WebListSet( list, ids, texts, talkCount );
   WebControlSetValue( list, IIF( current > 0, open, "" ) );
   free( numbers );
   free( ids );
   free( texts );
}

/* End the answer being written: what is written so far stays in the talk */
static void endAnswer( void )
{
   if( !running )
      return;

   atomic_store( &stopped, 1 );
   pthread_join( model, NULL );
   running = F;
   keep( WEB_ROLE_ASSISTANT, WebChatGetText( chat, answer ) );
   WebChatSetBusy( chat, F );
}

/* ---------------------------------------------------------------------------------------------
   In the thread of the windows, called by the model. window is NULL when it closed in the meantime
   --------------------------------------------------------------------------------------------- */

static void written( WebWindow *open, void *cargo )
{
   Piece *piece = ( Piece * )cargo;

   if( open != NULL )
      WebChatAppend( chat, piece->message, piece->text );

   free( piece );
}

/* cargo: the number of the answer, because another one may be written already */
static void finished( WebWindow *open, void *cargo )
{
   if( open != NULL && ( int )( intptr_t )cargo == answer )
      endAnswer();
}

/* ---------------------------------------------------------------------------------------------
   In the thread of the model
   --------------------------------------------------------------------------------------------- */

/* Write text to the answer. F when the user stopped it or the window is closed */
static xBool writeText( const char *text )
{
   const struct timespec pause = { 0, 20 * 1000 * 1000 };
   size_t                left  = strlen( text );

   while( left > 0 )
   {
      Piece *piece;
      size_t size = IIF( left < PIECE, left, PIECE );

      nanosleep( &pause, NULL );
      if( atomic_load( &stopped ) )
         return F;

      piece = ( Piece * )malloc( sizeof( Piece ) );
      if( piece == NULL )
         return F;

      piece->message = answer;
      memcpy( piece->text, text, size );
      piece->text[ size ] = '\0';
      if( !WebWindowCall( window, written, piece ) )
      {
         free( piece );
         return F;
      }

      text += size;
      left -= size;
   }

   return T;
}

static void *think( void *cargo )
{
   UNUSED( cargo );
   if( writeText( "You asked: “" ) && writeText( question ) )
      writeText( "”\n\nI am not a model, only an example. A real one would write its answer here, piece by piece, and the "
                 "window would still scroll, resize and take the next question. Press ■ to stop me." );

   WebWindowCall( window, finished, ( void * )( intptr_t )answer );

   return NULL;
}

/* ---------------------------------------------------------------------------------------------
   The events of the window
   --------------------------------------------------------------------------------------------- */

static void asked( WebControl *control, void *cargo )
{
   UNUSED( cargo );
   if( running )
      return;

   free( question );
   question = copyOf( WebControlGetValue( control ) );
   keep( WEB_ROLE_USER, question );
   showList();
   WebChatAdd( chat, WEB_ROLE_USER, question );
   answer = WebChatAdd( chat, WEB_ROLE_ASSISTANT, "" );
   atomic_store( &stopped, 0 );
   if( pthread_create( &model, NULL, think, NULL ) != 0 )
   {
      WebChatAdd( chat, WEB_ROLE_ERROR, "The model did not start" );
      return;
   }

   running = T;
   WebChatSetBusy( chat, T );
}

static void stop( WebControl *control, void *cargo )
{
   UNUSED( control );
   UNUSED( cargo );
   atomic_store( &stopped, 1 );
}

static void newChat( WebControl *control, void *cargo )
{
   UNUSED( control );
   UNUSED( cargo );
   endAnswer();
   current = 0;
   WebChatClear( chat );
   showList();
   WebControlFocus( chat );
}

static void opened( WebControl *control, void *cargo )
{
   const Talk *talk;

   UNUSED( cargo );
   endAnswer();
   current = atoi( WebControlGetValue( control ) );
   talk    = talkOf( current );
   WebChatClear( chat );
   for( int i = 0; talk != NULL && i < talk->count; ++i )
      WebChatAdd( chat, talk->messages[ i ].role, talk->messages[ i ].text );
}

static void deleted( WebControl *control, const char *id, void *cargo )
{
   Talk *talk = talkOf( atoi( id ) );

   if( talk == NULL )
      return;

   if( talk->number == current )
      newChat( control, cargo );

   forget( talk );
   showList();
}

static void renamed( WebControl *control, const char *id, const char *text, void *cargo )
{
   Talk *talk = talkOf( atoi( id ) );

   UNUSED( control );
   UNUSED( cargo );
   if( talk == NULL )
      return;

   free( talk->title );
   talk->title = IIF( *text != '\0', copyOf( text ), NULL );
   showList();
}

static void quit( WebControl *control, void *cargo )
{
   UNUSED( cargo );
   WebWindowClose( WebControlGetWindow( control ) );
}

int main( void )
{
   WebControl *menu, *split, *side;

   window = WebWindowNew( "Chat", 960, 640 );
   if( window == NULL )
   {
      fputs( "The browser of the system is missing\n", stderr );
      return 1;
   }

   menu = WebMenuNew( window, "File" );
   WebMenuAdd( menu, "New chat", "Ctrl+N", newChat, NULL );
   WebMenuAddSeparator( menu );
   WebMenuAdd( menu, "Quit", "Ctrl+Q", quit, NULL );

   split = WebSplitNew( window, 250 );
   side  = WebSplitPart( split, 1 );
   WebControlOnClick( WebButtonNew( side, "New chat" ), newChat, NULL );
   list = WebListNew( side );
   WebControlOnChange( list, opened, NULL );
   WebListOnRename( list, renamed, NULL );
   WebListOnDelete( list, deleted, NULL );

   chat = WebChatNew( WebSplitPart( split, 2 ), "Ask a question" );
   WebControlOnEnter( chat, asked, NULL );
   WebControlOnClick( chat, stop, NULL );
   WebControlFocus( chat );
   WebWindowRun( window );

   /* The window closed during an answer: the model ends before the program does */
   atomic_store( &stopped, 1 );
   if( running )
      pthread_join( model, NULL );

   while( talkCount > 0 )
      forget( &talks[ talkCount - 1 ] );

   free( talks );
   free( question );

   return 0;
}
