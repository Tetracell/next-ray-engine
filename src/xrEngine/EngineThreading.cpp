#include "stdafx.h"
#include "EngineThreading.h"
#include "CustomHUD.h"
#include "IGame_Persistent.h"
#include "IGame_Level.h"
#include "Rain.h"
#include "../../xrCDB/ISpatial.h"
#include "../../xrCDB/Frustum.h"
#include "Render.h"
#include "Irenderable.h"

ENGINE_API float ps_ai_path_budget_ms = 2.5f;
#include "../../Include/xrRender/Kinematics.h"

BOOL mt_Scheduler = TRUE;
extern BOOL mt_calc_bones_parallel;
BOOL mt_SchedulerRT = FALSE;

namespace
{
// Stamps a task body into the perf hub's frame record while the hub reads it
struct task_stamp
{
	u64* span;

	task_stamp(u32 task) : span(Device.frame_record_on ? Device.frame_record.task[task] : nullptr)
	{
		if (span)
			span[0] = CPU::QPC();
	}

	~task_stamp()
	{
		if (span)
			span[1] = CPU::QPC();
	}
};
}

void XRay::Engine::PreRenderThread()
{
	PROF_THREAD("Secondary Task 1");
	mt_timed t(mt_t_rain_particles);
	task_stamp stamp(CRenderDevice::FrameRecord::task_pre_render);

	// mt_rain_task 1: the rain runs as a task of its own (RainUpdateThread), so the particles, which the main thread
	// waits for in "Particles Wait", no longer start behind the rain's ray casts
	if (!ps_mt_rain_task)
		RainUpdateThread();

	if (g_pGamePersistent && Device.ParticleWorkerCallback)
	{
		PROF_EVENT("Process Particles", PROF_CAT(VFX));
		Device.ParticleWorkerCallback();
	}
}

void XRay::Engine::RainUpdateThread()
{
	if (g_pGamePersistent && g_pGamePersistent->pEnvironment && g_pGamePersistent->pEnvironment->eff_Rain)
	{
		PROF_EVENT("CEffect_Rain::UpdateItems", PROF_CAT(VFX));
		g_pGamePersistent->pEnvironment->eff_Rain->UpdateItems();
	}
}

void XRay::Engine::PreRenderPostTransformsThread()
{
    PROF_THREAD("Secondary Task 1.1");
    mt_timed t(mt_t_parallel_render);
    task_stamp stamp(CRenderDevice::FrameRecord::task_parallel_render);
    {
        PROF_EVENT("seqParallelRender", PROF_CAT(Rendering));
        for (auto& it : Device.seqParallelRender)
            it();
    }
}

struct SpatialSnapshot
{
	ISpatialShared ptr;
	IRenderable* pRenderable;
	IKinematics* pKin;
	float distSq;

