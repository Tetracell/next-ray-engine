#include "stdafx.h"
#pragma hdrstop

#include "../../xrEngine/igame_persistent.h"
#include "../../xrEngine/igame_level.h"
#include "../../xrEngine/environment.h"
#include "../../xrEngine/fmesh.h"

#include "../../build_config_defines.h"

#include "ftreevisual.h"
#include "DetailManager.h"

shared_str m_xform;
shared_str m_xform_v;
shared_str c_consts;
shared_str c_wave;
shared_str c_wind;
shared_str c_c_bias;
shared_str c_c_scale;
shared_str c_c_sun;

shared_str c_prev_wave;
shared_str c_prev_wind;

shared_str c_c_PrevBendersPos;
shared_str c_c_BendersPos;
shared_str c_c_BendersSetup;
shared_str c_nextray_benders;
int ps_r4_tree_bender_cull = 1; // benders out of a tree's reach moved behind the ones in reach (identical result)

FTreeVisual::FTreeVisual(void)
{
}

FTreeVisual::~FTreeVisual(void)
{
}

void FTreeVisual::Release()
{
	dxRender_Visual::Release();
}

void FTreeVisual::Load(const char* N, IReader* data, u32 dwFlags)
{
	dxRender_Visual::Load(N, data, dwFlags);

	D3DVERTEXELEMENT9* vFormat = NULL;

	// read vertices
	R_ASSERT(data->find_chunk(OGF_GCONTAINER));
	{
		// verts
		u32 ID = data->r_u32();
		vBase = data->r_u32();
		vCount = data->r_u32();
		vFormat = RImplementation.getVB_Format(ID);

		VERIFY(NULL==p_rm_Vertices);

		p_rm_Vertices = RImplementation.getVB(ID);
		p_rm_Vertices->AddRef();

		// indices
		dwPrimitives = 0;
		ID = data->r_u32();
		iBase = data->r_u32();
		iCount = data->r_u32();
		dwPrimitives = iCount / 3;

		VERIFY(NULL==p_rm_Indices);
		p_rm_Indices = RImplementation.getIB(ID);
		p_rm_Indices->AddRef();
	}

	// load tree-def
	R_ASSERT(data->find_chunk(OGF_TREEDEF2));
	{
		data->r(&xform, sizeof(xform));
		data->r(&c_scale, sizeof(c_scale));
		c_scale.rgb.mul(.5f);
		c_scale.hemi *= .5f;
		c_scale.sun *= .5f;
		data->r(&c_bias, sizeof(c_bias));
		c_bias.rgb.mul(.5f);
		c_bias.hemi *= .5f;
		c_bias.sun *= .5f;
		//Msg				("hemi[%f / %f], sun[%f / %f]",c_scale.hemi,c_bias.hemi,c_scale.sun,c_bias.sun);
	}

	// Geom
	rm_geom.create(vFormat, p_rm_Vertices, p_rm_Indices);

	// Get constants
	m_xform = "m_xform";
	m_xform_v = "m_xform_v";
	c_consts = "consts";
	c_wave = "wave";
	c_wind = "wind";
	c_c_bias = "c_bias";
	c_c_scale = "c_scale";
	c_c_sun = "c_sun";

	c_prev_wave = "prev_wave";
	c_prev_wind = "prev_wind";

	c_c_PrevBendersPos = "benders_prevpos";
	c_c_BendersPos = "benders_pos";
	c_nextray_benders = "nextray_benders";
	c_c_BendersSetup = "benders_setup";
}

struct FTreeVisual_setup
{
	u32 dwFrame;
	float scale;
	Fvector4 wave;
	Fvector4 wind;

	FTreeVisual_setup()
	{
		dwFrame = 0;
	}

