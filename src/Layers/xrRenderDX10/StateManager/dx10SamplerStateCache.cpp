#include "stdafx.h"
#include "dx10State.h"

#include "../dx10StateUtils.h"
#include <type_traits>
#include <utility>

using dx10StateUtils::operator==;

dx10SamplerStateCache SSManager;

#ifdef USE_DX11
// Binding takes just the recording context's lock. Only cache changes need
// to exclude every reader, always acquiring the locks in context order.
struct dx10SamplerStateCache::WriteGuard
{
	dx10SamplerStateCache& cache;

	explicit WriteGuard(dx10SamplerStateCache& owner) : cache(owner)
	{
		for (auto& context : cache.m_contexts)
			context.lock.AcquireExclusive();
	}

	~WriteGuard()
	{
		for (auto& context : cache.m_contexts)
			context.lock.ReleaseExclusive();
	}

	WriteGuard(const WriteGuard&) = delete;
	WriteGuard& operator=(const WriteGuard&) = delete;
};
#endif

dx10SamplerStateCache::dx10SamplerStateCache():
	m_uiMaxAnisotropy(1), m_uiMipLODBias(0.0f)
{
	static const int iMaxRSStates = 10;
	m_StateArray.reserve(iMaxRSStates);
}

dx10SamplerStateCache::~dx10SamplerStateCache()
{
	ClearStateArray();
}

dx10SamplerStateCache::SHandle dx10SamplerStateCache::GetState(D3D_SAMPLER_DESC& desc)
{
#ifdef USE_DX11
	WriteGuard write(*this);
#endif

	//	MaxAnisitropy is reset by ValidateState if not aplicable
	//	to the filter mode used.
	desc.MaxAnisotropy = m_uiMaxAnisotropy;
	desc.MipLODBias = m_uiMipLODBias;
	dx10StateUtils::ValidateState(desc);

	u32 crc = dx10StateUtils::GetHash(desc);

	SHandle hResult = FindState(desc, crc);

	if (hResult == hInvalidHandle)
	{
		StateRecord rec;
		rec.m_crc = crc;
		CreateStates(rec, desc);
		hResult = m_StateArray.size();
		m_StateArray.push_back(rec);
	}

	return hResult;
}

void dx10SamplerStateCache::CreateStates(StateRecord& rec, const StateDecs& desc)
{
	_RELEASE(rec.m_pState);
	CHK_DX(HW.pDevice->CreateSamplerState(&desc, &rec.m_pState));
#ifdef USE_DX11
	_RELEASE(rec.m_pAniso1x);
	// Validation already sets non-anisotropic filters to 1x.
	if (desc.MaxAnisotropy > 1)
	{
		StateDecs shadow = desc;
		shadow.MaxAnisotropy = 1;
		CHK_DX(HW.pDevice->CreateSamplerState(&shadow, &rec.m_pAniso1x));
	}
#endif
}

dx10SamplerStateCache::SHandle dx10SamplerStateCache::FindState(const StateDecs& desc, u32 StateCRC)
{
	for (u32 i = 0; i < m_StateArray.size(); ++i)
	{
		if (m_StateArray[i].m_crc != StateCRC)
			continue;
		StateDecs candidate;
		m_StateArray[i].m_pState->GetDesc(&candidate);
		if (candidate == desc)
			return i;
	}
	return hInvalidHandle;
}

void dx10SamplerStateCache::ClearStateArray()
{
#ifdef USE_DX11
	WriteGuard write(*this);
#endif
	for (u32 i = 0; i < m_StateArray.size(); ++i)
	{
		_RELEASE(m_StateArray[i].m_pState);
<<<<<<< HEAD
		_RELEASE(m_StateArray[i].m_pAlternateState);
=======
#ifdef USE_DX11
		_RELEASE(m_StateArray[i].m_pAniso1x);
#endif
>>>>>>> origin/dev-preformat
	}

	m_StateArray.clear_not_free();
	ResetDeviceState();
}

