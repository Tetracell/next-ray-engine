#include "stdafx.h"
#pragma hdrstop

#include "ParticleEffect.h"
#include "CHudInitializer.h"
#include <tbb/parallel_for.h>
#include <tbb/blocked_range.h>
#include <atomic>
#include "../../xrEngine/IRenderable.h"

#ifndef _EDITOR
#include <xmmintrin.h>
#endif

using namespace PAPI;
using namespace PS;

static void ApplyTexgen(CBackend& cmd_list, const Fmatrix& mVP)
{
	Fmatrix mTexgen;

#if defined(USE_DX10) || defined(USE_DX11)
	Fmatrix mTexelAdjust =
	{
		0.5f, 0.0f, 0.0f, 0.0f,
		0.0f, -0.5f, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		0.5f, 0.5f, 0.0f, 1.0f
	};
#else	//	USE_DX10
	float _w = float(RDEVICE.dwWidth);
	float _h = float(RDEVICE.dwHeight);
	float o_w = (.5f / _w);
	float o_h = (.5f / _h);
	Fmatrix mTexelAdjust =
	{
		0.5f, 0.0f, 0.0f, 0.0f,
		0.0f, -0.5f, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		0.5f + o_w, 0.5f + o_h, 0.0f, 1.0f
	};
#endif	//	USE_DX10

	mTexgen.mul(mTexelAdjust, mVP);
	cmd_list.set_c("mVPTexgen", mTexgen);
}

void PS::OnEffectParticleBirth(void* owner, u32, PAPI::Particle& m, u32)
{
	CParticleEffect* PE = static_cast<CParticleEffect*>(owner);
	VERIFY(PE);
	CPEDef* PED = PE->GetDefinition();
	if (PED)
	{
		if (PED->m_Flags.is(CPEDef::dfRandomFrame))
			m.frame = (u16)iFloor(Random.randI(PED->m_Frame.m_iFrameCount) * 255.f);
		if (PED->m_Flags.is(CPEDef::dfAnimated) && PED->m_Flags.is(CPEDef::dfRandomPlayback) && Random.randI(2))
			m.flags.set(Particle::ANIMATE_CCW,TRUE);
	}
}

void PS::OnEffectParticleDead(void*, u32, PAPI::Particle&, u32)
{
	//	CPEDef* PE = static_cast<CPEDef*>(owner);
}

//------------------------------------------------------------------------------
// class CParticleEffect
//------------------------------------------------------------------------------
CParticleEffect::CParticleEffect()
{
	m_HandleEffect = ParticleManager()->CreateEffect(1);
	VERIFY(m_HandleEffect>=0);
	m_HandleActionList = ParticleManager()->CreateActionList();
	VERIFY(m_HandleActionList>=0);
	m_RT_Flags.zero();
	m_Def = 0;
	m_fElapsedLimit = 0.f;
	m_MemDT = 0;
	m_InitialPosition.set(0, 0, 0);
	m_DestroyCallback = 0;
	m_CollisionCallback = 0;
	m_XFORM.identity();
}

CParticleEffect::~CParticleEffect()
{
	// Log					("--- destroy PE");
	OnDeviceDestroy();
	ParticleManager()->DestroyEffect(m_HandleEffect);
	ParticleManager()->DestroyActionList(m_HandleActionList);
}

void CParticleEffect::Play()
{
	m_collision_bounds_valid = false;
	m_RT_Flags.set(flRT_DefferedStop,FALSE);
	m_RT_Flags.set(flRT_Playing,TRUE);
	ParticleManager()->PlayEffect(m_HandleEffect, m_HandleActionList);
}

void CParticleEffect::Stop(BOOL bDefferedStop)
{
	ParticleManager()->StopEffect(m_HandleEffect, m_HandleActionList, bDefferedStop);
	if (bDefferedStop)
	{
		m_RT_Flags.set(flRT_DefferedStop,TRUE);
	}
	else
	{
		m_RT_Flags.set(flRT_Playing,FALSE);
	}
}

void CParticleEffect::RefreshShader()
{
	OnDeviceDestroy();
	OnDeviceCreate();
}

void CParticleEffect::UpdateParent(const Fmatrix& m, const Fvector& velocity, BOOL bXFORM)
{
	const bool was_local = m_RT_Flags.is(flRT_XFORM) != 0;
	const Fvector& origin = was_local ? m_XFORM.c : m_InitialPosition;
	if (was_local != (bXFORM != FALSE) || !origin.similar(m.c))
		m_collision_bounds_valid = false;
	m_RT_Flags.set(flRT_XFORM, bXFORM);
	if (bXFORM) m_XFORM.set(m);
	else
	{
		m_InitialPosition = m.c;
		ParticleManager()->Transform(m_HandleActionList, m, velocity);
	}
}

#ifndef _EDITOR
// stat_particles [seconds]: each particle effect's update cost while it runs (the particle worker, or the main thread
// when it waits), its instances, particles and collision rays, the top ones to the log. Finds the effect behind a
// slow "Particles Wait" / mt_rain_particles_ms without guessing.
extern thread_local u32 g_pe_collision_rays;

static Fsphere world_particle_sphere(const CParticleEffect& effect, const Fbox& box)
{
	Fbox world_box;
	if (effect.m_RT_Flags.is(CParticleEffect::flRT_XFORM))
		world_box.xform(box, effect.m_XFORM);
	else
		world_box = box;
	Fsphere sphere;
	world_box.getsphere(sphere.P, sphere.R);
	return sphere;
}
namespace particle_stats
{
	struct def_stats
	{
		u64 ticks = 0, updates = 0, particles = 0, rays = 0;
		double dist_sum = 0.0;
		float dist_min = flt_max;
	};
	static xrCriticalSection s_lock;
	static xr_unordered_map<const CPEDef*, def_stats> s_defs;
	static std::atomic<bool> s_active{ false };
	static u32 s_frame_start = 0, s_end_time = 0;
	static u64 s_ticks_total = 0;

