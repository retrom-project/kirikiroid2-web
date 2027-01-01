//---------------------------------------------------------------------------
/*
        TVP2 ( T Visual Presenter 2 )  A script authoring tool
        Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

        See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// safe 64bit System Tick Count
//---------------------------------------------------------------------------
#ifndef TickCountH
#define TickCountH

#include "tjsTypes.h"

//---------------------------------------------------------------------------
TJS_EXP_FUNC_DEF(tjs_uint64, TVPGetTickCount, ());

extern tjs_uint32 TVPGetRoughTickCount32();

#ifdef __EMSCRIPTEN__
// Web platform boundary: uncompensated monotonic wall-clock ticks for
// hardware-synced media pipelines (OpenAL audio buffer refill / label sync
// and FFmpeg movie clock/worker timeouts) that must keep advancing while
// main-thread JSPI I/O stalls freeze the engine simulation clock.
extern tjs_uint64 TVPGetRealTickCount();
extern tjs_uint32 TVPGetRealRoughTickCount32();
#endif

extern void TVPStartTickCount();
// this must be called before TVPGetTickCount(), in main thread.
// this function can be called more than one time.
//---------------------------------------------------------------------------

#endif
