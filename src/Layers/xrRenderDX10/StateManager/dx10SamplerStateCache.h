#ifndef	dx10SamplerStateCache_included
#define	dx10SamplerStateCache_included
#pragma once


class dx10SamplerStateCache
{
public:
	enum
	{
		hInvalidHandle = 0xFFFFFFFF
	};

	//	State handle
	typedef u32 SHandle;
	typedef xr_vector<SHandle> HArray;
public:
	dx10SamplerStateCache();
	~dx10SamplerStateCache();

	void ClearStateArray();

	SHandle GetState(D3D_SAMPLER_DESC& desc);

	void VSApplySamplers(HArray& samplers);
	void PSApplySamplers(HArray& samplers);
	void GSApplySamplers(HArray& samplers);
#ifdef USE_DX11
	void HSApplySamplers(HArray& samplers);
	void DSApplySamplers(HArray& samplers);
	void CSApplySamplers(HArray& samplers);
#endif

	void SetMaxAnisotropy(u32 uiMaxAniso);
	void SetMipLODBias(float uiMipLODBias);
	// Both at once, rebuilding the sampler states only once
	void SetMaxAnisotropyAndMipLODBias(u32 uiMaxAniso, float fMipLODBias);

	// Invalidate bindings after writes outside the cache.
	void ResetDeviceState();
	void InvalidatePSSampler0() { m_aPSSamplers.known &= ~1u; }
#ifdef USE_DX11
	void InvalidateCSSamplers(u32 count)
	{
		VERIFY(count <= D3D_COMMONSHADER_SAMPLER_SLOT_COUNT);
		m_aCSSamplers.known &= ~((1u << count) - 1);
	}
#endif

	//	Private declarations
private:
	typedef ID3DSamplerState IDeviceState;
	typedef D3D_SAMPLER_DESC StateDecs;

	struct StateRecord
	{
		u32 m_crc;
		IDeviceState* m_pState;
		// The state for the settings before the last SetMaxAnisotropyAndMipLODBias: the upscaler switches the scene's
		// mip bias on and off every frame, and each switch rebuilt every sampler state (brodrigz/xray-monolith 777c5220d)
		IDeviceState* m_pAlternateState = nullptr;
		u32 m_alternateAniso = 0;
		float m_alternateMipLODBias = 0.0f;
	};

private:
	void CreateState(StateDecs desc, IDeviceState** ppIState);
	SHandle FindState(const StateDecs& desc, u32 StateCRC);

	struct StageSamplers
	{
		IDeviceState* bound[D3D_COMMONSHADER_SAMPLER_SLOT_COUNT] = {};
		u32 known = 0;
	};

	template<typename Bind>
	void ApplySamplers(const HArray& samplers, StageSamplers& stage, Bind bind) const;

	//	Private data
private:
	//	This must be cleared on device destroy
	xr_vector<StateRecord> m_StateArray;

	StageSamplers m_aPSSamplers;
	StageSamplers m_aVSSamplers;
	StageSamplers m_aGSSamplers;
#ifdef USE_DX11
	StageSamplers m_aHSSamplers;
	StageSamplers m_aDSSamplers;
	StageSamplers m_aCSSamplers;
#endif

	u32 m_uiMaxAnisotropy;
	float m_uiMipLODBias;	
};

extern dx10SamplerStateCache SSManager;

#endif	//	dx10SamplerStateCache_included