	SpatialSnapshot(ISpatialShared _ptr, IRenderable* _pRenderable, IKinematics* _pKin, float _distSq) :
		ptr(_ptr), pRenderable(_pRenderable), pKin(_pKin), distSq(_distSq) {};
};
void XRay::Engine::CalculateBonesThread()
{
	PROF_THREAD("Secondary Task 3");
	task_stamp stamp(CRenderDevice::FrameRecord::task_bones);

	PROF_EVENT("CalculateBones", PROF_CAT(Animation));
	mt_timed t(mt_t_bones);

	if (!g_SpatialSpace) return;
	if (Device.Paused()) return;
	if (!psDeviceFlags.test(rsDrawDynamic)) return;
	if (!g_pGameLevel || !g_pGameLevel->bReady) return;
	if (!g_pGameLevel->CurrentEntity()) return;

	static CFrustum ViewBase;
	ViewBase.CreateFromMatrix(Device.mFullTransform_saved, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);

	static xr_vector<ISpatialShared> spatials = {};
    spatials.clear();
	g_SpatialSpace->q_sphere(
		spatials,
		ISpatial_DB::O_ORDERED,
		STYPE_RENDERABLE + STYPE_RENDERABLESHADOW + STYPE_PARTICLE + STYPE_LIGHTSOURCE,
		Device.vCameraPosition_saved,
		g_pGamePersistent->Environment().CurrentEnv->fog_distance
	);

	static xr_vector<SpatialSnapshot> spatialsSnapshot;
	spatialsSnapshot.clear();
	{
		for (const ISpatialShared& spatial : spatials)
		{
			if (!spatial)
				continue;

			float distSq = Device.vCameraPosition_saved.distance_to_sqr(spatial->spatial.sphere.P);
			if (!ViewBase.testSphere_dirty(spatial->spatial.sphere.P, spatial->spatial.sphere.R))
			{
				if (distSq > 62500.f)//250 m
					continue;
			}
				
			spatial->spatial_updatesector();

			if
			(
				(spatial->spatial.type & (STYPE_PARTICLE | STYPE_LIGHTSOURCE)) ||
				!(spatial->spatial.type & (STYPE_RENDERABLE | STYPE_RENDERABLESHADOW))
			)
				continue;

			auto renderable = spatial->dcast_Renderable();
			if (!(renderable && renderable->renderable.visual))
				continue;

			IKinematics* pKin = renderable->renderable.visual->dcast_PKinematics();
			if (!pKin)
				continue;

			spatialsSnapshot.emplace_back(spatial, renderable, pKin, distSq);
		}
	}

	static auto sortFunc = [](const SpatialSnapshot& _1, const SpatialSnapshot& _2) noexcept
	{
		return _1.distSq < _2.distSq;
	};
	std::sort(spatialsSnapshot.begin(), spatialsSnapshot.end(), sortFunc);

	if (!mt_calc_bones_parallel || spatialsSnapshot.size() < 4)
	{
		for (const auto& snapshot : spatialsSnapshot)
		{
			// renderable_lock: the MT renderer's workers calculate the bones of objects they gather (renderable_Render_safed)
			xrCriticalSectionGuard guard(&snapshot.pRenderable->renderable_lock);
			snapshot.pKin->CalculateBones(TRUE);
		}
		return;
	}

	// The animation tracks first, one model after another as before: their end callbacks run game code, some of it
	// Lua (script-controlled creatures), which must not run on two threads at once
	{
		PROF_EVENT("CalculateBones: tracks");
		for (const auto& snapshot : spatialsSnapshot)
		{
			xrCriticalSectionGuard guard(&snapshot.pRenderable->renderable_lock);
			snapshot.pKin->CalculateTracks();
		}
	}
	// Then the bones of the models on all cores. A model's bones are its own state, calculated under its own lock;
	// the bone callbacks (head and aim turning, ragdolls, attachments) read their own object only. The update
	// callbacks are held back: foot IK ray-picks other models, which takes their locks (two models picking each other
	// on two threads froze the game), so they run afterwards one model after another, as before
	{
		PROF_EVENT("CalculateBones: bones");
		xr_parallel_for(0u, u32(spatialsSnapshot.size()), [](u32 i)
		{
			xrCriticalSectionGuard guard(&spatialsSnapshot[i].pRenderable->renderable_lock);
			spatialsSnapshot[i].pKin->CalculateBones_HoldCallback(TRUE);
		});
	}
	{
		PROF_EVENT("CalculateBones: callbacks");
		for (const auto& snapshot : spatialsSnapshot)
		{
			xrCriticalSectionGuard guard(&snapshot.pRenderable->renderable_lock);
			snapshot.pKin->CalculateBones_RunCallback();
		}
	}
}

