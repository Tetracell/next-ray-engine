#include "stdafx.h"
#include "model_decode.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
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
	st_queued = 1, // waiting in s_urgent or s_backlog
	st_worker = 2, // a worker is decoding it
	st_main = 3,   // the main thread stole it (it is inside the decode right now)
	st_done = 4,
};

struct job_t
{
	state_t state;
	priority_t prio;
};

std::mutex s_lock;
std::condition_variable s_work;
std::condition_variable s_done;
std::unordered_map<std::string, job_t> s_jobs; // normalised name -> state
std::deque<std::string> s_urgent;  // st_queued, prio_urgent: taken before anything in s_backlog
std::deque<std::string> s_backlog; // st_queued, prio_backlog: taken when nothing urgent is queued
std::vector<std::thread> s_workers;
std::thread::id s_main; // default: matches no thread, so resolve_main is a no-op before the first reset
std::atomic<int> s_queued{0}; // jobs not finished yet: only a fast-path hint, never trusted for correctness
std::atomic<bool> s_stop{false};
bool s_started = false;
void (*s_decode)(LPCSTR) = nullptr;

std::atomic<u64> s_by_worker{0}, s_by_main{0}, s_waits{0}, s_wait_us{0};
std::atomic<u64> s_queued_total{0}; // distinct names queue() accepted: what the pre-pass actually covered
std::atomic<u64> s_urgent_total{0}, s_backlog_total{0};
std::atomic<u64> s_backlog_run{0}; // backlog jobs decoded (by either thread) since reset()

// The decodes worth knowing about: a single model can cost a second (bone setup, textures, GPU buffers)
struct slow_t
{
	u64 us;
	std::string name;
};
std::vector<slow_t> s_slow; // up to 5, slowest first, guarded by s_lock

// Models that cost real time when decoded (a stalker's skeleton and textures run about a second), kept across
// loads: they are queued first next time, so the workers start on the ones that decide the batch's length
std::unordered_map<std::string, u64> s_heavy;
const u64 heavy_us = 200000;
const u32 heavy_keep = 16; // more names than a level ever needs to start early

// The heavy list has to outlive the process. On the first load after a boot nothing has been decoded yet, so the
// models that cost about a second would start together with the spawn burst that needs them - and the main thread
// waits for the actor's visual within the first frames of it. With the list on disk they start with the loading
// screen instead, which is 2 s of lead time.
std::string heavy_path()
{
	std::string p;
	if (FS_Path* root = FS.get_path("$app_data_root$"))
		if (root->m_Path)
			p = root->m_Path;
	p += "nextray_heavy_models.txt";
	return p;
}

void load_heavy_locked()
{
	std::ifstream in(heavy_path().c_str());
	if (!in)
		return;
	std::string name;
	u64 us = 0;
	while (s_heavy.size() < heavy_keep && (in >> name >> us))
		s_heavy[name] = us;
}

void save_heavy_locked()
{
	if (s_heavy.empty())
		return;
	std::ofstream out(heavy_path().c_str(), std::ios::trunc);
	if (!out)
		return;
	for (const auto& kv : s_heavy)
		out << kv.first << ' ' << kv.second << '\n';
}

void note_slow_locked(u64 us, const std::string& name)
{
	if (us >= heavy_us && (s_heavy.count(name) || s_heavy.size() < heavy_keep)) s_heavy[name] = us;
	if (s_slow.size() == 5 && us <= s_slow.back().us)
		return;
	size_t at = 0;
	while (at < s_slow.size() && s_slow[at].us >= us)
		++at;
	s_slow.insert(s_slow.begin() + at, slow_t{us, name});
	if (s_slow.size() > 5) s_slow.pop_back();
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

std::deque<std::string>& tier_locked(priority_t prio)
{
	return prio == prio_backlog ? s_backlog : s_urgent;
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
					priority_t prio = prio_urgent;
					{
						std::unique_lock<std::mutex> lk(s_lock);
						s_work.wait(lk, [] { return s_stop.load() || !s_urgent.empty() || !s_backlog.empty(); });
						if (s_stop.load()) return;
						// Urgent first, always; the order inside a tier stays the queue order (heavies in front)
						std::deque<std::string>& from = s_urgent.empty() ? s_backlog : s_urgent;
						name = std::move(from.front());
						from.pop_front();
						auto it = s_jobs.find(name);
						// stolen by the main thread meanwhile, or the queue was reset under us
						if (it == s_jobs.end() || it->second.state != st_queued) continue;
						it->second.state = st_worker;
						prio = it->second.prio;
					}
					const auto t0 = std::chrono::steady_clock::now();
					if (s_decode) s_decode(name.c_str());
					const u64 us = u64(std::chrono::duration_cast<std::chrono::microseconds>(
					                       std::chrono::steady_clock::now() - t0)
					                       .count());
					{
						std::lock_guard<std::mutex> lk(s_lock);
						auto it = s_jobs.find(name);
						if (it != s_jobs.end() && it->second.state == st_worker) it->second.state = st_done;
						note_slow_locked(us, name);
					}
					if (prio == prio_backlog) ++s_backlog_run;
					if (s_queued.load() > 0) --s_queued;
					s_done.notify_all();
					++s_by_worker;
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
	std::vector<std::string> heavy;
	{
		std::lock_guard<std::mutex> lk(s_lock);
		s_main = std::this_thread::get_id();
		s_jobs.clear();
		s_urgent.clear();
		s_backlog.clear();
		s_queued = 0;
		s_by_worker = s_by_main = s_waits = s_wait_us = 0;
		s_queued_total = 0;
		s_urgent_total = s_backlog_total = s_backlog_run = 0;
		s_slow.clear();
		// First load of the process: take what the previous run left behind. Later loads: write down what this
		// run has learned, so the next boot starts them early too.
		if (s_heavy.empty())
			load_heavy_locked();
		else
			save_heavy_locked();
		heavy.reserve(s_heavy.size());
		for (const auto& kv : s_heavy)
			heavy.push_back(kv.first);
	}
	// Queue them before anything else: a load's first frames need the actor's visual, and it is one of these
	for (const auto& name : heavy)
		queue(name.c_str(), prio_urgent);
	if (!heavy.empty())
		Msg("* [model decode] starting %u heavy models early", u32(heavy.size()));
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
		save_heavy_locked();
		s_started = false;
		s_stop = false;
		s_jobs.clear();
		s_urgent.clear();
		s_backlog.clear();
		s_queued = 0;
	}
}

