#include "stdafx.h"
#pragma hdrstop

#include "ModelPool.h"
#include "../../xrCore/model_decode.h"
#ifdef USE_DX11
#include "../xrRenderPC_R4/r4_gpu_memory.h"
#endif

// The spawn prefetch thread creates and releases models while the main thread does the same. These two
// flags describe the call in progress, so each thread needs its own; and the pool, the registry and the
// delete queue are guarded by PoolLock (they were shared without one, which corrupted them now and then
// and crashed the game when the pool was emptied at quit).
static thread_local BOOL t_force_discard = FALSE;
static thread_local BOOL t_allow_children_duplicate = TRUE;

#ifndef _EDITOR
#include "../../xrEngine/IGame_Persistent.h"
#include "../../xrEngine/fmesh.h"
#include "fhierrarhyvisual.h"
#include "SkeletonAnimated.h"
#include "fvisual.h"
#include "fprogressive.h"
#include "fskinned.h"
#include "flod.h"
#include "ftreevisual.h"
#include "ParticleGroup.h"
#include "ParticleEffect.h"
#else
    #include "fmesh.h"
    #include "fvisual.h"
    #include "fprogressive.h"
    #include "ParticleEffect.h"
    #include "ParticleGroup.h"
	#include "fskinned.h"
    #include "fhierrarhyvisual.h"
    #include "SkeletonAnimated.h"
	#include "IGame_Persistent.h"
#endif

dxRender_Visual* CModelPool::Instance_Create(u32 type)
{
	dxRender_Visual* V = NULL;

	// Check types
	switch (type)
	{
	case MT_NORMAL: // our base visual
		V = xr_new<Fvisual>();
		break;
	case MT_HIERRARHY:
		V = xr_new<FHierrarhyVisual>();
		break;
	case MT_PROGRESSIVE: // dynamic-resolution visual
		V = xr_new<FProgressive>();
		break;
	case MT_SKELETON_ANIM:
		V = xr_new<CKinematicsAnimated>();
		break;
	case MT_SKELETON_RIGID:
		V = xr_new<CKinematics>();
		break;
	case MT_SKELETON_GEOMDEF_PM:
		V = xr_new<CSkeletonX_PM>();
		break;
	case MT_SKELETON_GEOMDEF_ST:
		V = xr_new<CSkeletonX_ST>();
		break;
	case MT_PARTICLE_EFFECT:
		V = xr_new<PS::CParticleEffect>();
		break;
	case MT_PARTICLE_GROUP:
		V = xr_new<PS::CParticleGroup>();
		break;
#ifndef _EDITOR
	case MT_LOD:
		V = xr_new<FLOD>();
		break;
	case MT_TREE_ST:
		V = xr_new<FTreeVisual_ST>();
		break;
	case MT_TREE_PM:
		V = xr_new<FTreeVisual_PM>();
		break;
#endif
	default:
		FATAL("Unknown visual type");
		break;
	}
	R_ASSERT(V);
	V->Type = type;
	return V;
}

dxRender_Visual* CModelPool::Instance_Duplicate(dxRender_Visual* V, bool add_ref)
{
	R_ASSERT(V);
	dxRender_Visual* N = Instance_Create(V->Type);
	N->Copy(V);
	N->Spawn();
	if (!add_ref)
		return N;
	{
<<<<<<< HEAD
		// inc ref counter: refs++ is not atomic, so take the lock exclusively
=======
		// inc ref counter
>>>>>>> origin/dev-preformat
		xrSRWLockGuard g(ModelsLock);
		auto it = std::lower_bound(Models.begin(), Models.end(), V, std::less<>{});
		if (it != Models.end() && it->model == V)
		{
			it->refs++;
		}
		return N;
	}
}

