/*
Copyright (C) 2026 Warfork contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

// cl_web.c -- on-demand game data for the browser build
//
// The browser client starts with only the data it needs to boot. Everything a match needs
// (models, sounds, the map) comes as .pk3 bundles fetched over HTTP by the page
// (web/assets.js) when a map is precached. Precaching waits for them: a demo stops reading
// at its "precache" command, and on a server the client does not send "begin" until the
// bundles are in, then the precache runs as it normally would.

#ifdef __EMSCRIPTEN__

#include "client.h"
#include <emscripten.h>

// The page's answer to "here is what this map needs":
// 0: still downloading, 1: all present, 2: all present and new pk3s were written (rescan)
// < 0: a bundle failed to download; carry on without it
EM_JS( int, CL_Web_RequireAssets, ( const char *paths ), {
	return Module.wfAssets ? Module.wfAssets.require( UTF8ToString( paths ) ) : 1;
} );

static bool precache_pending;
static char precache_args[MAX_STRING_CHARS];

// the rest of the server message the precache command arrived in, parsed after the precache
static uint8_t held_data[MAX_MSGLEN];
static msg_t held_msg;
static bool held;

/*
* CL_Web_HoldMessage
*
* Called by CL_ParseServerMessage when a command it just ran left the precache waiting: what
* follows in the message (snapshots, more commands) needs the map, so it is kept until then.
*/
void CL_Web_HoldMessage( const msg_t *msg )
{
	if( msg->cursize > sizeof( held_data ) || msg->readcount > msg->cursize )
		return;
	memcpy( held_data, msg->data, msg->cursize );
	held_msg = *msg;
	held_msg.data = held_data;
	held_msg.maxsize = sizeof( held_data );
	held = true;
}

/*
* CL_Web_AssetsReady
*
* Lists the paths the server's configstrings name and asks the page for the bundles that
* provide them. Returns true once they are mounted.
*/
static bool CL_Web_AssetsReady( void )
{
	static char paths[MAX_CONFIGSTRINGS * 64];
	static const int ranges[][2] = {
		{ CS_WORLDMODEL, 1 }, { CS_MODELS, MAX_MODELS }, { CS_SOUNDS, MAX_SOUNDS },
		{ CS_IMAGES, MAX_IMAGES }, { CS_SKINFILES, MAX_SKINFILES },
	};
	size_t len = 0;
	int i, j, res;

	paths[0] = '\0';
	for( i = 0; i < (int)( sizeof( ranges ) / sizeof( ranges[0] ) ); i++ ) {
		for( j = 0; j < ranges[i][1]; j++ ) {
			const char *cs = cl.configstrings[ranges[i][0] + j];
			size_t n = strlen( cs );
			if( !n || len + n + 2 > sizeof( paths ) )
				continue;
			memcpy( paths + len, cs, n );
			len += n;
			paths[len++] = '\n';
			paths[len] = '\0';
		}
	}

	res = CL_Web_RequireAssets( paths );
	if( res == 0 )
		return false;

	if( res < 0 )
		Com_Printf( S_COLOR_YELLOW "WARNING: some game data failed to download\n" );
	else if( res == 2 )
		FS_Rescan();
	return true;
}

/*
* CL_Web_DeferPrecache
*
* Called at the top of CL_Precache_f. Returns true if the precache has to wait for game data;
* CL_Web_Frame then runs it again once the data is in.
*/
bool CL_Web_DeferPrecache( void )
{
	if( CL_Web_AssetsReady() ) {
		precache_pending = false;
		return false;
	}

	if( !precache_pending )
		Com_Printf( "Downloading game data...\n" );
	precache_pending = true;
	Q_strncpyz( precache_args, Cmd_Args(), sizeof( precache_args ) );
	return true;
}

/*
* CL_Web_PrecachePending
*
* While true, demo playback holds its position: nothing after the precache command can be
* used before the map is loaded.
*/
bool CL_Web_PrecachePending( void )
{
	return precache_pending;
}

/*
* CL_Web_Frame
*/
void CL_Web_Frame( void )
{
	if( !precache_pending )
		return;

	if( cls.state < CA_CONNECTED ) {
		// disconnected while waiting
		precache_pending = false;
		held = false;
		return;
	}

	if( !CL_Web_AssetsReady() )
		return;

	precache_pending = false;
	Cmd_TokenizeString( va( "precache %s", precache_args ) );
	CL_Precache_f();

	if( held ) {
		held = false;
		CL_ParseServerMessage( &held_msg );
	}
}

#endif // __EMSCRIPTEN__