<<<<<<< HEAD
template<typename Bind>
void dx10SamplerStateCache::ApplySamplers(const HArray& samplers, StageSamplers& stage, Bind bind) const
{
	constexpr u32 slots = D3D_COMMONSHADER_SAMPLER_SLOT_COUNT;
	static_assert(slots < 32, "Sampler validity mask must fit in u32");
	// Resolve handles on every apply: swapping the scene and post-process variants changes their pointers.
	u32 first_changed = slots;
	for (u32 i = 0; i <= slots; ++i)
	{
		if (i < slots)
		{
			IDeviceState* desired = nullptr;
			if (i < samplers.size() && samplers[i] != hInvalidHandle)
			{
				VERIFY(samplers[i] < m_StateArray.size());
				desired = m_StateArray[samplers[i]].m_pState;
			}
			if (!(stage.known & (1u << i)) || stage.bound[i] != desired)
			{
				stage.bound[i] = desired;
				first_changed = _min(first_changed, i);
				continue;
			}
		}
		if (first_changed != slots)
		{
			(HW.pContext->*bind)(first_changed, i - first_changed, &stage.bound[first_changed]);
			first_changed = slots;
		}
	}
	stage.known = (1u << slots) - 1;
}

using SamplerContext = std::remove_pointer_t<decltype(HW.pContext)>;

void dx10SamplerStateCache::VSApplySamplers(HArray& samplers)
{
	ApplySamplers(samplers, m_aVSSamplers, &SamplerContext::VSSetSamplers);
}

void dx10SamplerStateCache::PSApplySamplers(HArray& samplers)
{
	ApplySamplers(samplers, m_aPSSamplers, &SamplerContext::PSSetSamplers);
}

void dx10SamplerStateCache::GSApplySamplers(HArray& samplers)
{
	ApplySamplers(samplers, m_aGSSamplers, &SamplerContext::GSSetSamplers);
}

#ifdef USE_DX11
void dx10SamplerStateCache::HSApplySamplers(HArray& samplers)
{
	ApplySamplers(samplers, m_aHSSamplers, &SamplerContext::HSSetSamplers);
}

void dx10SamplerStateCache::DSApplySamplers(HArray& samplers)
{
	ApplySamplers(samplers, m_aDSSamplers, &SamplerContext::DSSetSamplers);
}

void dx10SamplerStateCache::CSApplySamplers(HArray& samplers)
{
	ApplySamplers(samplers, m_aCSSamplers, &SamplerContext::CSSetSamplers);
}

#endif
=======
void dx10SamplerStateCache::ApplySamplers(u32 context_id, const dx10State& state)
{
#ifdef USE_DX11
	// Hold the sampler references through binding, including during console setting changes.
	VERIFY(context_id < CHW::D3DContextCount);
	auto& recording = m_contexts[context_id];
	xrSRWLockGuard read(recording.lock, true);
	const bool useAnisotropy = recording.anisotropyEnabled;
#endif
	constexpr u32 slots = D3D_COMMONSHADER_SAMPLER_SLOT_COUNT;
	IDeviceState* bound[slots];
	const auto prepare = [&](const HArray& samplers)
	{
		ZeroMemory(bound, sizeof(bound));
		for (u32 i = 0; i < samplers.size(); ++i)
		{
			if (samplers[i] == hInvalidHandle)
				continue;
			VERIFY(samplers[i] < m_StateArray.size());
			const StateRecord& rec = m_StateArray[samplers[i]];
			bound[i] = rec.m_pState;
#ifdef USE_DX11
			if (!useAnisotropy && rec.m_pAniso1x)
				bound[i] = rec.m_pAniso1x;
#endif
		}
		return bound;
	};

	auto* context = HW.get_context(context_id);
	context->GSSetSamplers(0, slots, prepare(state.m_GSSamplers));
	context->VSSetSamplers(0, slots, prepare(state.m_VSSamplers));
	context->PSSetSamplers(0, slots, prepare(state.m_PSSamplers));
#ifdef USE_DX11
	context->HSSetSamplers(0, slots, prepare(state.m_HSSamplers));
	context->DSSetSamplers(0, slots, prepare(state.m_DSSamplers));
	context->CSSetSamplers(0, slots, prepare(state.m_CSSamplers));
#endif
}
>>>>>>> origin/dev-preformat

void dx10SamplerStateCache::SetMaxAnisotropy(u32 uiMaxAniso)
{
	clamp(uiMaxAniso, (u32)1, (u32)16);

#ifdef USE_DX11
	WriteGuard write(*this);
#endif
	if (m_uiMaxAnisotropy == uiMaxAniso)
		return;

	m_uiMaxAnisotropy = uiMaxAniso;

	for (u32 i = 0; i < m_StateArray.size(); ++i)
	{
		StateRecord& rec = m_StateArray[i];
		StateDecs desc;

		_RELEASE(rec.m_pAlternateState); // made for other settings
		if (!rec.m_pState)
			continue;

		rec.m_pState->GetDesc(&desc);

		//	MaxAnisitropy is reset by ValidateState if not aplicable
		//	to the filter mode used.
		//	Reason: all checks for aniso applicability are done
		//	in ValidateState.
		desc.MaxAnisotropy = m_uiMaxAnisotropy;
		dx10StateUtils::ValidateState(desc);

		CreateStates(rec, desc);
	}
}

