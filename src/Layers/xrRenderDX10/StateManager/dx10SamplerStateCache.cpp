#include "stdafx.h"
#include "dx10State.h"

#include "../dx10StateUtils.h"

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
	const auto validate = [this](StateDecs& state)
	{
		state.MaxAnisotropy = m_uiMaxAnisotropy;
		state.MipLODBias = m_uiMipLODBias;
		dx10StateUtils::ValidateState(state);
	};
#ifdef USE_DX11
	{
		// Writers take every context lock, so one shared lock suffices here.
		xrSRWLockGuard read(m_contexts[CHW::IMM_CTX_ID].lock, true);
		StateDecs candidate = desc;
		validate(candidate);
		const SHandle found = FindState(candidate, dx10StateUtils::GetHash(candidate));
		if (found != hInvalidHandle)
		{
			desc = candidate;
			return found;
		}
	}
	WriteGuard write(*this);
#endif
	// Revalidate the original descriptor under the write lock. Settings or
	// the cache may have changed since the shared lookup.
	validate(desc);
	const u32 crc = dx10StateUtils::GetHash(desc);

	SHandle hResult = FindState(desc, crc);

	if (hResult == hInvalidHandle)
	{
		StateRecord rec;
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
	rec.m_crc = dx10StateUtils::GetHash(desc);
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

#ifdef USE_DX11
void dx10SamplerStateCache::InvalidateBindings(u32 context_id)
{
	VERIFY(context_id < CHW::D3DContextCount);
	auto& context = m_contexts[context_id];
	xrSRWLockGuard lock(context.lock);
	for (auto& stage : context.stages)
		stage.valid = 0;
}

void dx10SamplerStateCache::InvalidateSlots(u32 context_id, Stage stage, u32 mask)
{
	VERIFY(context_id < CHW::D3DContextCount);
	auto& context = m_contexts[context_id];
	xrSRWLockGuard lock(context.lock);
	context.stages[static_cast<u32>(stage)].valid &= ~mask;
}
#endif

void dx10SamplerStateCache::ClearStateArray()
{
#ifdef USE_DX11
	WriteGuard write(*this);
	for (auto& context : m_contexts)
		for (auto& stage : context.stages)
			stage.valid = 0;
#endif
	for (u32 i = 0; i < m_StateArray.size(); ++i)
	{
		_RELEASE(m_StateArray[i].m_pState);
#ifdef USE_DX11
		_RELEASE(m_StateArray[i].m_pAniso1x);
#endif
	}

	m_StateArray.clear_not_free();
}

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
#ifdef USE_DX11
	static_assert(slots < 32);
	constexpr u32 all_slots = (1u << slots) - 1;
	const auto apply = [&](Stage stage, const HArray& samplers, auto bind)
	{
		prepare(samplers);
		auto& previous = recording.stages[static_cast<u32>(stage)];
		const auto changed = [&](u32 i)
		{
			return !(previous.valid & (1u << i)) || previous.bound[i] != bound[i];
		};
		for (u32 i = 0; i < slots;)
		{
			if (!changed(i))
			{
				++i;
				continue;
			}

			const u32 start = i;
			do
			{
				previous.bound[i] = bound[i];
				++i;
			} while (i < slots && changed(i));
			(context->*bind)(start, i - start, bound + start);
		}
		previous.valid = all_slots;
	};

	apply(Stage::GS, state.m_GSSamplers, &ID3D11DeviceContext::GSSetSamplers);
	apply(Stage::VS, state.m_VSSamplers, &ID3D11DeviceContext::VSSetSamplers);
	apply(Stage::PS, state.m_PSSamplers, &ID3D11DeviceContext::PSSetSamplers);
	apply(Stage::HS, state.m_HSSamplers, &ID3D11DeviceContext::HSSetSamplers);
	apply(Stage::DS, state.m_DSSamplers, &ID3D11DeviceContext::DSSetSamplers);
	apply(Stage::CS, state.m_CSSamplers, &ID3D11DeviceContext::CSSetSamplers);
#else
	context->GSSetSamplers(0, slots, prepare(state.m_GSSamplers));
	context->VSSetSamplers(0, slots, prepare(state.m_VSSamplers));
	context->PSSetSamplers(0, slots, prepare(state.m_PSSamplers));
#endif
}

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
	}
}