	bool enabled()
	{
		return s_active.load(std::memory_order_relaxed);
	}

	void start(float seconds)
	{
		xrCriticalSectionGuard g(s_lock);
		s_defs.clear();
		s_ticks_total = 0;
		s_frame_start = Device.dwFrame;
		s_end_time = Device.dwTimeGlobal + iFloor(seconds * 1000.f);
		s_active = true;
		Msg("* [Particles] measuring for %.0f s...", seconds);
	}

	// With s_lock held
	static void finish()
	{
		s_active = false;
		const u32 frames = _max(1u, Device.dwFrame - s_frame_start);
		const double ms_per_tick = 1000.0 / double(CPU::qpc_freq);
		xr_vector<std::pair<const CPEDef*, def_stats*>> rows;
		rows.reserve(s_defs.size());
		u64 rays_total = 0, particles_total = 0, updates_total = 0;
		for (auto& it : s_defs)
		{
			rows.emplace_back(it.first, &it.second);
			rays_total += it.second.rays;
			particles_total += it.second.particles;
			updates_total += it.second.updates;
		}
		std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second->ticks > b.second->ticks; });
		Msg("* [Particles] per frame over %u frames: update %.2f ms, %.1f effects updated, %.0f particles, %.0f collision rays (%u kinds of effect)",
			frames, double(s_ticks_total) * ms_per_tick / frames, double(updates_total) / frames,
			double(particles_total) / frames, double(rays_total) / frames, u32(rows.size()));
		Msg("*   %-52s %8s %7s %9s %8s %7s %7s", "effect", "ms", "count", "particles", "rays", "dist", "nearest");
		const u32 n = _min(u32(rows.size()), 30u);
		for (u32 i = 0; i < n; i++)
		{
			const def_stats& d = *rows[i].second;
			const double upd = double(_max(d.updates, 1ull));
			Msg("*   %-52s %8.3f %7.1f %9.0f %8.0f %7.1f %7.1f%s", rows[i].first->Name(), double(d.ticks) * ms_per_tick / frames,
				double(d.updates) / frames, double(d.particles) / frames, double(d.rays) / frames, d.dist_sum / upd,
				d.dist_min == flt_max ? -1.f : d.dist_min, rows[i].first->m_Flags.is(CPEDef::dfCollisionDyn) ? " (collides with objects)" :
				rows[i].first->m_Flags.is(CPEDef::dfCollision) ? " (collides)" : "");
		}
		s_defs.clear();
		xrLogger::FlushLog();
	}

	struct scope
	{
		CParticleEffect* pe;
		u64 t0 = 0;
		u32 rays0 = 0;
		explicit scope(CParticleEffect* e) : pe(e)
		{
			if (!enabled())
				return;
			rays0 = g_pe_collision_rays;
			t0 = CPU::QPC();
		}
		~scope()
		{
			if (!t0)
				return;
			const u64 dt = CPU::QPC() - t0;
			const u32 rays = g_pe_collision_rays - rays0;
			const CPEDef* def = pe->GetDefinition();
			if (!def)
				return;
			PAPI::Particle* particles = nullptr;
			u32 p_cnt = 0;
			ParticleManager()->GetParticles(pe->GetHandleEffect(), particles, p_cnt);
			const float dist = Device.vCameraPosition.distance_to(
				pe->m_RT_Flags.is(CParticleEffect::flRT_XFORM)
					? world_particle_sphere(*pe, pe->vis.box).P : pe->vis.sphere.P);

			xrCriticalSectionGuard g(s_lock);
			if (!s_active)
				return;
			if (Device.dwTimeGlobal >= s_end_time)
			{
				finish();
				return;
			}
			def_stats& d = s_defs[def];
			d.ticks += dt;
			d.updates++;
			d.particles += p_cnt;
			d.rays += rays;
			d.dist_sum += dist;
			if (dist < d.dist_min)
				d.dist_min = dist;
			s_ticks_total += dt;
		}
	};
}
#endif

// r__particle_collision_dist: effects farther than this from the camera skip their collision rays (0 = always collide).
// 01-01 swamp: Campfire Visual Rework's wind effects cast ~700 rays a frame from campfires ~565 m away on average
extern float ps_r__particle_collision_dist;
bool CParticleEffect::collision_in_range(const PAPI::Particle* particles, u32 count) const
{
#ifndef _EDITOR
	const float cutoff = ps_r__particle_collision_dist;
	if (cutoff <= 0.f || !m_collision_bounds_valid || !count)
		return true;

	const Fsphere bounds = m_RT_Flags.is(flRT_XFORM) ? world_particle_sphere(*this, vis.box) : vis.sphere;
	const auto outside = [&](const Fsphere& sphere)
	{
		const float d = cutoff + sphere.R;
		return Device.vCameraPosition.distance_to_sqr(sphere.P) > d * d;
	};
	if (!outside(bounds))
		return true;

	// The simulation has already advanced. Check the current ray segments
	// before skipping a distant effect that may have moved or spawned nearby.
	Fbox swept;
	swept.invalidate();
	for (u32 i = 0; i < count; ++i)
	{
		const auto& p = particles[i];
		if (!_valid(p.pos) || !_valid(p.posB))
			return true;
		swept.modify(p.pos);
		swept.modify(p.posB);
	}
	return !outside(world_particle_sphere(*this, swept));
#else
	return true;
#endif
}