dxRender_Visual* CModelPool::Instance_Load(const char* N, BOOL allow_register, bool assert)
{
	dxRender_Visual* V;
	string_path fn;
	string_path name;

	// Add default ext if no ext at all
	if (0 == strext(N)) strconcat(sizeof(name), name, N, ".ogf");
	else xr_strcpy(name, sizeof(name), N);

	// Load data from MESHES or LEVEL
	if (!FS.exist(N))
	{
		if (!FS.exist(fn, "$level$", name))
			if (!FS.exist(fn, "$game_meshes$", name))
			{
#ifdef _EDITOR
				Msg("!Can't find model file '%s'.",name);
                return 0;
#else
				if (assert)	
					Debug.fatal(DEBUG_INFO, "Can't find model file '%s'.", name);
				else
					return nullptr;
#endif
			}
	}
	else
	{
		xr_strcpy(fn, N);
	}

	// Actual loading
#ifdef DEBUG
	if (bLogging)		Msg		("- Uncached model loading: %s",fn);
#endif // DEBUG

	IReader* data = FS.r_open(fn);
	ogf_header H;
	data->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
	V = Instance_Create(H.type);
	{
#ifdef USE_DX11
		gpu_memory::scope gpu_scope(gpu_memory::buf_model, N);
#endif
		V->Load(N, data, 0);
	}
	FS.r_close(data);
	g_pGamePersistent->RegisterModel(V);

	// Registration
	if (allow_register) 
		V = Instance_Register(N, V);

	return V;
}

dxRender_Visual* CModelPool::Instance_Load(LPCSTR name, IReader* data, BOOL allow_register)
{
	dxRender_Visual* V;

	ogf_header H;
	data->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
	V = Instance_Create(H.type);
	{
#ifdef USE_DX11
		gpu_memory::scope gpu_scope(gpu_memory::buf_model, name);
#endif
		V->Load(name, data, 0);
	}

	// Registration
	if (allow_register) 
		V = Instance_Register(name, V);
	return V;
}

dxRender_Visual* CModelPool::Instance_Register(LPCSTR N, dxRender_Visual* V)
{
	// Registration
	shared_str S(N);
	dxRender_Visual* existing = nullptr;
	{
		xrSRWLockGuard g(ModelsLock);

		// Double-check for duplicate model
		for (auto& M : Models)
		{
			if (M.name == S)
			{
				// Increment the reference count
				M.refs++;
				existing = M.model;
				break;
			}
		}

		if (!existing)
		{
			// The new base holds the caller's reference
			ModelDef M;
			M.name = S;
			M.model = V;
			M.refs = 1;

			auto it = std::lower_bound(Models.begin(), Models.end(), V, std::less<>{});
			Models.insert(it, std::move(M));

			return V;
		}
	}

	// Destroy the redundant one we just loaded after unlocking since its child deletes take PoolLock
	V->Release();
	xr_delete(V);

	// Return the existing model
	return existing;
}


// Sets the flag for the duration of one base model load. A plain "= false ... = true" pair leaves it stuck
// on false when the load bails out early (a model that is not in the gamedata), and then every later
// CreateChild on that thread hands out the shared child instead of a copy of its own.
struct allow_children_scope_t
{
	BOOL prev;
	explicit allow_children_scope_t(BOOL v) : prev(t_allow_children_duplicate) { t_allow_children_duplicate = v; }
	~allow_children_scope_t() { t_allow_children_duplicate = prev; }
};

static CModelPool* s_pool_for_decoder = nullptr;
static void decode_thunk(LPCSTR name)
{
	if (s_pool_for_decoder)
		s_pool_for_decoder->Prefetch_One(name, false);
}

void CModelPool::Destroy()
{
	// Decode workers first: they decode into the pool this is about to throw away
	model_decode::stop();

	// Pool
	{
		xrCriticalSectionGuard pool_guard(&PoolLock);
		Pool.clear();
	}

	// Registry
	{
		xrCriticalSectionGuard pool_guard(&PoolLock);
		while (!Registry.empty())
		{
			REGISTRY_IT it = Registry.begin();
			dxRender_Visual* V = (dxRender_Visual*)it->first;
			if (!V)
			{
				Registry.erase(it);
				continue;
			}
#ifdef _DEBUG
			Msg				("ModelPool: Destroy object: '%s'",*V->dbg_name);
#endif
			DeleteInternal(V,TRUE);
		}
	}

	// Base/Reference
	{
		xrSRWLockGuard g(ModelsLock);
		for (auto& M : Models)
		{
			M.model->Release();
			xr_delete(M.model);
		}
		Models.clear();
	}

	// Motion sets are kept for the whole session on purpose: a level change dropped them, and the
	// next level re-parsed every OMF it needed (~800 ms, all of it in the first animated model).
	// The blocks are owned by the shared memory container and are reference counted, so what stays
	// resident is only what no model holds any more - tens of MB, not a leak per level.
}

