#pragma once

// Parallel model decoding for a level change (model_decode).
//
// A travel spawns ~6.6 k objects in three frames, and every one of them decodes its model on the main thread
// (.ogf -> geometry, shaders, textures, GPU buffers) while the spawn prefetcher sits idle, because the antifreeze
// only holds events once the game is running. Level.cpp therefore queues the names of the batch's models here
// before it spawns; a few workers decode them in parallel, and when the main thread asks for a name that is still
// queued it *steals* the job and decodes it itself - a decode costs the same on either thread, so stealing bounds
// the stall to one model instead of a place in the queue.
//
// The decode itself is the renderer's (CModelPool::Prefetch_One), handed over as a plain function pointer so this
// module can stay in xrCore (linked by everyone) while the pool stays in xrRender.
//
// Threading rules, so this does not deadlock:
//  - only the main thread ever waits, and it never holds a pool lock while doing it (resolve_main is called at the
//    very top of CModelPool::Create, before anything is locked);
//  - workers never wait: a name they cannot claim is skipped;
//  - a worker that is inside a decode may call Create again (children); resolve_main is a no-op off the main
//    thread, and on the main thread a job it claimed itself is recognised and skipped.
namespace model_decode
{
XRCORE_API extern int threads; // models_decode_threads: how many workers (1..8)

XRCORE_API void set_decoder(void (*decode)(LPCSTR name)); // CModelPool's constructor

// A load is starting (main thread): forget the previous load's queue and note which thread the main one is
XRCORE_API void reset();
XRCORE_API void stop();             // join the workers (level end / device destroy)
// Wait until every job queued so far is decoded, on whatever thread queued them and of whichever tier:
// CModelPool::Prefetch() hands the level's prefetch list over instead of decoding it one model at a time.
XRCORE_API void wait_idle();
// Two tiers, and every worker takes an urgent job before a backlog one (a decode already running is never
// preempted). The spawn pre-pass queues what the next spawn burst needs and the main thread then blocks on those
// inside Create; Prefetch() queues the level's whole list, which is only needed eventually.
enum priority_t
{
	prio_urgent = 1,  // the spawn batch
	prio_backlog = 2, // the level's prefetch list
};
XRCORE_API void queue(LPCSTR name, priority_t prio = prio_urgent); // main thread: decode this name at some point

// Main thread, from CModelPool::Create: if this name is queued, decode it here or wait for the worker that has it.
// Does nothing when nothing is queued (one relaxed load), when the name is not queued, or on a worker thread.
XRCORE_API void resolve_main(LPCSTR name);

XRCORE_API void dump(LPCSTR where);

// True while the calling thread is the one a load runs on (the one resolve_main steals for)
XRCORE_API bool on_main_thread();
// True if the pre-pass queued this model: the decode was handed to a worker, or taken back by the main thread
XRCORE_API bool covered(LPCSTR name);
} // namespace model_decode
