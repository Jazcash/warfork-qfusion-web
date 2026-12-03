/*
Copyright (C) 2026 Warfork contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

// net_ws.c -- UDP over a WebSocket bridge, for the browser build
//
// A browser can't send UDP, so the client's UDP socket is a single WebSocket to a bridge
// (web/ws-bridge.mjs) that relays datagrams to and from real servers. Every WebSocket message
// is one datagram, prefixed with the remote address it goes to or came from:
//
//   [u8 n][n bytes "host:port"][datagram]
//
// The address is text so the bridge can resolve host names: a browser can't do DNS either, so
// a name given to connect gets a placeholder IP here and travels to the bridge as the name.

#ifdef __EMSCRIPTEN__

#include "qcommon.h"
#include "net_ws.h"
#include <emscripten.h>
#include <emscripten/websocket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#define WS_QUEUE_SLOTS   256
#define WS_PACKET_MAX    ( MAX_PACKETLEN + 64 )
#define WS_RETRY_MSEC    3000

// host names given placeholder addresses in 100.127.x.y, a corner of the carrier-grade NAT range
#define WS_MAX_HOSTS     64
static struct { char name[128]; } ws_hosts[WS_MAX_HOSTS];
static int ws_numhosts;

typedef struct { netadr_t from; int len; uint8_t data[WS_PACKET_MAX]; } ws_packet_t;
static ws_packet_t ws_queue[WS_QUEUE_SLOTS];
static int ws_head, ws_tail; // packets are added at head, taken at tail

static EMSCRIPTEN_WEBSOCKET_T ws_socket;
static bool ws_open;
static int64_t ws_lastattempt;
static cvar_t *net_bridge;

EM_JS( char *, NET_WS_DefaultBridge, ( void ), {
	// same host as the page, port 27961
	var url = ( location.protocol === 'https:' ? 'wss://' : 'ws://' ) + ( location.hostname || 'localhost' ) + ':27961';
	return stringToNewUTF8( url );
} );

/*
* NET_WS_ResolveHost
*
* A host name gets a placeholder IPv4 address that NET_WS_SendPacket turns back into the name.
* Returns false for anything that isn't a name (numeric addresses resolve as usual).
*/
bool NET_WS_ResolveHost( const char *host, const char *port, struct sockaddr_storage *sadr )
{
	struct sockaddr_in *sin = (struct sockaddr_in *)sadr;
	int i;
	const char *p;
	bool numeric = true;

	for( p = host; *p; p++ ) {
		if( !( ( *p >= '0' && *p <= '9' ) || *p == '.' ) ) {
			numeric = false;
			break;
		}
	}
	if( numeric || strchr( host, ':' ) ) // IPv4 or IPv6 literal
		return false;

	for( i = 0; i < ws_numhosts; i++ ) {
		if( !Q_stricmp( ws_hosts[i].name, host ) )
			break;
	}
	if( i == ws_numhosts ) {
		if( ws_numhosts == WS_MAX_HOSTS || strlen( host ) >= sizeof( ws_hosts[0].name ) )
			return false;
		Q_strncpyz( ws_hosts[i].name, host, sizeof( ws_hosts[i].name ) );
		ws_numhosts++;
	}

	memset( sadr, 0, sizeof( *sadr ) );
	sin->sin_family = AF_INET;
	sin->sin_port = htons( (unsigned short)atoi( port && port[0] ? port : "0" ) );
	sin->sin_addr.s_addr = htonl( ( 100u << 24 ) | ( 127u << 16 ) | (unsigned)i );
	return true;
}

// "host:port" for an address: the name behind a placeholder, or the numeric address
static void NET_WS_AddressString( const netadr_t *a, char *out, size_t size )
{
	const uint8_t *ip = a->address.ipv4.ip;
	unsigned short port = BigShort( a->address.ipv4.port );

	if( ip[0] == 100 && ip[1] == 127 && ( ip[2] << 8 | ip[3] ) < ws_numhosts )
		Q_snprintfz( out, size, "%s:%hu", ws_hosts[ip[2] << 8 | ip[3]].name, port );
	else
		Q_snprintfz( out, size, "%u.%u.%u.%u:%hu", ip[0], ip[1], ip[2], ip[3], port );
}

// the address a "host:port" from the bridge stands for
static bool NET_WS_ParseAddress( const char *s, netadr_t *a )
{
	char host[128];
	const char *colon = strrchr( s, ':' );
	struct sockaddr_storage sadr;
	size_t n;

	if( !colon || ( n = colon - s ) >= sizeof( host ) )
		return false;
	memcpy( host, s, n );
	host[n] = '\0';

	if( NET_WS_ResolveHost( host, colon + 1, &sadr ) ) {
		const struct sockaddr_in *sin = (const struct sockaddr_in *)&sadr;
		memset( a, 0, sizeof( *a ) );
		a->type = NA_IP;
		memcpy( a->address.ipv4.ip, &sin->sin_addr.s_addr, 4 );
		a->address.ipv4.port = sin->sin_port;
		return true;
	}
	return NET_StringToAddress( s, a );
}

// packets sent while the bridge connection is still opening, flushed once it is open
#define WS_PENDING_MAX 8
static struct { int len; uint8_t data[1 + 255 + WS_PACKET_MAX]; } ws_pending[WS_PENDING_MAX];
static int ws_numpending;