CModelPool::CModelPool()
{
	s_pool_for_decoder = this;
	model_decode::set_decoder(&decode_thunk);
	bLogging = TRUE;
	g_pMotionsContainer = xr_new<motions_container>();
}

CModelPool::~CModelPool()
{
	Destroy();
	if (s_pool_for_decoder == this)
		s_pool_for_decoder = nullptr;
	// Destroy() keeps the decoded motion sets on purpose (a level change must not re-parse them),
	// so drop them here - at exit there is no next load to reuse them for.
	if (g_pMotionsContainer) g_pMotionsContainer->clean(true);
	xr_delete(g_pMotionsContainer);
}

dxRender_Visual* CModelPool::Instance_Find(LPCSTR N, bool add_ref)
{
	shared_str S(N);
	dxRender_Visual* Model = 0;
	xrSRWLockGuard g(ModelsLock, !add_ref);

	for (auto& M : Models)
	{
		if (S == M.name)
		{
			Model = M.model;
			if (add_ref)
				M.refs++;
			break;
		}
	}
	return Model;
}

dxRender_Visual* CModelPool::Create(const char* name, IReader* data, bool assert)
{
	PROF_EVENT("CModelPool::Create", PROF_CAT(Streaming));
#ifdef _EDITOR
	if (!name||!name[0])	return 0;
#endif
	// A level change queues its spawn models for parallel decoding (model_decode.h): if this one is queued, decode
	// it here or wait for the worker that has it. Must stay above every lock in this function.
	model_decode::resolve_main(name);
	string_path low_name;
	VERIFY(xr_strlen(name)<sizeof(low_name));
	xr_strcpy(low_name, name);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;
	
	// 0. Search POOL
	dxRender_Visual* pooled = nullptr;
	{
		xrCriticalSectionGuard pool_guard(&PoolLock);
		POOL_IT it = Pool.find(low_name);
		if (it != Pool.end())
		{
			pooled = it->second;
			Pool.erase(it);
		}
	}
	if (pooled)
	{
		// 1. Instance found
		pooled->Spawn();
		return pooled;
	}
	else
	{
		// 1. Search for already loaded model (reference, base model)
		// The find and the load both take the base reference so no discard frees it before the copy
		dxRender_Visual* Base = Instance_Find(low_name, true);

		if (0 == Base)
		{
			// 2. If not found
			allow_children_scope_t allow(FALSE);
			if (data) Base = Instance_Load(low_name, data, TRUE);
			else Base = Instance_Load(low_name, TRUE, assert);
			t_allow_children_duplicate = TRUE;
			if (!Base)
			{
				// If not found and assert is false, return nullptr
				return nullptr;
			}
#ifdef _EDITOR
			if (!Base) return 0;
#endif
		}
		// 3. If found - return (cloned) reference
		dxRender_Visual* Model = Instance_Duplicate(Base, false);
		{
			xrCriticalSectionGuard pool_guard(&PoolLock);
			Registry.insert(mk_pair(Model, low_name));
		}
		return Model;
	}
}

dxRender_Visual* CModelPool::CreateChild(LPCSTR name, IReader* data)
{
	string256 low_name;
	VERIFY(xr_strlen(name)<256);
	xr_strcpy(low_name, name);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;

	// 1. Search for already loaded model
	// A duplicating find takes the base reference before the copy
	dxRender_Visual* Base = Instance_Find(low_name, t_allow_children_duplicate != FALSE);
	//.	if (0==Base) Base	 	= Instance_Load(name,data,FALSE);
	if (0 == Base)
	{
		if (data) Base = Instance_Load(low_name, data,FALSE);
		else Base = Instance_Load(low_name,FALSE);
	}

	dxRender_Visual* Model = t_allow_children_duplicate ? Instance_Duplicate(Base, false) : Base;
	return Model;
}