void CParticleEffect::OnFrame(u32 frame_dt)
{
#ifndef _EDITOR
	particle_stats::scope stat_scope(this);
#endif
	if (0==m_RT_Flags.is(flRT_LiveUpdate))
	{
		if (m_Def && m_RT_Flags.is(flRT_Playing))
		{
			m_MemDT += frame_dt;

			int StepCount = 0;
			u32 uDT_STEP = m_Def->GetUStep();
			float fDT_STEP = m_Def->GetFStep();
			if (m_MemDT >= uDT_STEP)
			{
				// allow maximum of three steps (99ms) to avoid slowdown after loading
				// it will really skip updates at less than 10fps, which is unplayable
				StepCount = m_MemDT / uDT_STEP;
				m_MemDT = m_MemDT % uDT_STEP;
				clamp(StepCount, 0, 3);
			}

			for (; StepCount; StepCount--)
			{
				if (m_Def->m_Flags.is(CPEDef::dfTimeLimit))
				{
					if (!m_RT_Flags.is(flRT_DefferedStop))
					{
						m_fElapsedLimit -= fDT_STEP;
						if (m_fElapsedLimit < 0.f)
						{
							m_fElapsedLimit = m_Def->m_fTimeLimit;
							Stop(true);
							break;
						}
					}
				}
				ParticleManager()->Update(m_HandleEffect, m_HandleActionList, fDT_STEP);

				PAPI::Particle* particles;
				u32 p_cnt;
				ParticleManager()->GetParticles(m_HandleEffect, particles, p_cnt);

				// our actions
				if (m_Def->m_Flags.is(CPEDef::dfFramed | CPEDef::dfAnimated))
					m_Def->ExecuteAnimate(particles, p_cnt, fDT_STEP);
				if (m_Def->m_Flags.is(CPEDef::dfCollision) && collision_in_range(particles, p_cnt))
				{
					m_Def->ExecuteCollision(particles, p_cnt, fDT_STEP, this, m_CollisionCallback);
					ParticleManager()->GetParticles(m_HandleEffect, particles, p_cnt);
				}

				m_collision_bounds_valid = false;
				
				//-move action
				if (p_cnt)
				{
					vis.box.invalidate();
					float p_size = 0.f;
					for (u32 i = 0; i < p_cnt; i++)
					{
						Particle& m = particles[i];
						if(!RImplementation.ViewBase.testSphere_dirty(vis.sphere.P, vis.sphere.R))
						{
							m.posI.set(m.pos);
							m.rotI.set(m.rot);
							m.velI.set(m.vel);
							m.sizeI.set(m.size);
						}
						vis.box.modify((Fvector&)m.pos);
						if (m.size.x > p_size) p_size = m.size.x;
						if (m.size.y > p_size) p_size = m.size.y;
						if (m.size.z > p_size) p_size = m.size.z;
					}
					vis.box.grow(p_size);
					vis.box.getsphere(vis.sphere.P, vis.sphere.R);
					m_collision_bounds_valid = vis.box.is_valid() && _valid(vis.sphere.P) && _valid(vis.sphere.R);
				}
				if (m_RT_Flags.is(flRT_DefferedStop) && (0 == p_cnt))
				{
					m_RT_Flags.set(flRT_Playing | flRT_DefferedStop, FALSE);
					break;
				}
			}
		}
		else
		{
			vis.box.set(m_InitialPosition, m_InitialPosition);
			vis.box.grow(EPS_L);
			vis.box.getsphere(vis.sphere.P, vis.sphere.R);
		}
	}
	else
	{
		if (m_Def && m_RT_Flags.is(flRT_Playing))
		{
			ParticleManager()->Update(m_HandleEffect, m_HandleActionList, Device.fTimeDelta);
			PAPI::Particle* particles = NULL;
			u32 p_cnt = 0;
			ParticleManager()->GetParticles(m_HandleEffect, particles, p_cnt);
			if (!particles)
			{
				m_collision_bounds_valid = false;
				return;
			}
			if (m_Def->m_Flags.is(CPEDef::dfFramed | CPEDef::dfAnimated))
				m_Def->ExecuteAnimate(particles, p_cnt, Device.fTimeDelta);
			if (m_Def->m_Flags.is(CPEDef::dfCollision) && collision_in_range(particles, p_cnt))
			{
				m_Def->ExecuteCollision(particles, p_cnt, Device.fTimeDelta, this, m_CollisionCallback);
				ParticleManager()->GetParticles(m_HandleEffect, particles, p_cnt);
			}

			m_collision_bounds_valid = false;
			if (p_cnt)
			{
				vis.box.invalidate();
				float p_size = 0.f;
				for (u32 i = 0; i < p_cnt; i++)
				{
					Particle& m = particles[i];
					if (!_valid(m.pos)) continue;
					vis.box.modify(Fvector(m.pos));
					if (m.size.x > p_size) p_size = m.size.x;
					if (m.size.y > p_size) p_size = m.size.y;
					if (m.size.z > p_size) p_size = m.size.z;
				}
				vis.box.grow(p_size);
				vis.box.getsphere(vis.sphere.P, vis.sphere.R);
				m_collision_bounds_valid = vis.box.is_valid() && _valid(vis.sphere.P) && _valid(vis.sphere.R);
			}
			
			bool deffered_stop = true;
			if (m_Def->m_Flags.is(CPEDef::dfTimeLimit))
			{
				if (!m_RT_Flags.is(flRT_DefferedStop))
				{
					m_fElapsedLimit -= Device.fTimeDelta;
					if (m_fElapsedLimit < 0.f)
					{
						m_fElapsedLimit = m_Def->m_fTimeLimit;
						Stop(true);
						deffered_stop = false;
					}
				}
			}
			if (deffered_stop && m_RT_Flags.is(flRT_DefferedStop) && (0 == p_cnt))
				m_RT_Flags.set(flRT_Playing | flRT_DefferedStop, FALSE);
		}
		else
		{
			vis.box.set(m_InitialPosition, m_InitialPosition);
			vis.box.grow(EPS_L);
			vis.box.getsphere(vis.sphere.P, vis.sphere.R);
		}
	}
}