static EM_BOOL NET_WS_OnOpen( int type, const EmscriptenWebSocketOpenEvent *e, void *user )
{
	int i;

	Com_Printf( "Network bridge connected: %s\n", net_bridge->string );
	ws_open = true;
	for( i = 0; i < ws_numpending; i++ )
		emscripten_websocket_send_binary( ws_socket, ws_pending[i].data, ws_pending[i].len );
	ws_numpending = 0;
	return EM_TRUE;
}

static EM_BOOL NET_WS_OnClose( int type, const EmscriptenWebSocketCloseEvent *e, void *user )
{
	if( ws_open )
		Com_Printf( S_COLOR_YELLOW "Network bridge disconnected\n" );
	else
		Com_Printf( S_COLOR_YELLOW "Can't reach the network bridge at %s\n", net_bridge->string );
	ws_open = false;
	ws_numpending = 0;
	emscripten_websocket_delete( e->socket );
	if( ws_socket == e->socket )
		ws_socket = 0;
	return EM_TRUE;
}

static EM_BOOL NET_WS_OnError( int type, const EmscriptenWebSocketErrorEvent *e, void *user )
{
	return EM_TRUE; // a close event follows
}

static EM_BOOL NET_WS_OnMessage( int type, const EmscriptenWebSocketMessageEvent *e, void *user )
{
	char addr[256];
	ws_packet_t *p;
	unsigned n;

	if( e->isText || e->numBytes < 1 )
		return EM_TRUE;
	n = e->data[0];
	if( 1 + n > e->numBytes || e->numBytes - 1 - n > WS_PACKET_MAX )
		return EM_TRUE;
	if( ( ws_head + 1 ) % WS_QUEUE_SLOTS == ws_tail )
		return EM_TRUE; // full: drop it, like a congested link would

	memcpy( addr, e->data + 1, n );
	addr[n] = '\0';
	p = &ws_queue[ws_head];
	if( !NET_WS_ParseAddress( addr, &p->from ) )
		return EM_TRUE;
	p->len = e->numBytes - 1 - n;
	memcpy( p->data, e->data + 1 + n, p->len );
	ws_head = ( ws_head + 1 ) % WS_QUEUE_SLOTS;
	return EM_TRUE;
}

// (re)connects to the bridge, at most once every few seconds
static void NET_WS_Connect( void )
{
	EmscriptenWebSocketCreateAttributes attr;
	int64_t now = Sys_Milliseconds();

	if( ws_socket || ( ws_lastattempt && now - ws_lastattempt < WS_RETRY_MSEC ) )
		return;
	ws_lastattempt = now;

	if( !net_bridge ) {
		char *def = NET_WS_DefaultBridge();
		net_bridge = Cvar_Get( "net_bridge", def, CVAR_ARCHIVE );
		free( def );
	}

	emscripten_websocket_init_create_attributes( &attr );
	attr.url = net_bridge->string;
	attr.createOnMainThread = EM_TRUE;
	ws_socket = emscripten_websocket_new( &attr );
	if( ws_socket <= 0 ) {
		Com_Printf( S_COLOR_YELLOW "Invalid network bridge address: %s\n", net_bridge->string );
		ws_socket = 0;
		return;
	}
	emscripten_websocket_set_onopen_callback( ws_socket, NULL, NET_WS_OnOpen );
	emscripten_websocket_set_onclose_callback( ws_socket, NULL, NET_WS_OnClose );
	emscripten_websocket_set_onerror_callback( ws_socket, NULL, NET_WS_OnError );
	emscripten_websocket_set_onmessage_callback( ws_socket, NULL, NET_WS_OnMessage );
}

void NET_WS_Open( void )
{
	// nothing yet: the bridge is connected on the first send, so pages that only play demos
	// never try to reach it
}

int NET_WS_GetPacket( netadr_t *address, msg_t *message )
{
	ws_packet_t *p;

	if( ws_tail == ws_head )
		return 0;
	p = &ws_queue[ws_tail];
	ws_tail = ( ws_tail + 1 ) % WS_QUEUE_SLOTS;

	if( p->len >= (int)message->maxsize ) {
		NET_SetErrorString( "Oversized packet" );
		return -1;
	}
	*address = p->from;
	memcpy( message->data, p->data, p->len );
	message->readcount = 0;
	message->cursize = p->len;
	return 1;
}

bool NET_WS_SendPacket( const void *data, size_t length, const netadr_t *address )
{
	static uint8_t buf[1 + 255 + WS_PACKET_MAX];
	char addr[256];
	size_t n;

	if( address->type != NA_IP ) {
		NET_SetErrorString( "Only IPv4 addresses are reachable from the browser" );
		return false;
	}
	NET_WS_AddressString( address, addr, sizeof( addr ) );
	n = strlen( addr );
	if( n > 255 || length > WS_PACKET_MAX ) {
		NET_SetErrorString( "Oversized packet" );
		return false;
	}
	buf[0] = (uint8_t)n;
	memcpy( buf + 1, addr, n );
	memcpy( buf + 1 + n, data, length );

	if( !ws_open ) {
		// keep the first few until the connection is up; senders retry the rest
		NET_WS_Connect();
		if( ws_socket && ws_numpending < WS_PENDING_MAX ) {
			ws_pending[ws_numpending].len = 1 + n + length;
			memcpy( ws_pending[ws_numpending].data, buf, 1 + n + length );
			ws_numpending++;
		}
		return true;
	}

	if( emscripten_websocket_send_binary( ws_socket, buf, 1 + n + length ) != EMSCRIPTEN_RESULT_SUCCESS ) {
		NET_SetErrorString( "WebSocket send failed" );
		return false;
	}
	return true;
}

#endif // __EMSCRIPTEN__