void wait_idle()
{
	if (!s_queued.load())
		return;
	std::unique_lock<std::mutex> lk(s_lock);
	s_done.wait(lk, [] { return s_queued.load() == 0; });
}

void queue(LPCSTR name, priority_t prio)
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
		s_jobs.emplace(key, job_t{st_queued, prio});
		std::deque<std::string>& q = tier_locked(prio);
		// Heavies first: four stalker models at a second each are the whole batch, and they decode in parallel
		if (s_heavy.find(key) != s_heavy.end()) q.push_front(key);
		else q.push_back(key);
		if (prio == prio_backlog) ++s_backlog_total;
		else ++s_urgent_total;
		++s_queued;
		++s_queued_total;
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
	priority_t prio;
	{
		std::lock_guard<std::mutex> lk(s_lock);
		auto it = s_jobs.find(key);
		if (it == s_jobs.end())
			return;
		state = it->second.state;
		prio = it->second.prio;
		if (state == st_done || state == st_main)
			return; // done, or this is our own steal recursing through Create
		if (state == st_queued)
			it->second.state = st_main;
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
			if (it != s_jobs.end() && it->second.state == st_main) it->second.state = st_done;
			note_slow_locked(us, key);
		}
		if (prio == prio_backlog) ++s_backlog_run;
		if (s_queued.load() > 0) --s_queued;
		s_done.notify_all();
		++s_by_main;
		return;
	}

	// A worker has it: wait for that one decode (something else may need to be spawned meanwhile)
	const auto t0 = std::chrono::steady_clock::now();
	{
		std::unique_lock<std::mutex> lk(s_lock);
		s_done.wait(lk,
		            [&]()
		            {
			            auto it = s_jobs.find(key);
			            return it == s_jobs.end() || it->second.state == st_done;
		            });
	}
	const auto us = u64(std::chrono::duration_cast<std::chrono::microseconds>(
	                       std::chrono::steady_clock::now() - t0)
	                       .count());
	s_wait_us += us;
	++s_waits;
	// A wait this long means one model that should have been decoded earlier or faster
	if (us > 100000)
		Msg("* [model decode] the main thread waited %llu ms for %s", us / 1000, key.c_str());
}

bool on_main_thread()
{
	// before the first reset() s_main matches no thread; nothing is decoding then, so every thread is the main one
	return s_main == std::thread::id() || std::this_thread::get_id() == s_main;
}

bool covered(LPCSTR name)
{
	if (!s_queued_total.load(std::memory_order_relaxed))
		return false;
	const std::string key = key_of(name);
	std::lock_guard<std::mutex> lk(s_lock);
	return s_jobs.find(key) != s_jobs.end();
}

void dump(LPCSTR where)
{
	if (!s_started && s_by_worker == 0 && s_by_main == 0)
		return;
	Msg("* [model decode] %s: %llu queued, %llu by workers, %llu stolen by the main thread, %llu waits (%llu us)",
	    where, u64(s_queued_total), u64(s_by_worker), u64(s_by_main), u64(s_waits), u64(s_wait_us));
	Msg("* [model decode] %s: %llu urgent, %llu backlog queued, %llu backlog run, %llu stolen by the main thread",
	    where, u64(s_urgent_total), u64(s_backlog_total), u64(s_backlog_run), u64(s_by_main));
	{
		std::lock_guard<std::mutex> lk(s_lock);
		save_heavy_locked(); // the first load after a boot has to learn them, so write them down as soon as we know
		if (!s_slow.empty())
		{
			std::string worst;
			for (const slow_t& e : s_slow)
			{
				char buf[160];
				xr_sprintf(buf, "%s %u ms", e.name.c_str(), u32(e.us / 1000));
				if (!worst.empty()) worst += ", ";
				worst += buf;
			}
			Msg("* [model decode] %s: slowest %s", where, worst.c_str());
		}
	}
}
} // namespace model_decode