	void calculate()
	{
		dwFrame = Device.dwFrame;

		// Calc wind-vector3, scale
		float tm_rot = PI_MUL_2 * Device.fTimeGlobal / ps_r__Tree_w_rot;

#ifdef TREE_WIND_EFFECT
		CEnvDescriptor& E = *g_pGamePersistent->Environment().CurrentEnv;
		float fValue = E.m_fTreeAmplitudeIntensity;
		wind.set(_sin(tm_rot), 0, _cos(tm_rot), 0);
		wind.normalize();
#if RENDER!=R_R1
		wind.mul(fValue); // dir1*amplitude
#else // R1
		wind.mul(ps_r__Tree_w_amp); // dir1*amplitude
#endif //-RENDER!=R_R1
#else //!TREE_WIND_EFFECT
		wind.set				(_sin(tm_rot),0,_cos(tm_rot),0);	wind.normalize	();	wind.mul(ps_r__Tree_w_amp);	// dir1*amplitude
#endif //-TREE_WIND_EFFECT
		scale = 1.f / float(FTreeVisual_quant);

		// setup constants
		wave.set(ps_r__Tree_Wave.x, ps_r__Tree_Wave.y, ps_r__Tree_Wave.z,
		         Device.fTimeGlobal * ps_r__Tree_w_speed); // wave
		wave.div(PI_MUL_2);
	}
};

static FTreeVisual_setup tvs, prev_tvs;

void FTreeVisual::update_wind()
{
	if (tvs.dwFrame != Device.dwFrame)
	{
		prev_tvs = tvs; // Save previous frame calculations
		tvs.calculate();
	}
}

void FTreeVisual::Render(CBackend& cmd_list, float LOD, u32)
{
	update_wind();
	// setup constants
#if RENDER!=R_R1
	Fmatrix xform_v;
	xform_v.mul_43(cmd_list.get_xform_view(), xform);
	cmd_list.tree.set_m_xform_v(xform_v); // matrix
#endif
	float s = ps_r__Tree_SBC;
	cmd_list.tree.set_m_xform(xform); // matrix
	cmd_list.tree.set_consts(tvs.scale, tvs.scale, 0, 0); // consts/scale
	cmd_list.tree.set_wave(tvs.wave); // wave
	cmd_list.tree.set_wind(tvs.wind); // wind

	cmd_list.set_c(c_prev_wave, prev_tvs.wave);
	cmd_list.set_c(c_prev_wind, prev_tvs.wind);

#if RENDER!=R_R1
	s *= 1.3333f;
	cmd_list.tree.set_c_scale(s * c_scale.rgb.x, s * c_scale.rgb.y, s * c_scale.rgb.z, s * c_scale.hemi); // scale
	cmd_list.tree.set_c_bias(s * c_bias.rgb.x, s * c_bias.rgb.y, s * c_bias.rgb.z, s * c_bias.hemi); // bias
#else
	CEnvDescriptor& desc = *g_pGamePersistent->Environment().CurrentEnv;
	cmd_list.tree.set_c_scale(s * c_scale.rgb.x, s * c_scale.rgb.y, s * c_scale.rgb.z, s * c_scale.hemi); // scale
	cmd_list.tree.set_c_bias(s * c_bias.rgb.x + desc.ambient.x, s * c_bias.rgb.y + desc.ambient.y,
	                       s * c_bias.rgb.z + desc.ambient.z, s * c_bias.hemi); // bias
#endif
	cmd_list.tree.set_c_sun(s * c_scale.sun, s * c_bias.sun, 0, 0); // sun

#if RENDER==R_R4
	const auto& benders = RImplementation.benders;
	if (benders.count)
		cmd_list.set_c(c_c_BendersSetup, benders.setup);
	upload_benders(cmd_list, c_c_BendersPos, benders.count, benders.pos, benders.dir);
	upload_benders(cmd_list, c_c_PrevBendersPos, benders.count, benders.prev_pos, benders.prev_dir);
#elif RENDER==R_R3
	const auto& grass = g_pGamePersistent->grass_shader_data;
	const int count = ps_ssfx_grass_interactive.y > 0 ? _min(16, int(ps_ssfx_grass_interactive.y) + 1) : 0;
	Fvector4 positions[16], directions[16];
	if (count)
	{
		cmd_list.set_c(c_c_BendersSetup, ps_ssfx_int_grass_params_1);
		positions[0].set(0.f, 0.f, 0.f, 0.f);
		if (ps_ssfx_grass_interactive.x > 0)
			positions[0].set(Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z, -1.f);
		directions[0].set(0.f, -99.f, 0.f, 1.f);
		for (int i = 1; i < count; ++i)
		{
			positions[i].set(grass.pos[i].x, grass.pos[i].y, grass.pos[i].z, grass.radius_curr[i]);
			directions[i].set(grass.dir[i].x, grass.dir[i].y, grass.dir[i].z, grass.str[i]);
		}
	}
	upload_benders(cmd_list, c_c_BendersPos, count, positions, directions);
	upload_benders(cmd_list, c_c_PrevBendersPos, count, grass.prev_pos, grass.prev_dir);
#endif
}

