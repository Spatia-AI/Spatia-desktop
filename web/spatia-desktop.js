/*
 *
 */

"use strict";

( style =>
{
   const aligns = [ "left", "right", "center" ];
   const controls = new Map();

   // The shortcuts of the items of the menus: { keys, id, number }
   const shortcuts = [];

   // The client area of the controls and the menu bar above it, made at the first control and the first menu
   let client = null;
   let menubar = null;

   // The open menu, null when all menus are closed
   let openMenu = null;

   // The bridge to the program: WebView2 on Windows, WebKit on Linux and macOS
   const webview = window.chrome?.webview;
   const post = webview ? text => webview.postMessage( text ) : text => window.webkit.messageHandlers.spatia.postMessage( text );

   // The page and the program: send() gives JSON to OnMessage of the window, onmessage gets WebWindowSend(). A driver
   // without messages of its own gives the commands to receive()
   window.spatia = { send: data => post( "spatia:user:" + JSON.stringify( data ) ), onmessage: null, receive: receive };

   // Tell the program an event of a control: spatia:event:<id>:<event>:<value>
   function tell( id, event, value )
   {
      post( `spatia:event:${id}:${event}:${value ?? ""}` );
   }

   // The theme of the window: light, dark or system. The program paints the frame of the window like the page
   const systemDark = window.matchMedia( "(prefers-color-scheme: dark)" );
   let theme = "light";

   function showTheme()
   {
      const dark = theme === "dark" || ( theme === "system" && systemDark.matches );

      document.documentElement.classList.toggle( "sd-dark", dark );
      post( "spatia:dark:" + ( dark ? "T" : "F" ) );
   }

   // The texts of the library itself, which the program may give in its language
   const texts = { send: "Send", stop: "Stop", more: "More", rename: "Rename", delete: "Delete", sure: "Delete?", close: "Close" };

   function showTexts()
   {
      for( const control of controls.values() )
      {
         if( control.kind === "chat" )
            updateChat( control );
      }

      document.querySelectorAll( ".sd-dialog-cross" ).forEach( cross => cross.title = texts.close );
      document.querySelectorAll( ".sd-item-more" ).forEach( more => more.title = texts.more );
   }

   // The area of the controls under the menu bar, a column
   function clientArea()
   {
      if( !client )
      {
         client = document.createElement( "main" );
         client.className = "sd-client sd-column";
         document.body.append( client );
         document.body.classList.add( "sd-has-controls" );
      }

      return client;
   }

   // The menu bar at the top of the window
   function menuBar()
   {
      if( !menubar )
      {
         menubar = document.createElement( "nav" );
         menubar.className = "sd-menubar";
         document.body.prepend( menubar );
         document.body.classList.add( "sd-has-menu" );
      }

      return menubar;
   }

   // A key as a shortcut is written, e.g. CTRL+SHIFT+N, F2, DEL
   function keyName( ctrl, alt, shift, key )
   {
      const names = { DELETE: "DEL", INSERT: "INS", ESCAPE: "ESC", PAGEUP: "PGUP", PAGEDOWN: "PGDN", " ": "SPACE" };
      const upper = key.toUpperCase();

      return ( ctrl ? "CTRL+" : "" ) + ( alt ? "ALT+" : "" ) + ( shift ? "SHIFT+" : "" ) + ( names[ upper ] ?? upper );
   }

   // A shortcut of the program in the form of keyName(), e.g. "Shift+Ctrl+n" as CTRL+SHIFT+N
   function shortcutName( text )
   {
      const parts = text.toUpperCase().split( "+" );
      const key = parts.pop();

      return keyName( parts.includes( "CTRL" ), parts.includes( "ALT" ), parts.includes( "SHIFT" ), key );
   }

   // A field: its caption, the label given by the program, above its input element
   function field( input )
   {
      const element = document.createElement( "div" );
      const caption = document.createElement( "span" );

      caption.className = "sd-caption";
      input.className = "sd-input";
      element.append( caption, input );
      return element;
   }

   // A memo grows with its text up to its lines, then it scrolls
   function fit( input )
   {
      if( input.offsetParent === null )
         return;

      const look = getComputedStyle( input );
      const frame = parseFloat( look.borderTopWidth ) + parseFloat( look.borderBottomWidth );
      const most = input.lines * parseFloat( look.lineHeight ) + parseFloat( look.paddingTop ) +
                   parseFloat( look.paddingBottom ) + frame;

      input.style.height = "auto";

      const need = input.scrollHeight + frame;

      input.style.height = Math.min( need, most ) + "px";
      input.style.overflowY = need > most ? "auto" : "hidden";
   }

   function fitAll()
   {
      document.querySelectorAll( "textarea.sd-input" ).forEach( fit );
   }

   // Whether an element shows its end, or has no scroll bar
   function atEnd( element )
   {
      return element.scrollHeight - element.scrollTop - element.clientHeight < 2;
   }

   // Set the text of a label. A label with a scroll bar at its end stays there when the text gets longer at the end
   function labelText( element, text )
   {
      const old = element.textContent;
      const follow = atEnd( element );

      element.textContent = text;
      if( follow && old !== "" && text.startsWith( old ) )
         element.scrollTop = element.scrollHeight;
   }

   // Whether a key reloads the page or leaves it. The controls live only in the page, so they would be lost
   function leavesPage( event )
   {
      const key = event.key.toUpperCase();

      return key === "F5" || key === "BROWSERREFRESH" || key === "BROWSERBACK" || key === "BROWSERFORWARD" ||
             ( event.ctrlKey && !event.altKey && key === "R" ) ||
             ( event.altKey && !event.ctrlKey && ( key === "ARROWLEFT" || key === "ARROWRIGHT" ) );
   }

   /* ---- Menus ---- */

   // The items of a menu that can be chosen
   function menuItems( menu )
   {
      return Array.from( menu.querySelectorAll( ".sd-menu-item:not(:disabled)" ) );
   }

   // Open a menu with items, closing the open one. With focusItem the first item gets the focus
   function openMenuOf( menu, focusItem )
   {
      if( openMenu && openMenu !== menu )
         closeMenu();

      menu.classList.add( "open" );
      openMenu = menu;
      if( focusItem )
         menuItems( menu )[ 0 ]?.focus();
   }

   // Close the open menu. With focusTitle its title gets the focus
   function closeMenu( focusTitle )
   {
      if( !openMenu )
         return;

      openMenu.classList.remove( "open" );
      if( focusTitle )
         openMenu.firstChild.focus();

      openMenu = null;
   }

   // Go to the menu at offset from this one: a menu with items opens, a command of the bar gets the focus
   function switchMenu( menu, offset, focusItem )
   {
      if( menu.parentElement !== menubar )
         return;

      const menus = Array.from( menubar.children );
      const next = menus[ ( menus.indexOf( menu ) + offset + menus.length ) % menus.length ];

      if( next.lastChild.childElementCount === 0 )
      {
         closeMenu();
         next.firstChild.focus();
         return;
      }

      openMenuOf( next, focusItem );
      if( !focusItem )
         next.firstChild.focus();
   }

   // The keys of the title of a menu: Down opens it, Up too, Left and Right go to the next menu, Esc closes it
   function menuTitleKey( menu, event )
   {
      const moves = { ArrowLeft: -1, ArrowRight: 1 };

      if( ( event.key === "ArrowDown" || event.key === "ArrowUp" ) && menu.lastChild.childElementCount )
         openMenuOf( menu, true );
      else if( event.key in moves )
         switchMenu( menu, moves[ event.key ], false );
      else if( event.key === "Escape" )
         closeMenu();
      else
         return;

      event.preventDefault();
   }

   // The keys of the items of a menu: Up, Down, Home and End move, Left and Right go to the next menu, Esc closes
   function menuItemKey( menu, event )
   {
      const items = menuItems( menu );
      const index = items.indexOf( document.activeElement );
      const moves = { ArrowDown: index + 1, ArrowUp: index - 1 + items.length, Home: 0, End: items.length - 1 };

      if( items.length === 0 )
         return;

      if( event.key in moves )
         items[ moves[ event.key ] % items.length ].focus();
      else if( event.key === "ArrowLeft" || event.key === "ArrowRight" )
         switchMenu( menu, event.key === "ArrowLeft" ? -1 : 1, true );
      else if( event.key === "Escape" )
         closeMenu( true );
      else
      {
         if( event.key === "Tab" )
            closeMenu();

         return;
      }

      event.preventDefault();
   }

   // Add an item to a menu, a separator without text. Its number counts the separators too, as the program does
   function addItem( control, command )
   {
      const items = control.element.lastChild;
      const number = items.childElementCount + 1;

      if( command.text == null )
      {
         const line = document.createElement( "div" );

         line.className = "sd-menu-separator";
         items.append( line );
         return;
      }

      const item = document.createElement( "button" );
      const label = document.createElement( "span" );

      item.type = "button";
      item.className = "sd-menu-item";
      item.tabIndex = -1;
      label.textContent = command.text;
      item.append( label );
      if( command.shortcut )
      {
         const keys = document.createElement( "span" );

         keys.className = "sd-menu-shortcut";
         keys.textContent = command.shortcut;
         item.append( keys );
         shortcuts.push( { keys: shortcutName( command.shortcut ), id: command.id, number: number } );
      }

      item.onclick = () =>
      {
         closeMenu();
         tell( command.id, "item", number );
      };
      items.append( item );
   }

   /* ---- Browses ---- */

   // The rows of a browse
   function rowsOf( element )
   {
      return element.querySelector( "tbody" ).rows;
   }

   // The number of the current row of a browse, 0 for none
   function currentRow( element )
   {
      const row = element.querySelector( "tbody tr.current" );

      return row ? row.sectionRowIndex + 1 : 0;
   }

   // Mark a row of a browse as the current one and scroll it into view. 0 marks none
   function markRow( element, number )
   {
      const rows = rowsOf( element );

      element.querySelector( "tbody tr.current" )?.classList.remove( "current" );
      if( number >= 1 && number <= rows.length )
      {
         rows[ number - 1 ].classList.add( "current" );
         rows[ number - 1 ].scrollIntoView( { block: "nearest" } );
      }
   }

   // The user moves to another row of a browse. The program learns its number
   function moveRow( id, element, number )
   {
      const count = rowsOf( element ).length;
      const target = Math.max( 1, Math.min( number, count ) );

      if( count === 0 || target === currentRow( element ) )
         return;

      markRow( element, target );
      tell( id, "change", target );
   }

   // The keys of a browse: arrows, pages, Home and End move the current row, Enter chooses it
   function browseKey( id, element, event )
   {
      const rows = rowsOf( element );
      const row = currentRow( element );
      const height = rows.length ? rows[ 0 ].offsetHeight : 1;
      const page = Math.max( 1, Math.floor( element.clientHeight / height ) - 1 );
      const moves = { ArrowDown: row + 1, ArrowUp: row - 1, PageDown: row + page, PageUp: row - page,
                      Home: 1, End: rows.length };

      if( event.key === "Enter" )
         tell( id, "click" );
      else if( event.key in moves )
         moveRow( id, element, moves[ event.key ] );
      else
         return;

      event.preventDefault();
   }

   // The headings of a browse
   function browseColumns( control, columns )
   {
      const heading = document.createElement( "tr" );

      control.columns = columns;
      for( const column of columns )
      {
         const cell = document.createElement( "th" );

         cell.textContent = column.heading;
         cell.style.textAlign = aligns[ column.align ];
         if( column.width != null )
            cell.style.width = column.width + "px";

         heading.append( cell );
      }

      control.element.querySelector( "thead" ).replaceChildren( heading );
   }

   // The rows of a browse, the texts of their cells
   function browseRows( control, rows )
   {
      const body = control.element.querySelector( "tbody" );

      body.replaceChildren();
      for( const texts of rows )
      {
         const row = body.insertRow();

         texts.forEach( ( text, index ) =>
         {
            const cell = row.insertCell();

            cell.textContent = text;
            cell.style.textAlign = aligns[ control.columns?.[ index ]?.align ?? 0 ];
         } );
      }
   }

   /* ---- Chats ---- */

   // The button of a chat sends the question, or stops the answer while the chat is busy
   function updateChat( chat )
   {
      const button = chat.element.querySelector( ".sd-send" );

      chat.element.classList.toggle( "busy", chat.busy );
      button.textContent = chat.busy ? "■" : "↑";
      button.title = chat.busy ? texts.stop : texts.send;
      button.disabled = !chat.busy && ( chat.input.disabled || chat.input.value.trim() === "" );
   }

   // Send the question to the program and empty the field
   function submitChat( chat )
   {
      const text = chat.input.value.trim();

      if( chat.busy || text === "" )
         return;

      chat.input.value = "";
      fit( chat.input );
      updateChat( chat );
      tell( chat.id, "enter", text );
   }

   // Add a message to a chat, or text at the end of a message. The messages scroll along when their end is shown, and
   // always for a message of the user
   function chatMessage( chat, command )
   {
      const talk = chat.element.firstChild;
      const follow = command.role === "user" || atEnd( talk );
      let text = chat.messages?.get( command.number );

      if( command.cmd === "message" )
      {
         const message = document.createElement( "div" );

         text = document.createTextNode( "" );
         message.className = "sd-message sd-" + command.role;
         message.append( text );
         chat.messages.set( command.number, text );
         talk.append( message );
      }

      if( !text )
         return;

      text.appendData( command.text );
      if( follow )
         talk.scrollTop = talk.scrollHeight;
   }

   // Put the frame of a mark around a message: sure, guess or "" for none
   function markMessage( chat, command )
   {
      const message = chat.messages?.get( command.number )?.parentElement;

      message?.classList.toggle( "sd-sure", command.mark === "sure" );
      message?.classList.toggle( "sd-guess", command.mark === "guess" );
   }

   /* ---- Lists ---- */

   // The item of a list with this id
   function itemOf( list, id )
   {
      return Array.from( list.element.children ).find( item => item.dataset.id === id );
   }

   // Mark the item with this id as the chosen one. "" marks none
   function markItem( list, id )
   {
      for( const item of list.element.children )
      {
         const chosen = id !== "" && item.dataset.id === id;

         item.classList.toggle( "current", chosen );
         item.setAttribute( "aria-selected", chosen );
         if( chosen && id !== list.value )
            item.scrollIntoView( { block: "nearest" } );
      }

      list.value = id;
   }

   // The user chooses an item. The program learns its id
   function chooseItem( list, item )
   {
      if( !item || item.dataset.id === list.value )
         return;

      markItem( list, item.dataset.id );
      tell( list.id, "change", item.dataset.id );
   }

   // The menu of an item: rename and delete. It opens beside the dots of the item. The browser closes it at Esc and at a
   // click elsewhere. asking: begin with the question whether to delete
   function openItemMenu( list, item, asking )
   {
      const menu = document.createElement( "div" );
      const add = ( text, action ) =>
      {
         const button = document.createElement( "button" );

         button.type = "button";
         button.textContent = text;
         button.onclick = action;
         menu.append( button );
         return button;
      };

      menu.className = "sd-item-menu";
      menu.popover = "auto";
      menu.onclick = event => event.stopPropagation();
      menu.ontoggle = event =>
      {
         if( event.newState === "closed" )
         {
            menu.remove();
            item.classList.remove( "open" );
         }
      };

      if( list.renamable )
      {
         add( texts.rename, () =>
         {
            menu.hidePopover();
            renameItem( list, item, item.firstChild.textContent );
         } );
      }

      if( list.deletable )
      {
         const remove = add( texts.delete, () =>
         {
            if( !remove.classList.contains( "asking" ) )
            {
               remove.classList.add( "asking" );
               remove.textContent = texts.sure;
               return;
            }

            menu.hidePopover();
            tell( list.id, "delete", item.dataset.id );
         } );

         remove.classList.add( "sd-danger" );
         if( asking )
            remove.click();
      }

      menu.onkeydown = event =>
      {
         const buttons = Array.from( menu.children );
         const index = buttons.indexOf( document.activeElement );
         const moves = { ArrowDown: index + 1, ArrowUp: index - 1 + buttons.length };

         if( event.key in moves )
            buttons[ moves[ event.key ] % buttons.length ].focus();
         else if( event.key === "Tab" )
            menu.hidePopover();
         else
            return;

         event.preventDefault();
      };

      item.append( menu );
      item.classList.add( "open" );
      menu.showPopover();

      const dots = item.querySelector( ".sd-item-more" ).getBoundingClientRect();
      const below = dots.bottom + 4 + menu.offsetHeight <= window.innerHeight - 8;

      menu.style.left = Math.max( 8, Math.min( dots.left, window.innerWidth - menu.offsetWidth - 8 ) ) + "px";
      menu.style.top = ( below ? dots.bottom + 4 : Math.max( 8, dots.top - 4 - menu.offsetHeight ) ) + "px";
      ( asking ? menu.lastChild : menu.firstChild ).focus();
   }

   // Edit the text of an item in its place. Enter or a click elsewhere takes the new text, Esc the old one. The program
   // learns the id and the text
   function renameItem( list, item, text )
   {
      const label = item.firstChild;
      const input = document.createElement( "input" );
      const finish = ( take, focus ) =>
      {
         const value = input.value.trim();

         if( list.rename?.input !== input )
            return;

         list.rename = null;
         input.remove();
         label.hidden = false;
         if( focus )
            list.element.focus();

         if( take && value !== label.textContent )
         {
            label.textContent = value || label.textContent;
            tell( list.id, "rename", item.dataset.id + "\n" + value );
         }
      };

      input.type = "text";
      input.className = "sd-item-name";
      input.value = text;
      input.onclick = event => event.stopPropagation();
      input.onblur = () => finish( true, false );
      input.onkeydown = event =>
      {
         if( event.isComposing || ( event.key !== "Enter" && event.key !== "Escape" ) )
            return;

         event.preventDefault();
         finish( event.key === "Enter", true );
      };
      list.rename = { id: item.dataset.id, input: input };
      label.hidden = true;
      label.after( input );
      input.focus();
      input.select();
   }

   // The keys of a list: arrows, Home and End choose an item, F2 renames the chosen one, Delete asks whether to delete it
   function listKey( list, event )
   {
      const items = Array.from( list.element.children );
      const current = itemOf( list, list.value );
      const index = items.indexOf( current );
      const moves = { ArrowDown: index + 1, ArrowUp: index - 1, Home: 0, End: items.length - 1 };

      if( event.target !== list.element )
         return;

      if( event.key in moves )
         chooseItem( list, items[ Math.max( 0, Math.min( moves[ event.key ], items.length - 1 ) ) ] );
      else if( event.key === "F2" && list.renamable && current )
         renameItem( list, current, current.firstChild.textContent );
      else if( event.key === "Delete" && list.deletable && current )
         openItemMenu( list, current, true );
      else
         return;

      event.preventDefault();
   }

   function newItem( list, entry )
   {
      const item = document.createElement( "div" );
      const label = document.createElement( "span" );
      const more = document.createElement( "button" );
      let wasOpen = false;

      item.className = "sd-item";
      item.dataset.id = entry.id;
      item.title = entry.text;
      item.setAttribute( "role", "option" );
      item.onclick = () => chooseItem( list, item );
      label.textContent = entry.text;
      more.type = "button";
      more.className = "sd-item-more";
      more.tabIndex = -1;
      more.textContent = "···";
      more.title = texts.more;
      // The press closes an open menu before the click, which then must not open it again. The focus stays where it is
      more.onpointerdown = () => wasOpen = item.classList.contains( "open" );
      more.onmousedown = event => event.preventDefault();
      more.onclick = event =>
      {
         event.stopPropagation();
         if( !wasOpen )
            openItemMenu( list, item, false );
      };
      item.append( label, more );
      return item;
   }

   // The items of a list instead of the present ones. The list stays where it was scrolled, an item being renamed stays so.
   // With the same ids only the texts change, so an open menu stays too
   function listItems( list, entries )
   {
      const items = Array.from( list.element.children );
      const top = list.element.scrollTop;
      const rename = list.rename;
      const cursor = rename ? [ rename.input.selectionStart, rename.input.selectionEnd ] : null;

      if( items.length === entries.length && items.every( ( item, index ) => item.dataset.id === entries[ index ].id ) )
      {
         items.forEach( ( item, index ) =>
         {
            item.title = entries[ index ].text;
            item.firstChild.textContent = entries[ index ].text;
         } );
         return;
      }

      list.rename = null;
      list.element.replaceChildren( ...entries.map( entry => newItem( list, entry ) ) );
      markItem( list, list.value );
      list.element.scrollTop = top;
      if( rename && itemOf( list, rename.id ) )
      {
         renameItem( list, itemOf( list, rename.id ), rename.input.value );
         list.rename.input.setSelectionRange( ...cursor );
      }
   }

   /* ---- Splits ---- */

   // The mouse drags the line of a split: the left part takes the new width, leaving 120 pixels to each part. The
   // program learns the width when the mouse lets the line go
   function dragDivider( split, event )
   {
      const divider = event.target;
      const start = event.clientX;
      const width = split.position;

      divider.setPointerCapture( event.pointerId );
      divider.onpointermove = move =>
      {
         const most = split.element.clientWidth - divider.offsetWidth - 120;

         split.position = Math.max( 120, Math.min( width + move.clientX - start, most ) );
         split.first.style.width = split.position + "px";
         fitAll();
      };
      divider.onpointerup = () =>
      {
         divider.onpointermove = null;
         divider.onpointerup = null;
         tell( split.id, "change", Math.round( split.position ) );
      };
   }

   // Mark a card of a choice as the chosen one, counted from 1
   function markCard( group, number )
   {
      Array.from( group.children ).forEach( ( card, index ) => card.ariaPressed = String( index + 1 === number ) );
   }

   // The texts of a combo box or of a choice. Its value comes after them
   function setItems( control, items )
   {
      if( control.kind === "combo" )
      {
         control.input.replaceChildren( ...items.map( text => new Option( text ) ) );
         return;
      }

      // The cards that stay keep the focus
      while( control.input.childElementCount > items.length )
         control.input.lastChild.remove();

      items.forEach( ( text, index ) =>
      {
         const card = control.input.children[ index ] ?? document.createElement( "button" );

         card.type = "button";
         card.textContent = text;
         if( !card.isConnected )
            control.input.append( card );
      } );
   }

   // The elements of the kinds of controls. Every kind tells its own events
   const kinds =
   {
      label()
      {
         return document.createElement( "span" );
      },

      button( command )
      {
         const element = document.createElement( "button" );

         element.type = "button";
         element.onclick = () => tell( command.id, "click" );
         return element;
      },

      edit( command )
      {
         const input = document.createElement( "input" );

         input.type = "text";
         input.oninput = () => tell( command.id, "change", input.value );
         return field( input );
      },

      // Enter goes to the program when it follows Enter, Shift+Enter makes a new line
      memo( command )
      {
         const input = document.createElement( "textarea" );

         input.rows = 1;
         input.lines = command.lines ?? 4;
         input.oninput = () =>
         {
            fit( input );
            tell( command.id, "change", input.value );
         };
         input.onkeydown = event =>
         {
            if( event.key === "Enter" && !event.shiftKey && !event.isComposing && controls.get( command.id )?.enter )
            {
               event.preventDefault();
               tell( command.id, "enter", input.value );
            }
         };
         return field( input );
      },

      check( command )
      {
         const element = document.createElement( "label" );
         const box = document.createElement( "input" );

         box.type = "checkbox";
         box.onchange = () => tell( command.id, "change", box.checked ? "T" : "F" );
         element.append( box, document.createElement( "span" ) );
         return element;
      },

      combo( command )
      {
         const input = document.createElement( "select" );

         input.onchange = () => tell( command.id, "change", input.selectedIndex + 1 );
         return field( input );
      },

      choice( command )
      {
         const group = document.createElement( "div" );
         const element = field( group );

         group.className = "sd-choices";
         group.setAttribute( "role", "group" );
         group.onclick = event =>
         {
            const card = event.target.closest( "button" );
            const number = Array.from( group.children ).indexOf( card ) + 1;

            if( number === 0 || card.ariaPressed === "true" )
               return;

            markCard( group, number );
            tell( command.id, "change", number );
         };
         return element;
      },

      browse( command )
      {
         const element = document.createElement( "div" );
         const table = document.createElement( "table" );

         table.append( document.createElement( "thead" ), document.createElement( "tbody" ) );
         element.append( table );
         element.tabIndex = 0;
         element.onclick = event =>
         {
            const row = event.target.closest( "tbody tr" );

            if( row )
               moveRow( command.id, element, row.sectionRowIndex + 1 );
         };
         element.ondblclick = event =>
         {
            if( event.target.closest( "tbody tr" ) )
               tell( command.id, "click" );
         };
         element.onkeydown = event => browseKey( command.id, element, event );
         return element;
      },

      menu( command )
      {
         const element = document.createElement( "div" );
         const title = document.createElement( "button" );
         const items = document.createElement( "div" );

         title.type = "button";
         title.className = "sd-menu-title";
         items.className = "sd-menu-items";
         element.append( title, items );
         title.onclick = () =>
         {
            if( items.childElementCount === 0 )
            {
               closeMenu();
               tell( command.id, "click" );
            }
            else if( openMenu === element )
               closeMenu();
            else
               openMenuOf( element, false );
         };
         title.onmouseenter = () =>
         {
            if( openMenu && openMenu !== element && openMenu.parentElement === element.parentElement && items.childElementCount )
               openMenuOf( element, false );
         };
         title.onkeydown = event => menuTitleKey( element, event );
         items.onkeydown = event => menuItemKey( element, event );
         return element;
      },

      // A menu whose title is the first letter of the name in a circle, the name and dots
      account( command )
      {
         const element = kinds.menu( command );

         for( const name of [ "sd-avatar", "sd-name", "sd-dots" ] )
         {
            const part = document.createElement( "span" );

            part.className = name;
            element.firstChild.append( part );
         }

         element.firstChild.lastChild.textContent = "···";
         return element;
      },

      dialog( command )
      {
         const element = document.createElement( "dialog" );
         const head = document.createElement( "div" );
         const title = document.createElement( "span" );
         const cross = document.createElement( "button" );
         const box = document.createElement( "div" );
         const leave = () =>
         {
            element.close();
            tell( command.id, "change" );
         };

         head.className = "sd-dialog-head";
         cross.type = "button";
         cross.className = "sd-dialog-cross";
         cross.textContent = "×";
         cross.title = texts.close;
         cross.onclick = leave;
         box.className = "sd-dialog-box sd-column";
         head.append( title, cross );
         element.append( head, box );
         element.oncancel = event =>
         {
            if( event.target !== element )
               return;

            event.preventDefault();
            leave();
         };
         // The head and the box cover the dialog, so its own area is the one beside it
         element.onmousedown = event =>
         {
            if( event.target === element )
               leave();
         };
         return element;
      },

      // Enter sends the question, Shift+Enter makes a new line
      chat( command )
      {
         const element = document.createElement( "div" );
         const talk = document.createElement( "div" );
         const ask = document.createElement( "div" );
         const input = document.createElement( "textarea" );
         const button = document.createElement( "button" );

         talk.className = "sd-talk";
         talk.setAttribute( "role", "log" );
         ask.className = "sd-ask";
         input.className = "sd-input";
         input.rows = 1;
         input.lines = 6;
         input.oninput = () =>
         {
            fit( input );
            updateChat( controls.get( command.id ) );
         };
         input.onkeydown = event =>
         {
            if( event.key === "Enter" && !event.shiftKey && !event.isComposing )
            {
               event.preventDefault();
               submitChat( controls.get( command.id ) );
            }
         };
         button.type = "button";
         button.className = "sd-send";
         button.onclick = () =>
         {
            const chat = controls.get( command.id );

            if( chat.busy )
               tell( chat.id, "click" );
            else
               submitChat( chat );

            input.focus();
         };
         ask.append( input, button );
         element.append( talk, ask );
         return element;
      },

      list( command )
      {
         const element = document.createElement( "div" );

         element.tabIndex = 0;
         element.setAttribute( "role", "listbox" );
         element.onkeydown = event => listKey( controls.get( command.id ), event );
         return element;
      },

      column()
      {
         return document.createElement( "div" );
      },

      row()
      {
         return document.createElement( "div" );
      },

      split()
      {
         const element = document.createElement( "div" );
         const divider = document.createElement( "div" );

         divider.className = "sd-divider";
         element.append( divider );
         return element;
      }
   };

   // Set the properties of a command on a control: size, growth, text, value, enabled, visible, Enter of a memo.
   // null takes a size away. The text of a field is its label, the text of a chat stands in its empty field, a split
   // takes the width of its left part
   function apply( control, command )
   {
      const element = control.element;
      const input = control.input ?? element;

      for( const name of [ "width", "height" ] )
      {
         if( name in command )
            element.style[ name ] = command[ name ] === null ? "" : command[ name ] + "px";
      }

      if( "grow" in command )
         element.classList.toggle( "sd-grow", command.grow === true );

      if( "deletable" in command )
      {
         control.deletable = command.deletable === true;
         element.classList.toggle( "sd-with-menu", control.deletable || control.renamable );
      }

      if( "renamable" in command )
      {
         control.renamable = command.renamable === true;
         element.classList.toggle( "sd-with-menu", control.deletable || control.renamable );
      }

      if( command.items != null )
         setItems( control, command.items );

      if( command.itemText != null && element.lastChild.children[ command.item - 1 ]?.firstChild )
         element.lastChild.children[ command.item - 1 ].firstChild.textContent = command.itemText;

      if( "enter" in command )
         control.enter = command.enter === true;

      if( command.text != null )
      {
         if( control.kind === "check" )
            element.lastChild.textContent = command.text;
         else if( control.kind === "chat" )
            input.placeholder = command.text;
         else if( control.kind === "account" )
         {
            const [ avatar, name ] = element.firstChild.children;

            avatar.textContent = ( Array.from( command.text.trim() )[ 0 ] ?? "" ).toUpperCase();
            name.textContent = command.text;
         }
         else if( control.kind === "dialog" )
            element.firstChild.firstChild.textContent = command.text;
         else if( control.input || control.kind === "menu" )
            element.firstChild.textContent = command.text;
         else if( control.kind === "label" )
            labelText( element, command.text );
         else if( control.kind === "button" )
            element.textContent = command.text;
      }

      if( command.columns != null )
         browseColumns( control, command.columns );

      if( command.rows != null )
         browseRows( control, command.rows );

      if( command.entries != null )
         listItems( control, command.entries );

      if( command.value != null )
      {
         if( control.kind === "split" )
         {
            control.position = command.value;
            if( control.first )
               control.first.style.width = command.value + "px";
         }
         else if( control.kind === "check" )
            element.firstChild.checked = command.value;
         else if( control.kind === "combo" )
            input.selectedIndex = command.value - 1;
         else if( control.kind === "choice" )
            markCard( input, command.value );
         else if( control.kind === "browse" )
            markRow( element, command.value );
         else if( control.kind === "list" )
            markItem( control, command.value );
         else
            input.value = command.value;
      }

      if( command.enabled != null )
      {
         if( control.kind === "check" )
         {
            element.firstChild.disabled = !command.enabled;
            element.classList.toggle( "disabled", !command.enabled );
         }
         else if( control.kind === "menu" || control.kind === "account" )
            element.firstChild.disabled = !command.enabled;
         else if( control.kind === "choice" )
         {
            for( const card of input.children )
               card.disabled = !command.enabled;
         }
         else
            input.disabled = !command.enabled;
      }

      if( command.visible != null && control.kind === "dialog" )
      {
         if( !command.visible )
            element.close();
         else if( !element.open )
            element.showModal();
      }
      else if( command.visible != null )
         element.hidden = !command.visible;

      if( "busy" in command )
         control.busy = command.busy === true;

      if( control.kind === "chat" )
         updateChat( control );

      fitAll();
   }

   // Put a new control into its parent: a box, a part of a split, the left one before the line, or the client area
   function place( command, element )
   {
      const parent = command.parent ? controls.get( command.parent ) : null;

      if( parent && parent.kind === "split" && !parent.first )
      {
         parent.first = element;
         element.style.flex = "0 0 auto";
         element.style.width = parent.position + "px";
         parent.element.prepend( element );
         return;
      }

      ( parent ? parent.box ?? parent.element : clientArea() ).append( element );
   }

   // Create a control: a menu goes to the menu bar, a dialog over the page, any other control to its parent or to the client area
   function create( command )
   {
      const element = kinds[ command.kind ]( command );
      const created = { kind: command.kind, element: element, id: command.id };
      const fields = { edit: "sd-field", memo: "sd-field", combo: "sd-field", choice: "sd-field" };

      element.className = command.kind === "menu" ? "sd-menu" :
                          [ "sd-control", "sd-" + command.kind, fields[ command.kind ] ?? "" ].join( " " ).trim();
      if( command.kind === "account" )
         element.classList.add( "sd-menu" );

      if( command.kind === "dialog" )
         created.box = element.lastChild;

      if( fields[ command.kind ] )
         created.input = element.lastChild;

      if( command.kind === "chat" )
         Object.assign( created, { input: element.querySelector( "textarea" ), messages: new Map(), busy: false } );

      if( command.kind === "list" )
         Object.assign( created, { value: "", deletable: false, renamable: false, rename: null } );

      controls.set( command.id, created );
      if( command.kind === "split" )
      {
         Object.assign( created, { first: null, position: 300 } );
         element.firstChild.onpointerdown = event => dragDivider( created, event );
      }

      if( command.kind === "menu" )
         menuBar().append( element );
      else if( command.kind === "dialog" )
         document.body.append( element );
      else
         place( command, element );

      apply( created, command );
   }

   // Run a command of the program: create, set, item, message, append, mark, clear, focus, destroy
   function run( command )
   {
      const control = controls.get( command.id );

      if( command.cmd === "create" )
         create( command );
      else if( !control )
         return;
      else if( command.cmd === "set" )
         apply( control, command );
      else if( command.cmd === "item" )
         addItem( control, command );
      else if( command.cmd === "message" || command.cmd === "append" )
         chatMessage( control, command );
      else if( command.cmd === "mark" )
         markMessage( control, command );
      else if( command.cmd === "clear" )
      {
         control.messages?.clear();
         if( control.kind === "chat" )
            control.element.firstChild.replaceChildren();
      }
      else if( command.cmd === "focus" )
      {
         const first = [ "check", "menu", "account" ].includes( control.kind ) ? control.element.firstChild : control.element;

         ( control.input ?? first ).focus();
      }
      else if( command.cmd === "destroy" )
      {
         control.element.remove();
         for( const [ id, other ] of controls )
         {
            if( !other.element.isConnected )
               controls.delete( id );
         }
      }
   }

   // A command of the program, or JSON of WebWindowSend() for onmessage of the page
   function receive( command )
   {
      if( command?.cmd === "user" )
         window.spatia.onmessage?.( command.data );
      else if( command?.cmd === "text" )
      {
         texts[ command.name ] = command.value;
         showTexts();
      }
      else if( command?.cmd === "theme" )
      {
         theme = command.value;
         showTheme();
      }
      else if( command?.cmd )
         run( command );
   }

   webview?.addEventListener( "message", event => receive( event.data ) );

   // The shortcut of an item of a menu runs the item. A key without Ctrl and Alt, other than F1 to F24, stays with
   // a field, so Del there deletes a character. The shortcut of a disabled menu does nothing at all.
   // The keys that reload the page do nothing while it has controls. An open dialog stops the shortcuts
   document.addEventListener( "keydown", event =>
   {
      const name = keyName( event.ctrlKey, event.altKey, event.shiftKey, event.key );
      const same = shortcuts.filter( shortcut => shortcut.keys === name && controls.has( shortcut.id ) );
      const found = same.find( shortcut => !controls.get( shortcut.id ).element.firstChild.disabled );
      const typing = [ "INPUT", "SELECT", "TEXTAREA" ].includes( event.target.tagName ) && !event.ctrlKey && !event.altKey;

      if( same.length && !( typing && !/^F\d+$/.test( event.key ) ) )
      {
         event.preventDefault();
         if( found && !document.querySelector( "dialog[open]" ) )
         {
            closeMenu();
            tell( found.id, "item", found.number );
         }
      }
      else if( controls.size && leavesPage( event ) )
         event.preventDefault();
   } );

   // The menu of the browser reloads the page too. With controls it opens only for a field and for selected text,
   // where it has Copy and Paste
   document.addEventListener( "contextmenu", event =>
   {
      const editable = event.target.closest?.( "input, textarea, [contenteditable]" );

      if( controls.size && !editable && String( window.getSelection() ) === "" )
         event.preventDefault();
   } );

   // A click outside the open menu closes it
   document.addEventListener( "mousedown", event =>
   {
      if( openMenu && !openMenu.contains( event.target ) )
         closeMenu();
   } );

   systemDark.addEventListener( "change", showTheme );
   window.addEventListener( "blur", () => closeMenu() );
   window.addEventListener( "resize", fitAll );

   document.addEventListener( "DOMContentLoaded", () =>
   {
      const sheet = document.createElement( "style" );

      sheet.textContent = style;
      document.head.prepend( sheet );
      post( "spatia:ready" );
   } );
} )
