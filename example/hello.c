#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spatia-desktop.h"

/* Enter in the memo: the text goes to the history above it */
static void sent( WebControl *memo, void *cargo )
{
   WebControl *history = ( WebControl * )cargo;
   const char *before  = WebControlGetText( history );
   const char *text    = WebControlGetValue( memo );
   size_t      size    = strlen( before ) + strlen( text ) + 2;
   char       *all;

   if( *text == '\0' )
      return;

   all = ( char * )malloc( size );
   if( all == NULL )
      return;

   snprintf( all, size, "%s\n%s", before, text );
   WebControlSetText( history, all );
   free( all );
   WebControlSetValue( memo, "" );
}

static void quit( WebControl *control, void *cargo )
{
   UNUSED( cargo );
   WebWindowClose( WebControlGetWindow( control ) );
}

int main( void )
{
   WebWindow  *window = WebWindowNew( "Spatia-desktop", 800, 600 );
   WebControl *menu, *history, *memo;

   if( window == NULL )
   {
      fputs( "The browser of the system is missing\n", stderr );
      return 1;
   }

   menu = WebMenuNew( window, "File" );
   WebMenuAdd( menu, "Quit", "Ctrl+Q", quit, NULL );
   history = WebLabelNew( window, "Hello" );
   WebControlSetGrow( history, T );
   memo = WebMemoNew( window, "", NULL, 4 );
   WebControlOnEnter( memo, sent, history );
   WebControlFocus( memo );
   WebWindowRun( window );

   return 0;
}
