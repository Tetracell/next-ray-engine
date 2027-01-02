#include "stdafx.h"

void CRenderTarget::phase_smap_spot_clear(CBackend& cmd_list)
{
	/*
	if (RImplementation.b_HW_smap)		u_setrt	(rt_smap_surf, NULL, NULL, rt_smap_d_depth->pRT);
	else								u_setrt	(rt_smap_surf, NULL, NULL, rt_smap_d_ZB);
	CHK_DX								(HW.pDevice->Clear( 0L, NULL, D3DCLEAR_ZBUFFER,	0xffffffff,	1.0f, 0L));
	*/

	// Spot shadow rendering starts from a known D3D state. ClearState bypasses
	// CBackend, so invalidate its mirrors before recording the next light.
	HW.get_context(CHW::IMM_CTX_ID)->ClearState();
	SSManager.InvalidateBindings(CHW::IMM_CTX_ID);
	cmd_list.Invalidate();
	rt_smap_depth->set_slice_write(cmd_list.context_id, 0);
	cmd_list.set_pass_targets(rt_smap_surf, nullptr, nullptr, rt_smap_depth);
	cmd_list.ClearZB(rt_smap_depth->get_ZB(cmd_list.context_id), 1.0f);
}

void CRenderTarget::phase_smap_spot(CBackend& cmd_list, light* L)
{
	rt_smap_depth->set_slice_write(cmd_list.context_id, 0); // Shadowed lights currently share slice 0.

	// Targets + viewport
	//	TODO: DX10: CHeck if we don't need old-style SMAP
	if (RImplementation.o.HW_smap)
		cmd_list.set_pass_targets(rt_smap_surf, nullptr, nullptr, rt_smap_depth);
		//else								u_setrt	(rt_smap_surf, NULL, NULL, rt_smap_ZB);
	else
		VERIFY(!"Use HW SMap only for DX10!");
	D3D_VIEWPORT VP = {(float)L->X.S.posX, (float)L->X.S.posY, (float)L->X.S.size, (float)L->X.S.size, 0, 1};
	//CHK_DX								(HW.pDevice->SetViewport(&VP));
	cmd_list.SetViewport(VP);

	// Misc		- draw only front-faces //back-faces
	cmd_list.set_CullMode(CULL_CCW);
	cmd_list.set_Stencil(FALSE);
	// no transparency
#pragma todo("can optimize for multi-lights covering more than say 50%...")
	if (RImplementation.o.HW_smap) cmd_list.set_ColorWriteEnable(FALSE);
	//CHK_DX								(HW.pDevice->Clear( 0L, NULL, D3DCLEAR_ZBUFFER,	0xffffffff,	1.0f, 0L));
	//	Do it once per smap generation pass in phase_smap_spot_clear
	//RCache.ClearZB( rt_smap_depth->pZRT, 1.0f);
}

void CRenderTarget::phase_smap_keep(CBackend& cmd_list, ID3DDepthStencilView* zb, u32 size, bool clear)
{
	if (clear)
		cmd_list.ClearZB(zb, 1.0f);
	u_setrt(cmd_list, rt_smap_surf, NULL, NULL, zb);
	D3D_VIEWPORT VP = {0.f, 0.f, (float)size, (float)size, 0, 1};
	cmd_list.SetViewport(VP);
	cmd_list.set_CullMode(CULL_CCW);
	cmd_list.set_Stencil(FALSE);
	cmd_list.set_ColorWriteEnable(FALSE);
}

// The backend skips a texture list it has already set, so the view is re-applied on every stage the atlas texture is
// bound to; the next set_Element applies it on any other
static void smap_keep_apply(CBackend& cmd_list, CTexture* T)
{
	for (u32 stage = 0; stage < CBackend::mtMaxPixelShaderTextures; ++stage)
		if (cmd_list.get_ActiveTexture(stage) == T)
			T->apply_view(cmd_list, stage);
}

static ID3DShaderResourceView* s_smap_keep_saved = nullptr;

void CRenderTarget::smap_keep_bind(CBackend& cmd_list, light* L)
{
	if (!L->m_smap_keep_srv)
		return;
	CTexture* T = rt_smap_depth->pTexture._get();
	s_smap_keep_saved = T->get_SRView();
	T->set_SRView(L->m_smap_keep_srv);
	smap_keep_apply(cmd_list, T);
}

void CRenderTarget::smap_keep_unbind(CBackend& cmd_list, light* L)
{
	if (!L->m_smap_keep_srv)
		return;
	CTexture* T = rt_smap_depth->pTexture._get();
	T->set_SRView(s_smap_keep_saved);
	s_smap_keep_saved = nullptr;
	smap_keep_apply(cmd_list, T);
}

void CRenderTarget::phase_smap_spot_tsh(CBackend& cmd_list, light* L)
{
	VERIFY(!"Implement clear of the buffer for tsh!");
	VERIFY(RImplementation.o.Tshadows);
	cmd_list.set_ColorWriteEnable();
	if (IRender_Light::OMNIPART == L->flags.type)
	{
		// omni-part
		//CHK_DX							(HW.pDevice->Clear( 0L, NULL, D3DCLEAR_TARGET,	0xffffffff,	1.0f, 0L));
		FLOAT ColorRGBA[4] = {1.0f, 1.0f, 1.0f, 1.0f};
		cmd_list.ClearRT(cmd_list.get_RT(), ColorRGBA);
	}
	else
	{
		// real-spot
		// Select color-mask
		ref_shader shader = L->s_spot;
		if (!shader) shader = s_accum_spot;
		cmd_list.set_Element(shader->E[SE_L_FILL]);

		// Fill vertex buffer
		Fvector2 p0, p1;
		u32 Offset;
		u32 C = color_rgba(255, 255, 255, 255);
		float _w = float(L->X.S.size);
		float _h = float(L->X.S.size);
		float d_Z = EPS_S;
		float d_W = 1.f;
		p0.set(.5f / _w, .5f / _h);
		p1.set((_w + .5f) / _w, (_h + .5f) / _h);

		FVF::TL* pv = (FVF::TL*)dxRenderDeviceRender::Instance().Vertex.Lock(4, g_combine->vb_stride, Offset);
		pv->set(EPS, float(_h + EPS), d_Z, d_W, C, p0.x, p1.y);
		pv++;
		pv->set(EPS, EPS, d_Z, d_W, C, p0.x, p0.y);
		pv++;
		pv->set(float(_w + EPS), float(_h + EPS), d_Z, d_W, C, p1.x, p1.y);
		pv++;
		pv->set(float(_w + EPS), EPS, d_Z, d_W, C, p1.x, p0.y);
		pv++;
		dxRenderDeviceRender::Instance().Vertex.Unlock(4, g_combine->vb_stride);
		cmd_list.set_Geometry(g_combine);

		// draw
		cmd_list.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
	}
}
