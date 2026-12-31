////////////////////////////////////////////////////////////////////////////
//	Module 		: script_engine_inline.h
//	Created 	: 01.04.2004
//  Modified 	: 01.04.2004
//	Author		: Dmitriy Iassenev
//	Description : XRay Script Engine inline functions
////////////////////////////////////////////////////////////////////////////

#pragma once

IC void CScriptEngine::add_script_process(const EScriptProcessors& process_id, CScriptProcess* script_process)
{
	//	CScriptProcessStorage::const_iterator	I = m_script_processes.find(process_id);
	//	VERIFY									(I == m_script_processes.end());
	m_script_processes.insert(std::make_pair(process_id, script_process));
}

CScriptProcess* CScriptEngine::script_process(const EScriptProcessors& process_id) const
{
	CScriptProcessStorage::const_iterator I = m_script_processes.find(process_id);
	if ((I != m_script_processes.end()))
		return ((*I).second);
	return (0);
}

IC void CScriptEngine::parse_script_namespace(LPCSTR function_to_call, LPSTR name_space, u32 const namespace_size,
                                              LPSTR function, u32 const function_size)
{
	LPCSTR I = function_to_call, J = 0;
	for (; ; J = I, ++I)
	{
		I = strchr(I, '.');
		if (!I)
			break;
	}
	xr_strcpy(name_space, namespace_size, "_G");
	if (!J)
		xr_strcpy(function, function_size, function_to_call);
	else
	{
		CopyMemory(name_space, function_to_call, u32(J - function_to_call)*sizeof(char));
		name_space[u32(J - function_to_call)] = 0;
		xr_strcpy(function, function_size, J + 1);
	}
}

#ifdef USE_LUA_FUNCTOR_CACHE
extern BOOL lua_use_functor_cache;
extern BOOL g_bootComplete;
IC void CScriptEngine::clear_functor_cache()
{
	m_functor_cache.clear();
	m_functor_name_storage.clear();
}

IC void CScriptEngine::invalidate_functor_cache()
{
	clear_functor_cache();
	m_cache_valid = false;
}
#endif // USE_LUA_FUNCTOR_CACHE

template <typename _result_type>
IC bool CScriptEngine::functor(LPCSTR function_to_call, ::luabind::functor<_result_type>& lua_function)
{
	if (!function_to_call || !function_to_call[0])
		return (false);

#ifdef USE_LUA_FUNCTOR_CACHE
	const std::string_view name_sv(function_to_call);
	const size_t type_hash = typeid(_result_type).hash_code();
	const bool cache_active = m_cache_valid && lua_use_functor_cache && g_bootComplete;
	if (cache_active)
	{
		// PROF_EVENT("CScriptEngine::functor cached");
		const FunctorCacheKey lookup_key{ name_sv, type_hash };
		auto it = m_functor_cache.find(lookup_key);
		if (it != m_functor_cache.end())
		{
			if (!it->second.found)
				return (false);
			lua_function = ::luabind::object_cast<::luabind::functor<_result_type>>(it->second.object);
			return (true);
		}
	}
#endif
	
	// PROF_EVENT("CScriptEngine::functor");

	// Not in cache or invalid, create new entry
	::luabind::object object;
	if (!function_object(function_to_call, object))
	{
#ifdef USE_LUA_FUNCTOR_CACHE
		// Post-boot negative caching for missing _G.C* engine hooks (cleared on script reload / state reinit)
		if (cache_active && m_cache_valid && name_sv.size() >= 4 && name_sv.compare(0, 4, "_G.C") == 0)
		{
			const FunctorCacheKey lookup_key{ name_sv, type_hash };
			if (m_functor_cache.find(lookup_key) == m_functor_cache.end())
			{
				const xr_string& kept = m_functor_name_storage.emplace_back(name_sv.data(), name_sv.size());
				const FunctorCacheKey stored_key{ std::string_view(kept.data(), kept.size()), type_hash };
				m_functor_cache.emplace(stored_key, FunctorCacheEntry{ ::luabind::object(), false });
			}
		}
#endif
		return (false);
	}

	lua_function = ::luabind::object_cast<::luabind::functor<_result_type>>(object);

#ifdef USE_LUA_FUNCTOR_CACHE
	// Store in cache (re-check m_cache_valid: function_object may have loaded a script and cleared the cache)
	if (cache_active && m_cache_valid)
	{
		const FunctorCacheKey lookup_key{ name_sv, type_hash };
		if (m_functor_cache.find(lookup_key) == m_functor_cache.end())
		{
			const xr_string& kept = m_functor_name_storage.emplace_back(name_sv.data(), name_sv.size());
			const FunctorCacheKey stored_key{ std::string_view(kept.data(), kept.size()), type_hash };
			m_functor_cache.emplace(stored_key, FunctorCacheEntry{ object, true });
		}
	}
#endif

	return (true);
}

#ifdef USE_DEBUGGER
#	ifndef USE_LUA_STUDIO
		IC CScriptDebugger *CScriptEngine::debugger	()
		{
			return			(m_scriptDebugger);
		}
#	else // ifndef USE_LUA_STUDIO
#	endif // ifndef USE_LUA_STUDIO
#endif // #ifdef USE_DEBUGGER