BOOL CParticleEffect::Compile(CPEDef* def)
{
	m_collision_bounds_valid = false;
	m_Def = def;
	if (m_Def)
	{
		// refresh shader
		RefreshShader();

		// append actions
		IReader F(m_Def->m_Actions.pointer(), m_Def->m_Actions.size());
		ParticleManager()->LoadActions(m_HandleActionList, F);
		ParticleManager()->SetMaxParticles(m_HandleEffect, m_Def->m_MaxParticles);
		ParticleManager()->SetCallback(m_HandleEffect, OnEffectParticleBirth, OnEffectParticleDead, this, 0);
		// time limit
		if (m_Def->m_Flags.is(CPEDef::dfTimeLimit))
			m_fElapsedLimit = m_Def->m_fTimeLimit;
	}
	if (def) shader = def->m_CachedShader;
	return TRUE;
}

void CParticleEffect::SetBirthDeadCB(PAPI::OnBirthParticleCB bc, PAPI::OnDeadParticleCB dc, void* owner, u32 p)
{
	ParticleManager()->SetCallback(m_HandleEffect, bc, dc, owner, p);
}

u32 CParticleEffect::ParticlesCount()
{
	return ParticleManager()->GetParticlesCount(m_HandleEffect);
}

//------------------------------------------------------------------------------
// Render
//------------------------------------------------------------------------------
void CParticleEffect::Copy(dxRender_Visual*)
{
	FATAL("Can't duplicate particle system - NOT IMPLEMENTED");
}

void CParticleEffect::OnDeviceCreate()
{
	if (m_Def)
	{
		if (m_Def->m_Flags.is(CPEDef::dfSprite))
		{
			geom.create(FVF::F_LIT, dxRenderDeviceRender::Instance().Vertex.Buffer(), dxRenderDeviceRender::Instance().QuadIB);
			if (m_Def) shader = m_Def->m_CachedShader;
		}
	}
}

void CParticleEffect::OnDeviceDestroy()
{
	if (m_Def)
	{
		if (m_Def->m_Flags.is(CPEDef::dfSprite))
		{
			geom.destroy();
			shader.destroy();
		}
	}
}

#ifndef _EDITOR
//----------------------------------------------------
IC void FillSprite_fpu(FVF::LIT*& pv, const Fvector& T, const Fvector& R, const Fvector& pos, const Fvector2& lt,
                       const Fvector2& rb, float r1, float r2, u32 clr, float angle)
{
	float sa = _sin(angle);
	float ca = _cos(angle);

	Fvector Vr, Vt;

	Vr.x = T.x * r1 * sa + R.x * r1 * ca;
	Vr.y = T.y * r1 * sa + R.y * r1 * ca;
	Vr.z = T.z * r1 * sa + R.z * r1 * ca;

	Vt.x = T.x * r2 * ca - R.x * r2 * sa;
	Vt.y = T.y * r2 * ca - R.y * r2 * sa;
	Vt.z = T.z * r2 * ca - R.z * r2 * sa;

	Fvector a, b, c, d;

	a.sub(Vt, Vr);
	b.add(Vt, Vr);

	c.invert(a);
	d.invert(b);

	pv->set(d.x + pos.x, d.y + pos.y, d.z + pos.z, clr, lt.x, rb.y);
	pv++;
	pv->set(a.x + pos.x, a.y + pos.y, a.z + pos.z, clr, lt.x, lt.y);
	pv++;
	pv->set(c.x + pos.x, c.y + pos.y, c.z + pos.z, clr, rb.x, rb.y);
	pv++;
	pv->set(b.x + pos.x, b.y + pos.y, b.z + pos.z, clr, rb.x, lt.y);
	pv++;
}

#include "../../xrCore/Lock.hpp"

Lock m_sprite_section;