extern  xr_atomic_bool ENGINE_API g_bRendering; 

void CModelPool::DeleteInternal(dxRender_Visual* & V, BOOL bDiscard)
{
	VERIFY(!g_bRendering);
	if (!V) return;
	V->Depart();
	if (bDiscard || t_force_discard)
	{
		Discard(V, TRUE);
	}
	else
	{
		//
		xrCriticalSectionGuard pool_guard(&PoolLock);
		REGISTRY_IT it = Registry.find(V);
		if (it != Registry.end())
		{
			// Registry entry found - move it to pool and reset changed shader/texture if necessary
			xr_vector<IRenderVisual*>* children = V->get_children();
			V->SetHudShaders(V->hud_def);
			if (children)
				for (auto* child : *children)
                {
					child->ResetShaderTexture();
                }
			else
            {
				V->ResetShaderTexture();
            }

			Pool.insert(mk_pair(it->second, V));
		}
		else
		{
			// Registry entry not-found - just special type of visual / particles / etc.
			xr_delete(V);
		}
	}
	V = NULL;
}

void CModelPool::DeleteDeffered(dxRender_Visual* &V)
{
	if (nullptr==V)
		return;

	xrCriticalSectionGuard guard(&deffered_del_lock);

    if (std::find(ModelsToDeleteDeffer.begin(), ModelsToDeleteDeffer.end(), V) == ModelsToDeleteDeffer.end())
	    ModelsToDeleteDeffer.push_back(V);
	V = nullptr;
}

void CModelPool::Delete(dxRender_Visual* &V, BOOL bDiscard)
{
	if (nullptr==V)
		return;
	if (g_bRendering)
	{
		VERIFY(!bDiscard);
		xrCriticalSectionGuard pool_guard(&PoolLock);
		ModelsToDelete.push_back(V);
	}
	else
	{
		DeleteInternal(V,bDiscard);
	}
	V =	nullptr;
}

void CModelPool::DeleteQueue()
{
	xr_vector<dxRender_Visual*> queued;
	{
		xrCriticalSectionGuard pool_guard(&PoolLock);
		queued.swap(ModelsToDelete);
	}
	for (u32 it = 0; it < queued.size(); it++)
		DeleteInternal(queued[it]);
}

void CModelPool::DeleteQueuedDeffer()
{
	xrCriticalSectionGuard guard(&deffered_del_lock);

    for (dxRender_Visual* Vis : ModelsToDeleteDeffer)
    {
        if (Vis)
            DeleteInternal(Vis);
    }	

	ModelsToDeleteDeffer.clear();
}

void CModelPool::Discard(dxRender_Visual* & V, BOOL b_complete)
{
	//
	xrCriticalSectionGuard pool_guard(&PoolLock);
	REGISTRY_IT it = Registry.find(V);
	if (it != Registry.end())
	{
		// Base
		const shared_str& name = it->second;
		xrSRWLockGuard g(ModelsLock);

		for (u32 i = 0; i < Models.size(); i++)
		{
			auto I = Models.begin() + i;
			if (I->name == name)
			{
				if (b_complete || strchr(*name, '#'))
				{
					VERIFY(I->refs>0);
					I->refs--;
					if (0 == I->refs)
					{
						t_force_discard = TRUE;
						I->model->Release();
						xr_delete(I->model);
						Models.erase(I);
						t_force_discard = FALSE;
					}
					break;
				}
				else
				{
					if (I->refs > 0)
						I->refs--;
					break;
				}
			}
		}
		// Registry
		xr_delete(V);
		Registry.erase(it);
	}
	else
	{
		// Registry entry not-found - just special type of visual / particles / etc.
		xr_delete(V);
	}
	V = NULL;
}

