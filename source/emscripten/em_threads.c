/*
Copyright (C) 2026 Warfork contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.
*/

// Single-threaded implementation of the qcommon thread API for the browser build.
// The browser build runs without pthreads (no SharedArrayBuffer / COOP+COEP needed),
// so mutexes and condition variables are no-ops and thread creation fails loudly.
// Callers that need threads must have a single-threaded path under __EMSCRIPTEN__.

#include "../qcommon/qcommon.h"
#include "../qcommon/sys_threads.h"

struct qthread_s {
	int unused;
};

struct qmutex_s {
	int locked;
};

struct qcondvar_s {
	int unused;
};

static struct qmutex_s em_dummy_mutex;
static struct qcondvar_s em_dummy_cond;

int Sys_Mutex_Create( qmutex_t **pmutex )
{
	if( !pmutex )
		return -1;
	*pmutex = &em_dummy_mutex;
	return 0;
}

void Sys_Mutex_Destroy( qmutex_t *mutex )
{
}

void Sys_Mutex_Lock( qmutex_t *mutex )
{
}

void Sys_Mutex_Unlock( qmutex_t *mutex )
{
}

int Sys_Thread_Create( qthread_t **pthread, void *( *routine )( void * ), void *param )
{
	// no threads in the browser build
	return -1;
}

void Sys_Thread_Join( qthread_t *thread )
{
}

void Sys_Thread_Yield( void )
{
}

int Sys_Atomic_Add( volatile int *value, int add, qmutex_t *mutex )
{
	// fetch-and-add: returns the value before the addition, like __sync_fetch_and_add
	int old = *value;
	*value = old + add;
	return old;
}

bool Sys_Atomic_CAS( volatile int *value, int oldval, int newval, qmutex_t *mutex )
{
	if( *value != oldval )
		return false;
	*value = newval;
	return true;
}

int Sys_CondVar_Create( qcondvar_t **pcond )
{
	if( !pcond )
		return -1;
	*pcond = &em_dummy_cond;
	return 0;
}

void Sys_CondVar_Destroy( qcondvar_t *cond )
{
}

bool Sys_CondVar_Wait( qcondvar_t *cond, qmutex_t *mutex, unsigned int timeout_msec )
{
	// nothing else can signal us; report a timeout
	return false;
}

void Sys_CondVar_Wake( qcondvar_t *cond )
{
}