void dx10SamplerStateCache::SetMipLODBias(float uiMipLODBias)
{
    if (ps_ssfx_upscaler != Device.Upscalers::NONE)
    {
        if (ps_ssfx_upscaler_automipmap)
        {
            // Formula from the DLSS/FSR programming guide
            uiMipLODBias = log2(float(Device.Real_Width) / Device.Target_Width) - 1.0f;
            Msg("- UPSCALING : Auto Mip-Map Bias [ %f ]", uiMipLODBias);
        }
        else
            Msg("- UPSCALING : Auto Mip-Map disabled by command.");
    }

<<<<<<< HEAD
    if (m_uiMipLODBias == uiMipLODBias)
        return;

    m_uiMipLODBias = uiMipLODBias;

    for (u32 i = 0; i < m_StateArray.size(); ++i)
    {
        StateRecord& rec = m_StateArray[i];
        StateDecs desc;

        _RELEASE(rec.m_pAlternateState); // made for other settings

        rec.m_pState->GetDesc(&desc);

        desc.MipLODBias = m_uiMipLODBias;
        dx10StateUtils::ValidateState(desc);

        // This can cause fragmentation if called too often
        rec.m_pState->Release();
        CreateState(desc, &rec.m_pState);
    }
}


void dx10SamplerStateCache::SetMaxAnisotropyAndMipLODBias(u32 uiMaxAniso, float fMipLODBias)
{
	clamp(uiMaxAniso, (u32)1, (u32)16);

	if (m_uiMaxAnisotropy == uiMaxAniso && m_uiMipLODBias == fMipLODBias)
		return;

	const u32 prevAniso = m_uiMaxAnisotropy;
	const float prevBias = m_uiMipLODBias;
	m_uiMaxAnisotropy = uiMaxAniso;
	m_uiMipLODBias = fMipLODBias;

	for (u32 i = 0; i < m_StateArray.size(); ++i)
	{
		StateRecord& rec = m_StateArray[i];
		StateDecs desc;

		if (!rec.m_pState)
			continue;

		// Back to the settings before the last switch (the scene's bias and the rest of the frame's): reuse that state
		if (rec.m_pAlternateState && rec.m_alternateAniso == uiMaxAniso && rec.m_alternateMipLODBias == fMipLODBias)
		{
			std::swap(rec.m_pState, rec.m_pAlternateState);
			rec.m_alternateAniso = prevAniso;
			rec.m_alternateMipLODBias = prevBias;
			continue;
		}

		rec.m_pState->GetDesc(&desc);

		desc.MaxAnisotropy = m_uiMaxAnisotropy;
		desc.MipLODBias = m_uiMipLODBias;
		dx10StateUtils::ValidateState(desc);

		IDeviceState* next = nullptr;
		CreateState(desc, &next);
		_RELEASE(rec.m_pAlternateState);
		rec.m_pAlternateState = rec.m_pState;
		rec.m_alternateAniso = prevAniso;
		rec.m_alternateMipLODBias = prevBias;
		rec.m_pState = next;
=======
#ifdef USE_DX11
	WriteGuard write(*this);
#endif
	if (m_uiMipLODBias == uiMipLODBias)
		return;

	m_uiMipLODBias = uiMipLODBias;
	for (StateRecord& rec : m_StateArray)
	{
		StateDecs desc;
		rec.m_pState->GetDesc(&desc);
		desc.MipLODBias = m_uiMipLODBias;
		dx10StateUtils::ValidateState(desc);
		CreateStates(rec, desc);
>>>>>>> origin/dev-preformat
	}
}

void dx10SamplerStateCache::ResetDeviceState()
{
	m_aPSSamplers.known = 0;
	m_aVSSamplers.known = 0;
	m_aGSSamplers.known = 0;
#ifdef USE_DX11
	m_aHSSamplers.known = 0;
	m_aDSSamplers.known = 0;
	m_aCSSamplers.known = 0;
#endif
}