void CModelPool::Prefetch()
{
	Logging(FALSE);
	// prefetch visuals
	string256 section;
	strconcat(sizeof(section), section, "prefetch_visuals_", g_pGamePersistent->m_game_params.m_game_type);
	CInifile::Sect& sect = pSettings->r_section(section);
	// The same independent decodes the load's pre-pass hands to model_decode: the level load waits for this list
	// right after (IGame_Level::Load), so doing it one model at a time on one thread is 156 ms of a 3 s load
	if (model_decode::threads > 0 && sect.Data.size() > 4)
	{
		for (CInifile::SectCIt I = sect.Data.begin(); I != sect.Data.end(); I++)
			model_decode::queue((*I).first.c_str(), model_decode::prio_backlog);
		model_decode::wait_idle();
	}
	else
	{
		for (CInifile::SectCIt I = sect.Data.begin(); I != sect.Data.end(); I++)
		{
			const CInifile::Item& item = *I;
			dxRender_Visual* V = Create(item.first.c_str());
			Delete(V,FALSE);
		}
	}
	Logging(TRUE);
}

void CModelPool::Prefetch_One(LPCSTR N, bool assert)
{
	// Decode the base model only. Going through Create() would make a duplicate, park it in the Pool and
	// hand it out to a later spawn - and Delete() on a worker thread touches Registry, Departs the visual
	// and resets its shaders/textures while the main thread is walking the same structures. The spawn
	// duplicates the base exactly as it would have without any prefetch, so nothing is lost by skipping
	// the pool here.
	string_path low_name;
	if (!N || !*N) return;
	VERIFY(xr_strlen(N) < sizeof(low_name));
	xr_strcpy(low_name, N);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;

	if (Instance_Find(low_name)) return;

	allow_children_scope_t allow(FALSE);
	dxRender_Visual* V = Instance_Load(low_name, TRUE, assert);
	if (!V && assert)
		Msg("! [model decode] no model for %s", low_name);
}

bool CModelPool::Exists(LPCSTR N, bool no_prefetch)
{
	string_path low_name;
	VERIFY(xr_strlen(N) < sizeof(low_name));
	xr_strcpy(low_name, N);
	strlwr(low_name);
	if (strext(low_name)) *strext(low_name) = 0;

	// Search pool and return early if exists
	{
		xrCriticalSectionGuard pool_guard(&PoolLock);
		POOL_IT it = Pool.find(low_name);
		if (it != Pool.end())
			return true;
	}

	// Search for already loaded model (reference, base model) and return early if exists
	dxRender_Visual* Base = Instance_Find(low_name);
	if (Base)
		return true;

	// Prefetch model
    if (no_prefetch) return false;
	dxRender_Visual* V = Create(N, 0, false);
	if (V) 
	{
		Delete(V, FALSE);
		return true;
	}

	return false;
}

dxRender_Visual* CModelPool::CreatePE(PS::CPEDef* source)
{
	PS::CParticleEffect* V = (PS::CParticleEffect*)Instance_Create(MT_PARTICLE_EFFECT);
	V->Compile(source);
	return V;
}

dxRender_Visual* CModelPool::CreatePG(PS::CPGDef* source)
{
	PS::CParticleGroup* V = (PS::CParticleGroup*)Instance_Create(MT_PARTICLE_GROUP);
	V->Compile(source);
	return V;
}

void CModelPool::ClearPool(BOOL b_complete)
{
	// The decode workers write into what is about to be discarded
	model_decode::stop();
	xrCriticalSectionGuard pool_guard(&PoolLock);
	POOL_IT _I = Pool.begin();
	POOL_IT _E = Pool.end();
	for (; _I != _E; _I++)
	{
		Discard(_I->second, b_complete);
	}
	Pool.clear();
}