#define PCOPY(a)	a = pFrom->a

void FTreeVisual::Copy(dxRender_Visual* pSrc)
{
	dxRender_Visual::Copy(pSrc);

	FTreeVisual* pFrom = fast_dynamic_cast<FTreeVisual*>(pSrc);

	PCOPY(rm_geom);

	PCOPY(p_rm_Vertices);
	if (p_rm_Vertices) p_rm_Vertices->AddRef();

	PCOPY(vBase);
	PCOPY(vCount);

	PCOPY(p_rm_Indices);
	if (p_rm_Indices) p_rm_Indices->AddRef();

	PCOPY(iBase);
	PCOPY(iCount);
	PCOPY(dwPrimitives);

	PCOPY(xform);
	PCOPY(c_scale);
	PCOPY(c_bias);
}

//-----------------------------------------------------------------------------------
// Stripified Tree
//-----------------------------------------------------------------------------------
FTreeVisual_ST::FTreeVisual_ST(void)
{
}

FTreeVisual_ST::~FTreeVisual_ST(void)
{
}

void FTreeVisual_ST::Release()
{
	inherited::Release();
}

#ifdef USE_DX11
static u64 tree_instance_key(const void* geom, u32 vbase, u32 ibase, u32 prims)
{
	return ((u64(size_t(geom)) * 0x9E3779B97F4A7C15ull) ^ (u64(vbase) << 40) ^ (u64(ibase) << 20) ^ u64(prims)) | 1;
}
#endif

void FTreeVisual_ST::Load(const char* N, IReader* data, u32 dwFlags)
{
	inherited::Load(N, data, dwFlags);
#ifdef USE_DX11
	m_inst_key = tree_instance_key(&*rm_geom, vBase, iBase, dwPrimitives);
#endif
}

#ifdef USE_DX11
// stat_tree_batches <seconds>: how many tree draws could be merged into instanced draws. Per pass kind (main view,
// shadow maps): draws, tree parts (visual objects) drawn, distinct geometry (model and detail level) and runs of
// draws in a row with the same geometry.
namespace tree_batch_stats
{
	struct kind_stats
	{
		u64 draws = 0, distinct = 0, runs = 0, objects = 0;
		xr_unordered_set<u64> seen;
		xr_unordered_set<u64> seen_objects;
		u64 last = 0;
		u32 last_frame = 0;
	};
	static kind_stats s_kinds[2];
	static bool s_active = false;
	static u32 s_frame_start = 0, s_frames = 0, s_end_time = 0, s_prev_frame = 0;

	void start(float seconds)
	{
		for (kind_stats& k : s_kinds)
			k = kind_stats();
		s_active = true;
		s_frame_start = Device.dwFrame;
		s_prev_frame = Device.dwFrame;
		s_end_time = Device.dwTimeGlobal + iFloor(seconds * 1000.f);
		Msg("* [Tree batches] measuring for %.0f s...", seconds);
	}

	void finish()
	{
		s_active = false;
		const u32 frames = _max(1u, Device.dwFrame - s_frame_start);
		static const char* names[] = { "main view", "shadow maps" };
		Msg("* [Tree batches] per frame over %u frames:", frames);
		for (int i = 0; i < 2; i++)
		{
			kind_stats& k = s_kinds[i];
			k.distinct += k.seen.size();
			k.objects += k.seen_objects.size();
			Msg("*   %-12s draws %7.1f, tree parts drawn %7.1f, distinct geometry %6.1f, runs of the same geometry %7.1f",
				names[i], double(k.draws) / frames, double(k.objects) / frames, double(k.distinct) / frames, double(k.runs) / frames);
		}
		xrLogger::FlushLog();
	}