IC void FillSprite(FVF::LIT*& pv, const Fvector& T, const Fvector& R, const Fvector& pos, const Fvector2& lt,
                   const Fvector2& rb, float r1, float r2, u32 clr, float sina, float cosa)
{
	m_sprite_section.Enter();

	__m128 Vr, Vt, _T, _R, _pos, _zz, _sa, _ca, a, b, c, d;

	_sa = _mm_set1_ps(sina);
	_ca = _mm_set1_ps(cosa);

	_T = _mm_load_ss((float*)&T.x);
	_T = _mm_loadh_pi(_T, (__m64*)&T.y);

	_R = _mm_load_ss((float*)&R.x);
	_R = _mm_loadh_pi(_R, (__m64*)&R.y);

	_pos = _mm_load_ss((float*)&pos.x);
	_pos = _mm_loadh_pi(_pos, (__m64*)&pos.y);

	_zz = _mm_setzero_ps();

	Vr = _mm_mul_ps(_mm_set1_ps(r1), _mm_add_ps(_mm_mul_ps(_T, _sa), _mm_mul_ps(_R, _ca)));
	Vt = _mm_mul_ps(_mm_set1_ps(r2), _mm_sub_ps(_mm_mul_ps(_T, _ca), _mm_mul_ps(_R, _sa)));

	a = _mm_sub_ps(Vt, Vr);
	b = _mm_add_ps(Vt, Vr);
	c = _mm_sub_ps(_zz, a);
	d = _mm_sub_ps(_zz, b);

	a = _mm_add_ps(a, _pos);
	d = _mm_add_ps(d, _pos);
	b = _mm_add_ps(b, _pos);
	c = _mm_add_ps(c, _pos);

	_mm_store_ss((float*)&pv->p.x, d);
	_mm_storeh_pi((__m64*)&pv->p.y, d);
	pv->color = clr;
	pv->t.set(lt.x, rb.y);
	pv++;

	_mm_store_ss((float*)&pv->p.x, a);
	_mm_storeh_pi((__m64*)&pv->p.y, a);
	pv->color = clr;
	pv->t.set(lt.x, lt.y);
	pv++;

	_mm_store_ss((float*)&pv->p.x, c);
	_mm_storeh_pi((__m64*)&pv->p.y, c);
	pv->color = clr;
	pv->t.set(rb.x, rb.y);
	pv++;

	_mm_store_ss((float*)&pv->p.x, b);
	_mm_storeh_pi((__m64*)&pv->p.y, b);
	pv->color = clr;
	pv->t.set(rb.x, lt.y);
	pv++;

	m_sprite_section.Leave();
}

IC void FillSprite(FVF::LIT*& pv, const Fvector& pos, const Fvector& dir, const Fvector2& lt, const Fvector2& rb,
                   float r1, float r2, u32 clr, float sina, float cosa)
{
#ifdef _GPA_ENABLED
		TAL_SCOPED_TASK_NAMED( "FillSpriteTransform()" );
#endif // _GPA_ENABLED

	const Fvector& T = dir;
	Fvector R;

	// R.crossproduct(T,RDEVICE.vCameraDirection).normalize_safe();

	__m128 _t, _t1, _t2, _r, _r1, _r2;

	// crossproduct

	_t = _mm_load_ss((float*)&T.x);
	_t = _mm_loadh_pi(_t, (__m64*)&T.y);

	_r = _mm_load_ss((float*)&RDEVICE.vCameraDirection.x);
	_r = _mm_loadh_pi(_r, (__m64*)&RDEVICE.vCameraDirection.y);

	_t1 = _mm_shuffle_ps(_t, _t, _MM_SHUFFLE(0, 3, 1, 2));
	_t2 = _mm_shuffle_ps(_t, _t, _MM_SHUFFLE(2, 0, 1, 3));

	_r1 = _mm_shuffle_ps(_r, _r, _MM_SHUFFLE(2, 0, 1, 3));
	_r2 = _mm_shuffle_ps(_r, _r, _MM_SHUFFLE(0, 3, 1, 2));

	_t1 = _mm_mul_ps(_t1, _r1);
	_t2 = _mm_mul_ps(_t2, _r2);

	_t1 = _mm_sub_ps(_t1, _t2); // z | y | 0 | x

	// normalize_safe

	_t2 = _mm_mul_ps(_t1, _t1); // zz | yy | 00 | xx
	_r1 = _mm_movehl_ps(_t2, _t2); // zz | yy | zz | yy
	_t2 = _mm_add_ss(_t2, _r1); // zz | yy | 00 | xx + yy
	_r1 = _mm_shuffle_ps(_r1, _r1, _MM_SHUFFLE(1, 1, 1, 1)); // zz | zz | zz | zz
	_t2 = _mm_add_ss(_t2, _r1); // zz | yy | 00 | xx + yy + zz

	_r1 = _mm_set_ss(std::numeric_limits<float>::min());

	if (_mm_comigt_ss(_t2, _r1))
	{
		_t2 = _mm_rsqrt_ss(_t2);
		_t2 = _mm_shuffle_ps(_t2, _t2, _MM_SHUFFLE(0, 0, 0, 0));
		_t1 = _mm_mul_ps(_t1, _t2);
	}

	_mm_store_ss((float*)&R.x, _t1);
	_mm_storeh_pi((__m64*)&R.y, _t1);

	FillSprite(pv, T, R, pos, lt, rb, r1, r2, clr, sina, cosa);
}

struct PRS_PARAMS
{
	FVF::LIT* pv;
	u32 p_from;
	u32 p_to;
	PAPI::Particle* particles;
	CParticleEffect* pPE;
};

__forceinline void magnitude_sse(Fvector& vec, float& res)
{
	__m128 tv, tu;

	tv = _mm_load_ss((float*)&vec.x); // tv = 0 | 0 | 0 | x
	tv = _mm_loadh_pi(tv, (__m64*)&vec.y); // tv = z | y | 0 | x
	tv = _mm_mul_ps(tv, tv); // tv = zz | yy | 0 | xx
	tu = _mm_movehl_ps(tv, tv); // tu = zz | yy | zz | yy
	tv = _mm_add_ss(tv, tu); // tv = zz | yy | 0 | xx + yy
	tu = _mm_shuffle_ps(tu, tu, _MM_SHUFFLE(1, 1, 1, 1)); // tu = zz | zz | zz | zz
	tv = _mm_add_ss(tv, tu); // tv = zz | yy | 0 | xx + yy + zz
	tv = _mm_sqrt_ss(tv); // tv = zz | yy | 0 | sqrt( xx + yy + zz )
	_mm_store_ss((float*)&res, tv);
}