void CModelPool::dump()
{
	Log("--- model pool --- begin:");
	u32 sz = 0;
	u32 k = 0;
	xrSRWLockGuard g(ModelsLock, true);
	for (xr_vector<ModelDef>::iterator I = Models.begin(); I != Models.end(); I++)
	{
		CKinematics* K = PCKinematics(I->model);
		if (K)
		{
			u32 cur = K->mem_usage(false);
			sz += cur;
			Msg("#%3d: [%3d/%5d Kb] - %s", k++, I->refs, cur / 1024, I->name.c_str());
		}
	}
	Msg("--- models: %d, mem usage: %d Kb ", k, sz / 1024);
	sz = 0;
	k = 0;
	int free_cnt = 0;
	for (REGISTRY_IT it = Registry.begin(); it != Registry.end(); it++)
	{
		CKinematics* K = PCKinematics((dxRender_Visual*)it->first);
		VERIFY(K);
		if (K)
		{
			u32 cur = K->mem_usage(true);
			sz += cur;
			bool b_free = (Pool.find(it->second) != Pool.end());
			if (b_free) ++free_cnt;
			Msg("#%3d: [%s] [%5d Kb] - %s", k++, (b_free) ? "free" : "used", cur / 1024, it->second.c_str());
		}
	}
	Msg("--- instances: %d, free %d, mem usage: %d Kb ", k, free_cnt, sz / 1024);
	Log("--- model pool --- end.");
}

void CModelPool::memory_stats(u32& vb_mem_video, u32& vb_mem_system, u32& ib_mem_video, u32& ib_mem_system)
{
	vb_mem_video = 0;
	vb_mem_system = 0;
	ib_mem_video = 0;
	ib_mem_system = 0;

	xr_vector<ModelDef>::iterator it = Models.begin();
	xr_vector<ModelDef>::const_iterator en = Models.end();
	xrSRWLockGuard g(ModelsLock, true);

	for (; it != en; ++it)
	{
		dxRender_Visual* ptr = it->model;
		Fvisual* vis_ptr = fast_dynamic_cast<Fvisual*>(ptr);

		if (vis_ptr == NULL)
			continue;
#if !defined(USE_DX10) && !defined(USE_DX11)
		D3DINDEXBUFFER_DESC IB_desc;
		D3DVERTEXBUFFER_DESC VB_desc;

		vis_ptr->m_fast->p_rm_Indices->GetDesc(&IB_desc);

		if (IB_desc.Pool == D3DPOOL_DEFAULT ||
			IB_desc.Pool == D3DPOOL_MANAGED)
			ib_mem_video += IB_desc.Size;

		if (IB_desc.Pool == D3DPOOL_MANAGED ||
			IB_desc.Pool == D3DPOOL_SCRATCH)
			ib_mem_system += IB_desc.Size;

		vis_ptr->m_fast->p_rm_Vertices->GetDesc(&VB_desc);

		if (VB_desc.Pool == D3DPOOL_DEFAULT ||
			VB_desc.Pool == D3DPOOL_MANAGED)
			vb_mem_video += IB_desc.Size;

		if (VB_desc.Pool == D3DPOOL_MANAGED ||
			VB_desc.Pool == D3DPOOL_SCRATCH)
			vb_mem_system += IB_desc.Size;

#else
		D3D_BUFFER_DESC IB_desc;
		D3D_BUFFER_DESC VB_desc;

		vis_ptr->m_fast->p_rm_Indices->GetDesc(&IB_desc);

		ib_mem_video += IB_desc.ByteWidth;
		ib_mem_system += IB_desc.ByteWidth;

		vis_ptr->m_fast->p_rm_Vertices->GetDesc(&VB_desc);

		vb_mem_video += IB_desc.ByteWidth;
		vb_mem_system += IB_desc.ByteWidth;

#endif
	}
}

#ifdef _EDITOR
IC bool	_IsBoxVisible(dxRender_Visual* visual, const Fmatrix& transform)
{
    Fbox 		bb; 
    bb.xform	(visual->vis.box,transform);
    return 		::Render->occ_visible(bb);
}
IC bool	_IsValidShader(dxRender_Visual* visual, u32 priority, bool strictB2F)
{
	if (visual->shader)
        return (priority==visual->shader->E[0]->flags.iPriority)&&(strictB2F==visual->shader->E[0]->flags.bStrictB2F);
    return false;
}

