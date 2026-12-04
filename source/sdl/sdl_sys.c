#include <SDL.h>
#include "../client/client.h"

#if defined( _WIN32 )
#include "../win32/resource.h"
#endif

#if defined( __EMSCRIPTEN__ )
#include <emscripten.h>
#endif

#if defined( __APPLE__ )
#include <CoreFoundation/CoreFoundation.h>
#include <sys/param.h>
#endif

unsigned sys_frame_time;

void Sys_InitTime( void );

void Sys_Sleep( unsigned int millis )
{
	SDL_Delay( millis );
}

void Sys_Error( const char *format, ... )
{
	va_list argptr;
	char msg[1024];

	va_start( argptr, format );
	Q_vsnprintfz( msg, sizeof( msg ), format, argptr );
	va_end( argptr );

#if defined( __EMSCRIPTEN__ )
	fprintf( stderr, "Sys_Error: %s\n", msg );
	// abort() rather than exit() so the browser console shows the call stack
	abort();
#else
	SDL_ShowSimpleMessageBox( SDL_MESSAGEBOX_ERROR, APPLICATION, msg, NULL );
#endif

	exit( 1 );
}

/*
* Sys_Init
*/
void Sys_Init( void )
{
	Sys_InitTime();
}

/*
* Sys_InitDynvars
*/
void Sys_InitDynvars( void )
{
}

/*
* Sys_Quit
*/
void Sys_Quit( void )
{
	Qcommon_Shutdown();

	exit( 0 );
}

/*
* Sys_AcquireWakeLock
*/
void *Sys_AcquireWakeLock( void )
{
	return NULL;
}

/*
* Sys_ReleaseWakeLock
*/
void Sys_ReleaseWakeLock( void *wl )
{
}

/*
* Sys_AppActivate
*/
void Sys_AppActivate( void )
{
}

/*
* Sys_SendKeyEvents
*/
void Sys_SendKeyEvents( void )
{
	// grab frame time
	sys_frame_time = Sys_Milliseconds();
}

char *Sys_ConsoleInput( void )
{
	return NULL;
}

void Sys_ConsoleOutput( char *string )
{
}

/*****************************************************************************/

#if defined( __EMSCRIPTEN__ )
static unsigned int em_oldtime;
static double em_nextFrame;

// one engine frame per browser animation frame, at most Module.wfMaxFps a second (set by the page;
// 0 or unset for no cap)
static void Sys_EmscriptenFrame( void )
{
	const int maxFps = EM_ASM_INT( { return Module['wfMaxFps'] | 0; } );
	if( maxFps > 0 ) {
		// Skip animation frames that come too early, carrying the leftover time over: with the engine's
		// own cap (cl_maxfps) a 144 Hz screen capped at 120 would draw every other frame, 72 a second.
		// The 1 ms of slack keeps a screen at exactly the cap from skipping frames on timer jitter.
		const double now = emscripten_get_now(), interval = 1000.0 / maxFps;
		if( now < em_nextFrame - 1.0 )
			return;
		em_nextFrame += interval;
		if( em_nextFrame < now )
			em_nextFrame = now; // after a stall, don't run frames back to back to catch up
	}

	unsigned int newtime = Sys_Milliseconds();
	unsigned int time = newtime - em_oldtime;

	if( time == 0 )
		return;
	em_oldtime = newtime;

	Qcommon_Frame( time );
}

// JS entry point: queue a console command, e.g. Module.ccall('WF_Exec', null, ['string'], ['demo foo'])
EMSCRIPTEN_KEEPALIVE void WF_Exec( const char *text )
{
	if( !text || !*text )
		return;
	Cbuf_AddText( text );
	Cbuf_AddText( "\n" );
}

// JS entry point: 1 while the console or the chat line (messagemode) is open, for the embedded
// page's key filter (web/index.html): every key goes to the engine while the visitor is typing
EMSCRIPTEN_KEEPALIVE int WF_ConsoleOpen( void )
{
	return cls.key_dest == key_console || cls.key_dest == key_message ? 1 : 0;
}

// JS entry point: demo playback state as JSON, polled by the page's demo controls.
// time is milliseconds since the start of the demo, duration is whole seconds (0 if unknown).
EMSCRIPTEN_KEEPALIVE const char *WF_GetDemoState( void )
{
	static char buf[256];
	int duration = 0;
	size_t i = 0, size = cls.demo.meta_data_realsize;
	const char *meta = cls.demo.meta_data;

	// the meta data is a list of key\0value\0 pairs
	while( cls.demo.playing && i < size ) {
		const char *key = meta + i, *value;
		i += strnlen( key, size - i ) + 1;
		if( i >= size )
			break;
		value = meta + i;
		i += strnlen( value, size - i ) + 1;
		if( !strcmp( key, "duration" ) )
			duration = atoi( value );
	}

	Q_snprintfz( buf, sizeof( buf ), "{\"playing\":%s,\"paused\":%s,\"time\":%u,\"duration\":%i}",
		cls.demo.playing ? "true" : "false", cls.demo.paused ? "true" : "false",
		cls.demo.playing ? cls.gametime : 0, duration );
	return buf;
}

// JS entry point for testing: run engine frames synchronously (works in throttled background tabs)
EMSCRIPTEN_KEEPALIVE void WF_RunFrames( int count, int msec )
{
	int i;

	for( i = 0; i < count; i++ ) {
		em_oldtime += msec;
		Qcommon_Frame( msec );
	}
}
#endif

int main( int argc, char **argv )
{
	unsigned int oldtime, newtime, time;

#if defined( __APPLE__ ) && !defined( DEDICATED_ONLY )
	char resourcesPath[MAXPATHLEN];
	CFURLGetFileSystemRepresentation( CFBundleCopyResourcesDirectoryURL( CFBundleGetMainBundle() ), 1, (UInt8 *)resourcesPath, MAXPATHLEN );
	chdir( resourcesPath );
#endif

#if defined( __WIN32__ )
#if defined( _DEBUG )
	SDL_SetHint( SDL_HINT_ALLOW_TOPMOST, "0" );
#endif
#endif

	SDL_Init( SDL_INIT_VIDEO );
	
	Qcommon_Init( argc, argv );

#if defined( __EMSCRIPTEN__ )
	em_oldtime = Sys_Milliseconds();
	// Never returns. By default the browser drives frames through requestAnimationFrame
	// (paused while the tab is hidden); the page may set Module.wfLoopFps to use a timer instead.
	emscripten_set_main_loop( Sys_EmscriptenFrame, EM_ASM_INT( { return Module['wfLoopFps'] | 0; } ), true );
#endif

	oldtime = Sys_Milliseconds();
	while( true ) {
		// find time spent rendering last frame
		do {
			newtime = Sys_Milliseconds();
			time = newtime - oldtime;
			if( time > 0 )
				break;
			Sys_Sleep( 0 );
		} while( 1 );
		oldtime = newtime;

		Qcommon_Frame( time );
	}

	SDL_Quit();
}
