#include "stdafx.h"
#include "model_decode.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace model_decode
{
int threads = 4;

namespace
{
enum state_t : u8
{
	st_queued = 1, // waiting in s_pending
	st_worker = 2, // a worker is decoding it
	st_main = 3,   // the main thread stole it (it is inside the decode right now)
	st_done = 4,
};

std::mutex s_lock;
std::condition_variable s_work;
std::condition_variable s_done;
std::unordered_map<std::string, u8> s_jobs; // normalised name -> state_t
std::deque<std::string> s_pending;          // names in st_queued, in the order they were queued
std::vector<std::thread> s_workers;
std::thread::id s_main; // default: matches no thread, so resolve_main is a no-op before the first reset
std::atomic<int> s_queued{0}; // jobs not finished yet: only a fast-path hint, never trusted for correctness
std::atomic<bool> s_stop{false};
bool s_started = false;
void (*s_decode)(LPCSTR) = nullptr;

// Models that cost real time when decoded (a stalker's skeleton and textures run about a second), kept across
// loads: they are queued first next time, so the workers start on the ones that decide the batch's length
std::unordered_map<std::string, u64> s_heavy;
const u64 heavy_us = 200000;

void note_slow_locked(u64 us, const std::string& name)
{
	if (us >= heavy_us) s_heavy[name] = us;
}

// The same normalisation CModelPool::Create does (lower case, no extension), so a queued "Wpn_Ak74.ogf" is found
// when the object asks for "wpn_ak74"
std::string key_of(LPCSTR name)
{
	std::string k(name ? name : "");
	const size_t cut = k.find_last_of('.');
	if (cut != std::string::npos) k.resize(cut);
	for (char& c : k) c = char(tolower(u8(c)));
	return k;
}

void start_locked()
{
	if (s_started || !s_decode)
		return;
	const int want = _max(1, _min(threads, 8));
	s_stop = false;
	for (int i = 0; i < want; ++i)
		s_workers.emplace_back(
			[]()
			{
				SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
				for (;;)
				{
					std::string name;
					{
						std::unique_lock<std::mutex> lk(s_lock);
						s_work.wait(lk, [] { return s_stop.load() || !s_pending.empty(); });
						if (s_stop.load()) return;
						name = std::move(s_pending.front());
						s_pending.pop_front();
						auto it = s_jobs.find(name);
						// stolen by the main thread meanwhile, or the queue was reset under us
						if (it == s_jobs.end() || it->second != st_queued) continue;
						it->second = st_worker;
					}
					const auto t0 = std::chrono::steady_clock::now();
					if (s_decode) s_decode(name.c_str());
					const u64 us = u64(std::chrono::duration_cast<std::chrono::microseconds>(
					                       std::chrono::steady_clock::now() - t0)
					                       .count());
					{
						std::lock_guard<std::mutex> lk(s_lock);
						auto it = s_jobs.find(name);
						if (it != s_jobs.end() && it->second == st_worker) it->second = st_done;
						note_slow_locked(us, name);
					}
					if (s_queued.load() > 0) --s_queued;
					s_done.notify_all();
				}
			});
	s_started = true;
}
} // namespace

void set_decoder(void (*decode)(LPCSTR name))
{
	s_decode = decode;
}

void reset()
{
	s_main = std::this_thread::get_id();
	std::lock_guard<std::mutex> lk(s_lock);
	s_jobs.clear();
	s_pending.clear();
	s_queued = 0;
}

void stop()
{
	{
		std::lock_guard<std::mutex> lk(s_lock);
		s_stop = true;
	}
	s_work.notify_all();
	for (auto& t : s_workers)
		if (t.joinable())
			t.join();
	s_workers.clear();
	{
		std::lock_guard<std::mutex> lk(s_lock);
		s_started = false;
		s_stop = false;
		s_jobs.clear();
		s_pending.clear();
		s_queued = 0;
	}
}

void queue(LPCSTR name)
{
	if (!s_decode || !name || !*name)
		return;
	std::string key = key_of(name);
	if (key.empty())
		return;
	{
		std::lock_guard<std::mutex> lk(s_lock);
		if (s_jobs.find(key) != s_jobs.end())
			return; // already queued or decoded this load
		s_jobs.emplace(key, st_queued);
		// Heavies first: four stalker models at a second each are the whole batch, and they decode in parallel
		if (s_heavy.find(key) != s_heavy.end()) s_pending.push_front(key);
		else s_pending.push_back(key);
		++s_queued;
		start_locked();
	}
	s_work.notify_one();
}

void resolve_main(LPCSTR name)
{
	if (!s_queued.load(std::memory_order_relaxed))
		return;
	if (std::this_thread::get_id() != s_main)
		return;

	const std::string key = key_of(name);
	if (key.empty())
		return;

	u8 state;
	{
		std::lock_guard<std::mutex> lk(s_lock);
		auto it = s_jobs.find(key);
		if (it == s_jobs.end())
			return;
		state = it->second;
		if (state == st_done || state == st_main)
			return; // done, or this is our own steal recursing through Create
		if (state == st_queued)
			it->second = st_main;
	}

	if (state == st_queued)
	{
		// Steal: a decode costs the same here as on a worker, but here it ends the stall immediately
		const auto t0 = std::chrono::steady_clock::now();
		if (s_decode) s_decode(key.c_str());
		const u64 us = u64(std::chrono::duration_cast<std::chrono::microseconds>(
		                       std::chrono::steady_clock::now() - t0)
		                       .count());
		{
			std::lock_guard<std::mutex> lk(s_lock);
			auto it = s_jobs.find(key);
			if (it != s_jobs.end() && it->second == st_main) it->second = st_done;
			note_slow_locked(us, key);
		}
		if (s_queued.load() > 0) --s_queued;
		s_done.notify_all();
		return;
	}

	// A worker has it: wait for that one decode (something else may need to be spawned meanwhile)
	{
		std::unique_lock<std::mutex> lk(s_lock);
		s_done.wait(lk,
		            [&]()
		            {
			            auto it = s_jobs.find(key);
			            return it == s_jobs.end() || it->second == st_done;
		            });
	}
}

} // namespace model_decode