	void record(u32 phase, const void* object, const void* geom, u32 vbase, u32 ibase, u32 prims)
	{
		if (!s_active)
			return;
		// MT renderer: tree draws are recorded on several threads
		static xrCriticalSection lock;
		xrCriticalSectionGuard guard(&lock);
		if (!s_active)
			return;
		if (Device.dwFrame != s_prev_frame)
		{
			// New frame: distinct counts are per frame
			for (kind_stats& k : s_kinds)
			{
				k.distinct += k.seen.size();
				k.seen.clear();
				k.objects += k.seen_objects.size();
				k.seen_objects.clear();
			}
			s_prev_frame = Device.dwFrame;
			if (Device.dwTimeGlobal >= s_end_time)
			{
				finish();
				return;
			}
		}
		kind_stats& k = s_kinds[phase == CRender::PHASE_SMAP ? 1 : 0];
		const u64 key = (u64(size_t(geom)) * 0x9E3779B97F4A7C15ull) ^ (u64(vbase) << 40) ^ (u64(ibase) << 20) ^ u64(prims);
		k.draws++;
		k.seen.insert(key);
		k.seen_objects.insert(u64(size_t(object)));
		if (key != k.last || k.last_frame != Device.dwFrame)
			k.runs++;
		k.last = key;
		k.last_frame = Device.dwFrame;
	}
}
#endif

void FTreeVisual_ST::Render(CBackend& cmd_list, float LOD, u32 phase)
{
	inherited::Render(cmd_list, LOD, phase);
#ifdef USE_DX11
	tree_batch_stats::record(phase, this, &*rm_geom, vBase, iBase, dwPrimitives);
#endif
	cmd_list.set_Geometry(rm_geom);
	cmd_list.Render(D3DPT_TRIANGLELIST, vBase, 0, vCount, iBase, dwPrimitives);
	cmd_list.stat.geometry(phase == IRender_interface::PHASE_SMAP).s_flora.add(vCount);
}

#ifdef USE_DX11
static void write_rows(Fvector4* rows, const Fmatrix& m)
{
	// As R_constant sets a 3x4 matrix
	rows[0].set(m._11, m._21, m._31, m._41);
	rows[1].set(m._12, m._22, m._32, m._42);
	rows[2].set(m._13, m._23, m._33, m._43);
}

void FTreeVisual::write_instance(CBackend& cmd_list, Fvector4* rows) const
{
	// The values Render sets for a tree
	Fmatrix xform_v;
	xform_v.mul_43(cmd_list.get_xform_view(), xform);
	write_rows(rows, xform);
	write_rows(rows + 3, xform_v);
	const float s = ps_r__Tree_SBC * 1.3333f;
	rows[6].set(s * c_scale.rgb.x, s * c_scale.rgb.y, s * c_scale.rgb.z, s * c_scale.hemi);
	rows[7].set(s * c_bias.rgb.x, s * c_bias.rgb.y, s * c_bias.rgb.z, s * c_bias.hemi);
	rows[8].set(s * c_scale.sun, s * c_bias.sun, 0, 0);
}

u64 FTreeVisual_ST::instance_key(float) const
{
	return m_inst_key;
}

void FTreeVisual_ST::render_instances(CBackend& cmd_list, float LOD, u32 phase, u32 count)
{
	FTreeVisual::Render(cmd_list, LOD, phase);
	cmd_list.set_Geometry(rm_geom);
	cmd_list.RenderInstanced(D3DPT_TRIANGLELIST, vBase, 0, vCount, iBase, dwPrimitives, count);
	cmd_list.stat.geometry(phase == IRender_interface::PHASE_SMAP).s_flora.add(vCount * count);
}
#endif