extern BOOL psLua_ParallelGC;
int psLua_ParallelGC_CallAmount = 25;
void XRay::Engine::GameThread()
{
	PROF_THREAD("Secondary Task 2")
	task_stamp stamp(CRenderDevice::FrameRecord::task_game);
		
	// we has granted permission to execute
	if (g_hud)
	{
		PROF_EVENT("g_hud OnFrameMT", PROF_CAT(UI));
		mt_timed t(mt_t_hud);
		g_hud->OnFrameMT();
	}

	if (g_pGameLevel && g_pGameLevel->bReady)
	{
		PROF_EVENT("SoundEvent_Dispatch", PROF_CAT(Audio));
		mt_timed t(mt_t_sound);
		g_pGameLevel->SoundEvent_Dispatch();
	}

	if (!Device.Paused())
	{
		if (mt_Scheduler)
		{
			PROF_EVENT("Sheduler Deferred", PROF_CAT(GameLogic));
            if (mt_SchedulerRT)
            {
                ::Engine.Sheduler.Update();
            }
            else
            {
                mt_timed t(mt_t_scheduler);
                ::Engine.Sheduler.UpdateDeferred();
                ::Engine.Sheduler.UpdateFinalize();
            }
		}
	}

	{
		PROF_EVENT("seqParallel", PROF_CAT(GameLogic));
		mt_timed t(mt_t_parallel);
		for (u32 pit = 0; pit < Device.seqParallel.size(); pit++)
			Device.seqParallel[pit]();
		Device.seqParallel.clear();
	}

	{
		PROF_EVENT("seqPathBuild", PROF_CAT(Navigation));
		if (!Device.Paused() && !Device.seqPathBuild.empty())
		{
			// Spread squad-aggro level-path A* bursts across frames (<= 2.5 ms/frame) while
			// always executing at least one queued build per frame so nothing starves.
			// ai_path_budget_ms (2.5), 0 = no budget: every queued build runs this frame, as before
			const u64 budget_ticks = (ps_ai_path_budget_ms > 0.f && Device.dwPrecacheFrame == 0 && CPU::qpc_freq)
				? static_cast<u64>(double(CPU::qpc_freq) * (double(ps_ai_path_budget_ms) / 1000.0))
				: 0ull;
			const u64 start_qpc = budget_ticks ? CPU::QPC() : 0ull;

			u32 processed = 0;
			while (!Device.seqPathBuild.empty())
			{
				if (processed > 0 && budget_ticks && (CPU::QPC() - start_qpc) >= budget_ticks)
					break;
				auto cb = Device.seqPathBuild.front();
				Device.seqPathBuild.pop_front();
				++processed;
				cb();
			}
		}
	}

	// Physics contact callbacks in seqFrameMT can enter Lua. Do before GC
	{
		PROF_EVENT("seqFrameMT", PROF_CAT(GameLogic));
		mt_timed t(mt_t_frame_mt);
		Device.seqFrameMT.Process(rp_Frame);
	}

    // demonized: While Renderer prepares frame and GPU renders it, use time opportunity to repeatedly call Lua GC with small step value
    // Reduces stutters since less work will be done in main GC step or no work at all
    static auto LuaGC = []()
    {
        PROF_EVENT("seqLuaGC", PROF_CAT(Script));
        mt_timed t(mt_t_lua_gc);
        Device.LuaGCFrameStart.store(CPU::QPC(), std::memory_order_relaxed);
        // Do at least once
        do
        {
            PROF_EVENT("LuaGC step", PROF_CAT(Script));
            Device.LuaGCCount++;
            const u64 stepStart = CPU::QPC();
            const int gcComplete = Device.LuaGC();
            const u64 stepCost = CPU::QPC() - stepStart;
            const u64 previousStepCost = Device.LuaGCStepCost;
            const u64 averageStepCost = previousStepCost
                ? (previousStepCost * 3 + stepCost) / 4
                : stepCost;
            Device.LuaGCStepCost = averageStepCost;

            if (gcComplete == 1) // 1 informs that GC cycle is complete
            {
                Device.LuaGCDone = true;
                break;
            }

            if (!Device.isRendering.load(std::memory_order_relaxed) || Device.LuaGCCount >= psLua_ParallelGC_CallAmount)
                break;

            const u64 renderDuration = Device.LuaGCRenderDuration.load(std::memory_order_relaxed);
            const u64 frameStart = Device.LuaGCFrameStart.load(std::memory_order_relaxed);
            const u64 elapsed = CPU::QPC() - frameStart;
            const u64 remaining = renderDuration > elapsed ? renderDuration - elapsed : 0;
            const u64 predictedStepCost = (stepCost > averageStepCost ? stepCost : averageStepCost);
            if (remaining <= predictedStepCost + predictedStepCost / 4)
                break;

        } while (true);
    };
    if (psLua_ParallelGC && Device.LuaGC)
        Device.secondary_tasks.run(LuaGC);
}
