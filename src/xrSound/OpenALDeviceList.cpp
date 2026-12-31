/*
 * Copyright (c) 2005, Creative Labs Inc.
 * All rights reserved.
 * 
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided
 * that the following conditions are met:
 * 
 *     * Redistributions of source code must retain the above copyright notice, this list of conditions and
 * 	     the following disclaimer.
 *     * Redistributions in binary form must reproduce the above copyright notice, this list of conditions
 * 	     and the following disclaimer in the documentation and/or other materials provided with the distribution.
 *     * Neither the name of Creative Labs Inc. nor the names of its contributors may be used to endorse or
 * 	     promote products derived from this software without specific prior written permission.
 * 
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 * PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
 * ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED
 * TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
 * NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */
#include "stdafx.h"

#include "OpenALDeviceList.h"

#pragma warning(push)
#pragma warning(disable:4995)
#include <objbase.h>
#pragma warning(pop)

#ifdef _EDITOR
	log_fn_ptr_type* pLog = NULL;

void __cdecl al_log(char* msg)
{
	Log(msg);
}
#endif

ALDeviceList::ALDeviceList()
{
#ifdef _EDITOR
    pLog = al_log;
#endif

	Enumerate();
}

static void free_devices_token()
{
	if (!snd_devices_token)
		return;

	for (int i = 0; snd_devices_token[i].name; i++)
		xr_free(snd_devices_token[i].name);
	xr_free(snd_devices_token);
	snd_devices_token = nullptr;
}

/*
 * Exit call
 */
ALDeviceList::~ALDeviceList()
{
	free_devices_token();
}

void ALDeviceList::Enumerate()
{
	Msg("SOUND: OpenAL: enumerate devices...");

	free_devices_token();
	m_devices.clear();
	m_defaultDeviceName[0] = '\0';

	auto add_device = [this](LPCSTR name, const ALCchar* specifier)
	{
		ALCdevice* device = alcOpenDevice(specifier);
		if (!device)
			return;

		ALCint major = 0, minor = 0, efxMajor = 0, efxMinor = 0;
		alcGetIntegerv(device, ALC_MAJOR_VERSION, 1, &major);
		alcGetIntegerv(device, ALC_MINOR_VERSION, 1, &minor);
		if (alcIsExtensionPresent(device, "ALC_EXT_EFX"))
		{
			alcGetIntegerv(device, ALC_EFX_MAJOR_VERSION, 1, &efxMajor);
			alcGetIntegerv(device, ALC_EFX_MINOR_VERSION, 1, &efxMinor);
		}

		m_devices.emplace_back(name, specifier ? specifier : "", minor, major, efxMinor, efxMajor);
		alcCloseDevice(device);
	};

	// The default entry has an empty specifier so opening it follows the system default.
	add_device("Default Device", nullptr);
	if (!m_devices.empty())
		xr_strcpy(m_defaultDeviceName, m_devices.front().name);

	if (alcIsExtensionPresent(nullptr, "ALC_ENUMERATE_ALL_EXT"))
	{
		const ALCchar* devices = alcGetString(nullptr, ALC_ALL_DEVICES_SPECIFIER);
		if (devices)
		{
			for (const ALCchar* device = devices; *device != '\0'; device += strlen(device) + 1)
			{
				xr_string name = UTF8_to_CP1251(device);
				const size_t onPos = name.find(" on ");
				if (onPos != xr_string::npos)
					name = name.substr(onPos + 4);

				add_device(name.c_str(), device);
			}
		}
	}
	else
		Msg("SOUND: OpenAL: EnumerationExtension NOT Present");

	//make token
	u32 _cnt = GetNumDevices();
	snd_devices_token = xr_alloc<xr_token>(_cnt + 1);
	snd_devices_token[_cnt].id = -1;
	snd_devices_token[_cnt].name = nullptr;
	for (u32 i = 0; i < _cnt; ++i)
	{
		snd_devices_token[i].id = i;
		snd_devices_token[i].name = xr_strdup(m_devices[i].name);
	}
	//--

	if (0 != GetNumDevices())
		Msg("SOUND: OpenAL: All available devices:");

	for (u32 j = 0; j < GetNumDevices(); j++)
	{
		int ALmajor, ALminor, EFXmajor, EFXminor;
		GetDeviceVersion(j, &ALmajor, &ALminor, &EFXmajor, &EFXminor);
		// Assume EFX by default, we only care about the spec version.
		Msg("%d. %s, Spec Version %d.%d, EFX Spec Version %d.%d",
			j + 1,
			GetDeviceName(j),
			ALmajor,
			ALminor,
			EFXmajor,
			EFXminor
		);
	}
}

LPCSTR ALDeviceList::GetDeviceName(u32 index)
{
	return snd_devices_token[index].name;
}

const ALDeviceDesc* ALDeviceList::GetDeviceDescByName(LPCSTR name)
{
	for (u32 i = 0; i < m_devices.size(); ++i)
	{
		if (_stricmp(name, m_devices[i].name) == 0)
			return &m_devices[i];
	}
	return nullptr;
}

void ALDeviceList::SelectBestDevice()
{
	if (GetNumDevices() == 0)
	{
		Msg("SOUND: Can't select device. List empty");
		return;
	}

	int best_majorVersion = -1;
	int best_minorVersion = -1;
	int ALmajorVersion;
	int ALminorVersion;
	int EFXmajorVersion;
	int EFXminorVersion;

	if (snd_device_name.empty())
	{
		//select best - find default device with best version
		xr_string best_device_name;
		for (u32 i = 0; i < GetNumDevices(); ++i)
		{
			if (_stricmp(m_defaultDeviceName, GetDeviceName(i)) != 0)
				continue;

			GetDeviceVersion(i, &ALmajorVersion, &ALminorVersion, &EFXmajorVersion, &EFXminorVersion);
			if ((ALmajorVersion > best_majorVersion) ||
				(ALmajorVersion == best_majorVersion && ALminorVersion > best_minorVersion))
			{
				best_majorVersion = ALmajorVersion;
				best_minorVersion = ALminorVersion;
				best_device_name = GetDeviceName(i);
			}
		}
		if (best_device_name.empty())
		{
			best_device_name = GetDeviceName(0); //first
		}
		snd_device_name = best_device_name;
	}
	Msg("SOUND: Selected device is %s", snd_device_name.c_str());
}

void ALDeviceList::GetDeviceVersion(u32 index, int* ALmajor, int* ALminor, int* EFXmajor, int* EFXminor)
{
	*ALmajor = m_devices[index].ALmajor_ver;
	*ALminor = m_devices[index].ALminor_ver;
	*EFXmajor = m_devices[index].EFXmajor_ver;
	*EFXminor = m_devices[index].EFXminor_ver;
	return;
}