void FTreeVisual_ST::Copy(dxRender_Visual* pSrc)
{
	inherited::Copy(pSrc);
#ifdef USE_DX11
	m_inst_key = static_cast<const FTreeVisual_ST*>(pSrc)->m_inst_key;
#endif
}

//-----------------------------------------------------------------------------------
// Progressive Tree
//-----------------------------------------------------------------------------------
FTreeVisual_PM::FTreeVisual_PM(void)
{
	pSWI = 0;
	last_lod = 0;
}

FTreeVisual_PM::~FTreeVisual_PM(void)
{
}

void FTreeVisual_PM::Release()
{
	inherited::Release();
}

void FTreeVisual_PM::Load(const char* N, IReader* data, u32 dwFlags)
{
	inherited::Load(N, data, dwFlags);
	R_ASSERT(data->find_chunk(OGF_SWICONTAINER));
	{
		u32 ID = data->r_u32();
		pSWI = RImplementation.getSWI(ID);
	}
#ifdef USE_DX11
	m_inst_lods = pSWI->count;
	// One geometry buffer range can have more than one slide-window table.
	m_inst_key = (tree_instance_key(&*rm_geom, vBase, iBase, 0) ^
		(u64(size_t(pSWI)) * 0x9E3779B97F4A7C15ull)) & 0x0000FFFFFFFFFFFFull;
#endif
}

void FTreeVisual_PM::Render(CBackend& cmd_list, float LOD, u32 phase)
{
	inherited::Render(cmd_list, LOD, phase);
	int lod_id;
	if (LOD >= 0.f)
	{
		lod_id = iFloor((1.f - LOD) * float(pSWI->count - 1) + 0.5f);
#if RENDER == R_R4
		if (phase != CRender::PHASE_SMAP)
#endif
			last_lod = lod_id;
	}
	else
		lod_id = last_lod;
	VERIFY(lod_id>=0 && lod_id<int(pSWI->count));
	FSlideWindow& SW = pSWI->sw[lod_id];
#ifdef USE_DX11
	tree_batch_stats::record(phase, this, &*rm_geom, vBase, iBase + SW.offset, SW.num_tris);
#endif
	cmd_list.set_Geometry(rm_geom);
	cmd_list.Render(D3DPT_TRIANGLELIST, vBase, 0, SW.num_verts, iBase + SW.offset, SW.num_tris);
	cmd_list.stat.geometry(phase == IRender_interface::PHASE_SMAP).s_flora.add(SW.num_verts);
}

#ifdef USE_DX11
u64 FTreeVisual_PM::instance_key(float LOD) const
{
	// Batches use explicit LODs. Capture never reads render-time LOD history.
	if (!m_inst_lods || !(LOD >= 0.f))
		return 0;
	const int lod_id = iFloor((1.f - LOD) * float(m_inst_lods - 1) + 0.5f);
	return m_inst_key | (u64(lod_id + 1) << 48);
}

void FTreeVisual_PM::render_instances(CBackend& cmd_list, float LOD, u32 phase, u32 count)
{
	FTreeVisual::Render(cmd_list, LOD, phase);
	VERIFY(LOD >= 0.f);
	const int lod_id = iFloor((1.f - LOD) * float(m_inst_lods - 1) + 0.5f);
#if RENDER == R_R4
	if (phase != CRender::PHASE_SMAP)
#endif
		last_lod = lod_id;
	FSlideWindow& SW = pSWI->sw[lod_id];
	cmd_list.set_Geometry(rm_geom);
	cmd_list.RenderInstanced(D3DPT_TRIANGLELIST, vBase, 0, SW.num_verts, iBase + SW.offset, SW.num_tris, count);
	cmd_list.stat.geometry(phase == IRender_interface::PHASE_SMAP).s_flora.add(SW.num_verts * count);
}
#endif

void FTreeVisual_PM::Copy(dxRender_Visual* pSrc)
{
	inherited::Copy(pSrc);
	FTreeVisual_PM* pFrom = fast_dynamic_cast<FTreeVisual_PM*>(pSrc);
	PCOPY(pSWI);
#ifdef USE_DX11
	PCOPY(m_inst_lods);
	PCOPY(m_inst_key);
#endif
}
