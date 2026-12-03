// net_ws.h -- UDP over a WebSocket bridge, for the browser build (see net_ws.c)
#pragma once

#ifdef __EMSCRIPTEN__
struct sockaddr_storage;
bool NET_WS_ResolveHost( const char *host, const char *port, struct sockaddr_storage *sadr );
void NET_WS_Open( void );
int NET_WS_GetPacket( netadr_t *address, msg_t *message );
bool NET_WS_SendPacket( const void *data, size_t length, const netadr_t *address );
#endif