void 	CModelPool::Render(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, int priority, bool strictB2F, float m_fLOD)
{
    // render visual
    xr_vector<dxRender_Visual*>::iterator I,E;
    switch (m_pVisual->Type){
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:{
        if (_IsBoxVisible(m_pVisual,mTransform)){
            CKinematics* pV		= fast_dynamic_cast<CKinematics*>(m_pVisual); VERIFY(pV);
            if (fis_zero(m_fLOD,EPS)&&pV->m_lod){
		        if (_IsValidShader(pV->m_lod,priority,strictB2F)){
	                RCache.set_Shader		(pV->m_lod->shader?pV->m_lod->shader:EDevice.m_WireShader);
    	            RCache.set_xform_world	(mTransform);
					pV->m_lod->Render		(RCache, 1.f, CRender::PHASE_NORMAL);
                }
            }else{
                I = pV->children.begin		();
                E = pV->children.end		();
                for (; I!=E; I++){
                    if (_IsValidShader(*I,priority,strictB2F)){
                        RCache.set_Shader		((*I)->shader?(*I)->shader:EDevice.m_WireShader);
                        RCache.set_xform_world	(mTransform);
                        (*I)->Render		 	(RCache, m_fLOD, CRender::PHASE_NORMAL);
                    }
                }
            }
        }
    }break;
    case MT_HIERRARHY:{
        if (_IsBoxVisible(m_pVisual,mTransform)){
            FHierrarhyVisual* pV		= fast_dynamic_cast<FHierrarhyVisual*>(m_pVisual); VERIFY(pV);
            I = pV->children.begin		();
            E = pV->children.end		();
            for (; I!=E; I++){
		        if (_IsValidShader(*I,priority,strictB2F)){
	                RCache.set_Shader		((*I)->shader?(*I)->shader:EDevice.m_WireShader);
    	            RCache.set_xform_world	(mTransform);
					(*I)->Render		 	(RCache, m_fLOD, CRender::PHASE_NORMAL);
                }
            }
        }
    }break;
    case MT_PARTICLE_GROUP:{
        PS::CParticleGroup* pG			= fast_dynamic_cast<PS::CParticleGroup*>(m_pVisual); VERIFY(pG);
//		if (_IsBoxVisible(m_pVisual,mTransform))
        {
            RCache.set_xform_world	  		(mTransform);
            for (PS::CParticleGroup::SItemVecIt i_it=pG->items.begin(); i_it!=pG->items.end(); i_it++){
                xr_vector<dxRender_Visual*>	visuals;
                i_it->GetVisuals			(visuals);
                for (xr_vector<dxRender_Visual*>::iterator it=visuals.begin(); it!=visuals.end(); it++)
                    Render					(*it,Fidentity,priority,strictB2F,m_fLOD);
            }
        }
    }break;
    case MT_PARTICLE_EFFECT:{
//		if (_IsBoxVisible(m_pVisual,mTransform))
        {
            if (_IsValidShader(m_pVisual,priority,strictB2F)){
                RCache.set_Shader			(m_pVisual->shader?m_pVisual->shader:EDevice.m_WireShader);
                RCache.set_xform_world		(mTransform);
                m_pVisual->Render		 	(RCache, m_fLOD, CRender::PHASE_NORMAL);
            }
        }
    }break;
    default:
        if (_IsBoxVisible(m_pVisual,mTransform)){
            if (_IsValidShader(m_pVisual,priority,strictB2F)){
                RCache.set_Shader			(m_pVisual->shader?m_pVisual->shader:EDevice.m_WireShader);
                RCache.set_xform_world		(mTransform);
                m_pVisual->Render		 	(RCache, m_fLOD, CRender::PHASE_NORMAL);
            }
        }
        break;
    }
}

void 	CModelPool::RenderSingle(dxRender_Visual* m_pVisual, const Fmatrix& mTransform, float m_fLOD)
{
	for (int p=0; p<4; p++){
    	Render(m_pVisual,mTransform,p,false,m_fLOD);
    	Render(m_pVisual,mTransform,p,true,m_fLOD);
    }
}
void CModelPool::OnDeviceDestroy()
{
	Destroy();
}
#endif