bool ParticleRenderStream(FVF::LIT* pv, u32 count, PAPI::Particle * particles, CParticleEffect * pPE)
{
	float sina = 0.0f, cosa = 0.0f;
	// Xottab_DUTY: changed angle to be float instead of DWORD
	// But it must be 0xFFFFFFFF or otherwise some particles won't play
	float angle = 0xFFFFFFFF;


	for (u32 i = 0; i != count; ++i)
	{
		PAPI::Particle& m = particles[i];
		{
			if (pPE->m_RT_Flags.is(CParticleEffect::flRT_LiveUpdate))
			{
				m.posI.set(m.pos);
				m.rotI.set(m.rot);
				m.velI.set(m.vel);
				m.sizeI.set(m.size);
			}
			else if (!RCache.bus_object.redraw)
			{
				float dt = 1.f-10.f*Device.fTimeDelta;
				clamp(dt,0.f,0.99f);
				m.posI.inertion(m.pos, dt);
				m.rotI.inertion(m.rot, dt);
				m.velI.inertion(m.vel, dt);
				m.sizeI.inertion(m.size, dt);
			}
		}

		Fvector wp_eff;
		pPE->m_XFORM.transform_tiny(wp_eff, m.posI);

		if (Device.vCameraPosition.distance_to_sqr(wp_eff) > _sqr(g_pGamePersistent->Environment().CurrentEnv->fog_distance))
		{
			return true;
		}

		Fvector2 lt, rb;
		lt.set(0.f, 0.f);
		rb.set(1.f, 1.f);

		if (angle != m.rotI.x)
		{
			angle = m.rotI.x;
			sina = std::sinf(angle);
			cosa = std::cosf(angle);
		}

		if (pPE->m_Def->m_Flags.is(CPEDef::dfFramed))
			pPE->m_Def->m_Frame.CalculateTC(iFloor(float(m.frame) / 255.f), lt, rb);

		float r_x = m.sizeI.x * 0.5f;
		float r_y = m.sizeI.y * 0.5f;
		float speed = 0.f;
		bool speed_calculated = false;

		if (pPE->m_Def->m_Flags.is(CPEDef::dfVelocityScale))
		{
			magnitude_sse(m.velI, speed);
			speed_calculated = true;
			r_x += speed * pPE->m_Def->m_VelocityScale.x;
			r_y += speed * pPE->m_Def->m_VelocityScale.y;
		}

		if (pPE->m_Def->m_Flags.is(CPEDef::dfAlignToPath))
		{
			if (!speed_calculated)
				magnitude_sse(m.velI, speed);
			if ((speed < EPS_S) && pPE->m_Def->m_Flags.is(CPEDef::dfWorldAlign))
			{
				Fmatrix M;
				M.setXYZ(pPE->m_Def->m_APDefaultRotation);
				if (pPE->m_RT_Flags.is(CParticleEffect::flRT_XFORM))
				{
					M.mulA_43(pPE->m_XFORM);
					FillSprite(pv, M.k, M.i, wp_eff, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
				}
				else
				{
					FillSprite(pv, M.k, M.i, m.posI, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
				}
			}
			else if ((speed >= EPS_S) && pPE->m_Def->m_Flags.is(CPEDef::dfFaceAlign))
			{
				Fmatrix M;
				M.identity();
				M.k.div(m.velI, speed);
				M.j.set(0, 1, 0);
				if (_abs(M.j.dotproduct(M.k)) > .99f)
					M.j.set(0, 0, 1);
				M.i.crossproduct(M.j, M.k);
				M.i.normalize();
				M.j.crossproduct(M.k, M.i);
				M.j.normalize();
				if (pPE->m_RT_Flags.is(CParticleEffect::flRT_XFORM))
				{
					M.mulA_43(pPE->m_XFORM);
					FillSprite(pv, M.j, M.i, wp_eff, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
				}
				else
				{
					FillSprite(pv, M.j, M.i, m.posI, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
				}
			}
			else
			{
				Fvector dir;
				if (speed >= EPS_S)
					dir.div(m.velI, speed);
				else
					dir.setHP(-pPE->m_Def->m_APDefaultRotation.y, -pPE->m_Def->m_APDefaultRotation.x);
				if (pPE->m_RT_Flags.is(CParticleEffect::flRT_XFORM))
				{
					Fvector d;
					pPE->m_XFORM.transform_dir(d, dir);
					FillSprite(pv, wp_eff, d, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
				}
				else
				{
					FillSprite(pv, m.posI, dir, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
				}
			}
		}
		else
		{
			if (pPE->m_RT_Flags.is(CParticleEffect::flRT_XFORM))
			{
				FillSprite(pv, RDEVICE.vCameraTop, RDEVICE.vCameraRight, wp_eff, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
			}
			else
			{
				FillSprite(pv, RDEVICE.vCameraTop, RDEVICE.vCameraRight, m.posI, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
			}
		}
	}
	return false;
}

void CParticleEffect::Render(CBackend& cmd_list, float, u32)
{
#ifdef _GPA_ENABLED
		TAL_SCOPED_TASK_NAMED( "CParticleEffect::Render()" );
#endif // _GPA_ENABLED

	u32 dwOffset, dwCount;
	// Get a pointer to the particles in gp memory
	PAPI::Particle* particles;
	u32 p_cnt;
	ParticleManager()->GetParticles(m_HandleEffect, particles, p_cnt);

	if (p_cnt > 0)
	{
		if (m_Def && m_Def->m_Flags.is(CPEDef::dfSprite))
		{
			FVF::LIT* pv_start = (FVF::LIT*)dxRenderDeviceRender::Instance().Vertex.Lock(p_cnt * 4 * 4, geom->vb_stride, dwOffset);
			bool NeedExit = ParticleRenderStream(pv_start, p_cnt, particles, this);

			dwCount = p_cnt << 2;

			// an effect with its own obj_tint value multiplies its vertex colours by it
			Fvector4 tint;
			IRenderable* O = ShaderBus::tint_lane ? cmd_list.bus_object.object() : nullptr;
			if (O && ShaderBus::object_tint(O->renderable.bus_values, tint))
				for (u32 i = 0; i < p_cnt; ++i)
				{
					PAPI::Particle& m = particles[i];
					const u32 clr = color_rgba_f(m.colorR * tint.x, m.colorG * tint.y, m.colorB * tint.z, m.colorA * tint.w);
					for (u32 k = 0; k < 4; ++k)
						pv_start[i * 4 + k].color = clr;
				}

			dxRenderDeviceRender::Instance().Vertex.Unlock(dwCount, geom->vb_stride);

			if (NeedExit)
				return;

			if (dwCount)
			{
#ifndef _EDITOR
				CHudInitializer initalizer(cmd_list, false);
				if (GetHudMode())
				{
					initalizer.SetHudMode();
					RImplementation.rmNear(cmd_list);
					ApplyTexgen(cmd_list, initalizer.GetFullTransform());
				}
#endif

				cmd_list.set_xform_world(Fidentity);
				cmd_list.set_Geometry(geom);

				cmd_list.set_CullMode(m_Def->m_Flags.is(CPEDef::dfCulling)
					                    ? (m_Def->m_Flags.is(CPEDef::dfCullCCW) ? CULL_CCW : CULL_CW)
					                    : CULL_NONE);
				cmd_list.Render(D3DPT_TRIANGLELIST, dwOffset, 0, dwCount, 0, dwCount / 2);
				cmd_list.set_CullMode(CULL_CCW);
#ifndef _EDITOR
				if (GetHudMode())
				{
					RImplementation.rmNormal(cmd_list);
					initalizer.SetDefaultMode();
					ApplyTexgen(cmd_list, initalizer.GetFullTransform());
				}
#endif
			}
		}
	}
}


#else

//----------------------------------------------------
IC void FillSprite	(FVF::LIT*& pv, const Fvector& T, const Fvector& R, const Fvector& pos, const Fvector2& lt, const Fvector2& rb, float r1, float r2, u32 clr, float angle)
{
	float sa	= _sin(angle);  
	float ca	= _cos(angle);  
	Fvector Vr, Vt;
	Vr.x 		= T.x*r1*sa+R.x*r1*ca;
	Vr.y 		= T.y*r1*sa+R.y*r1*ca;
	Vr.z 		= T.z*r1*sa+R.z*r1*ca;
	Vt.x 		= T.x*r2*ca-R.x*r2*sa;
	Vt.y 		= T.y*r2*ca-R.y*r2*sa;
	Vt.z 		= T.z*r2*ca-R.z*r2*sa;

	Fvector 	a,b,c,d;
	a.sub		(Vt,Vr);
	b.add		(Vt,Vr);
	c.invert	(a);
	d.invert	(b);
	pv->set		(d.x+pos.x,d.y+pos.y,d.z+pos.z, clr, lt.x,rb.y);	pv++;
	pv->set		(a.x+pos.x,a.y+pos.y,a.z+pos.z, clr, lt.x,lt.y);	pv++;
	pv->set		(c.x+pos.x,c.y+pos.y,c.z+pos.z, clr, rb.x,rb.y);	pv++;
	pv->set		(b.x+pos.x,b.y+pos.y,b.z+pos.z,	clr, rb.x,lt.y);	pv++;
}

IC void FillSprite	(FVF::LIT*& pv, const Fvector& pos, const Fvector& dir, const Fvector2& lt, const Fvector2& rb, float r1, float r2, u32 clr, float angle)
{
	float sa	= _sin(angle);  
	float ca	= _cos(angle);  
	const Fvector& T 	= dir;
	Fvector R; 	R.crossproduct(T,RDEVICE.vCameraDirection).normalize_safe();
	Fvector Vr, Vt;
	Vr.x 		= T.x*r1*sa+R.x*r1*ca;
	Vr.y 		= T.y*r1*sa+R.y*r1*ca;
	Vr.z 		= T.z*r1*sa+R.z*r1*ca;
	Vt.x 		= T.x*r2*ca-R.x*r2*sa;
	Vt.y 		= T.y*r2*ca-R.y*r2*sa;
	Vt.z 		= T.z*r2*ca-R.z*r2*sa;

	Fvector 	a,b,c,d;
	a.sub		(Vt,Vr);
	b.add		(Vt,Vr);
	c.invert	(a);
	d.invert	(b);
	pv->set		(d.x+pos.x,d.y+pos.y,d.z+pos.z, clr, lt.x,rb.y);	pv++;
	pv->set		(a.x+pos.x,a.y+pos.y,a.z+pos.z, clr, lt.x,lt.y);	pv++;
	pv->set		(c.x+pos.x,c.y+pos.y,c.z+pos.z, clr, rb.x,rb.y);	pv++;
	pv->set		(b.x+pos.x,b.y+pos.y,b.z+pos.z,	clr, rb.x,lt.y);	pv++;
}

void CParticleEffect::Render(CBackend& cmd_list, float, u32)
{
	u32			dwOffset,dwCount;
	// Get a pointer to the particles in gp memory
    PAPI::Particle* particles;
    u32 			p_cnt;
    ParticleManager()->GetParticles(m_HandleEffect,particles,p_cnt);

	if(p_cnt>0){
		if (m_Def&&m_Def->m_Flags.is(CPEDef::dfSprite)){
			FVF::LIT* pv_start	= (FVF::LIT*)dxRenderDeviceRender::Instance().Vertex.Lock(p_cnt*4*4,geom->vb_stride,dwOffset);
			FVF::LIT* pv		= pv_start;

			for(u32 i = 0; i < p_cnt; i++){
				PAPI::Particle &m = particles[i];

				Fvector2 lt,rb;
				lt.set			(0.f,0.f);
				rb.set			(1.f,1.f);
				if (m_Def->m_Flags.is(CPEDef::dfFramed)) m_Def->m_Frame.CalculateTC(iFloor(float(m.frame)/255.f),lt,rb);
				float r_x		= m.size.x*0.5f;
				float r_y		= m.size.y*0.5f;
				if (m_Def->m_Flags.is(CPEDef::dfVelocityScale)){
					float speed	= m.vel.magnitude();
					r_x			+= speed*m_Def->m_VelocityScale.x;
					r_y			+= speed*m_Def->m_VelocityScale.y;
				}
				if (m_Def->m_Flags.is(CPEDef::dfAlignToPath)){
					float speed	= m.vel.magnitude();
                    if ((speed<EPS_S)&&m_Def->m_Flags.is(CPEDef::dfWorldAlign)){
                    	Fmatrix	M;  	
                        M.setXYZ			(m_Def->m_APDefaultRotation);
                        if (m_RT_Flags.is(flRT_XFORM)){
                            Fvector p;
                            m_XFORM.transform_tiny(p,m.pos);
	                        M.mulA_43		(m_XFORM);
                            FillSprite		(pv,M.k,M.i,p,lt,rb,r_x,r_y,m.color,m.rot.x);
                        }else{
                            FillSprite		(pv,M.k,M.i,m.pos,lt,rb,r_x,r_y,m.color,m.rot.x);
                        }
                    }else if ((speed>=EPS_S)&&m_Def->m_Flags.is(CPEDef::dfFaceAlign)){
                    	Fmatrix	M;  		M.identity();
                        M.k.div				(m.vel,speed);            
                        M.j.set 			(0,1,0);	if (_abs(M.j.dotproduct(M.k))>.99f)  M.j.set(0,0,1);
                        M.i.crossproduct	(M.j,M.k);	M.i.normalize	();
                        M.j.crossproduct   	(M.k,M.i);	M.j.normalize  ();
                        if (m_RT_Flags.is(flRT_XFORM)){
                            Fvector p;
                            m_XFORM.transform_tiny(p,m.pos);
	                        M.mulA_43		(m_XFORM);
                            FillSprite		(pv,M.j,M.i,p,lt,rb,r_x,r_y,m.color,m.rot.x);
                        }else{
                            FillSprite		(pv,M.j,M.i,m.pos,lt,rb,r_x,r_y,m.color,m.rot.x);
                        }
                    }else{
						Fvector 			dir;
                        if (speed>=EPS_S)	dir.div	(m.vel,speed);
                        else				dir.setHP(-m_Def->m_APDefaultRotation.y,-m_Def->m_APDefaultRotation.x);
                        if (m_RT_Flags.is(flRT_XFORM)){
                            Fvector p,d;
                            m_XFORM.transform_tiny	(p,m.pos);
                            m_XFORM.transform_dir	(d,dir);
                            FillSprite	(pv,p,d,lt,rb,r_x,r_y,m.color,m.rot.x);
                        }else{
                            FillSprite	(pv,m.pos,dir,lt,rb,r_x,r_y,m.color,m.rot.x);
                        }
                    }
				}else{
					if (m_RT_Flags.is(flRT_XFORM)){
						Fvector p;
						m_XFORM.transform_tiny	(p,m.pos);
						FillSprite	(pv,RDEVICE.vCameraTop,RDEVICE.vCameraRight,p,lt,rb,r_x,r_y,m.color,m.rot.x);
					}else{
						FillSprite	(pv,RDEVICE.vCameraTop,RDEVICE.vCameraRight,m.pos,lt,rb,r_x,r_y,m.color,m.rot.x);
					}
				}
			}
			dwCount 			= u32(pv-pv_start);
			dxRenderDeviceRender::Instance().Vertex.Unlock(dwCount,geom->vb_stride);
			if (dwCount)    
			{
#ifndef _EDITOR
				CHudInitializer initalizer(cmd_list, false);
				if (GetHudMode())
				{
					initalizer.SetHudMode();
					RImplementation.rmNear(cmd_list);
					ApplyTexgen(cmd_list, initalizer.GetFullTransform());
				}
#endif

				cmd_list.set_xform_world	(Fidentity);
				cmd_list.set_Geometry		(geom);

                cmd_list.set_CullMode		(m_Def->m_Flags.is(CPEDef::dfCulling)?(m_Def->m_Flags.is(CPEDef::dfCullCCW)?CULL_CCW:CULL_CW):CULL_NONE);
				cmd_list.Render	   		(D3DPT_TRIANGLELIST,dwOffset,0,dwCount,0,dwCount/2);
                cmd_list.set_CullMode		(CULL_CCW	);
#ifndef _EDITOR
				if(GetHudMode())
				{
					RImplementation.rmNormal(cmd_list);
					initalizer.SetDefaultMode();
					ApplyTexgen(cmd_list, initalizer.GetFullTransform());
				}
#endif
			}
		}
	}
}

#endif  // _EDITOR
