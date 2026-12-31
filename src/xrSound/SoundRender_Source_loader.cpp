#include "stdafx.h"
#pragma hdrstop

#include <msacm.h>

#include "SoundRender_Core.h"
#include "SoundRender_Source.h"

//	SEEK_SET	0	File beginning
//	SEEK_CUR	1	Current file pointer position
//	SEEK_END	2	End-of-file
int ov_seek_func(void* datasource, s64 offset, int whence)
{
	IReader* reader = static_cast<IReader*>(datasource);
	s64 origin;
	switch (whence)
	{
	case SEEK_SET: origin = 0; break;
	case SEEK_CUR: origin = reader->tell(); break;
	case SEEK_END: origin = reader->length(); break;
	default: return -1;
	}

	if (offset < -origin || offset > reader->length() - origin)
		return -1;
	reader->seek(static_cast<int>(origin + offset));
	return 0;
}

size_t ov_read_func(void* ptr, size_t size, size_t nmemb, void* datasource)
{
	IReader* reader = static_cast<IReader*>(datasource);
	const int elapsed = reader->elapsed();
	if (elapsed <= 0 || size == 0 || nmemb == 0)
		return 0;

	const size_t blocks = _min(static_cast<size_t>(elapsed) / size, nmemb);
	if (blocks > 0)
		reader->r(ptr, static_cast<int>(blocks * size));
	return blocks;
}

int ov_close_func(void* datasource)
{
	return 0;
}

long ov_tell_func(void* datasource)
{
	return ((IReader*)datasource)->tell();
}

void CSoundRender_Source::decompress(u32 line, OggVorbis_File* ovf)
{
	const u32 lineSize = SoundRender->cache.get_linesize();
	auto* dest = static_cast<char*>(SoundRender->cache.get_dataptr(CAT, line));
	const u64 byteOffset = u64(line) * lineSize;
	if (!ovf || !m_wformat.nBlockAlign || byteOffset >= dwBytesTotal)
	{
		Memory.mem_fill(dest, 0, lineSize);
		return;
	}

	const s64 pcmOffset = static_cast<s64>(byteOffset / m_wformat.nBlockAlign);
	if (ov_pcm_tell(ovf) != pcmOffset && ov_pcm_seek(ovf, pcmOffset) != 0)
	{
		Memory.mem_fill(dest, 0, lineSize);
		return;
	}

	const u32 bytes = _min(dwBytesTotal - static_cast<u32>(byteOffset), lineSize);
	i_decompress_fr(ovf, dest, bytes);
	if (bytes < lineSize)
		Memory.mem_fill(dest + bytes, 0, lineSize - bytes);
}

bool CSoundRender_Source::LoadWave(LPCSTR pName)
{
	PROF_EVENT("Sound: Load ogg", PROF_CAT(Streaming));
	pname = pName;

	IReader* wave = FS.r_open(pname.c_str());
	if (!wave || wave->length() <= 0)
	{
		Msg("! Can't open wave file: %s", pname.c_str());
		if (wave)
			FS.r_close(wave);
		return false;
	}

	OggVorbis_File ovf{};
	ov_callbacks ovc = {ov_read_func, ov_seek_func, ov_close_func, ov_tell_func};
	if (ov_open_callbacks(wave, &ovf, nullptr, 0, ovc) < 0)
	{
		Msg("! Can't decode wave file: %s", pname.c_str());
		FS.r_close(wave);
		return false;
	}

	const vorbis_info* ovi = ov_info(&ovf, -1);
	if (!ovi || ovi->rate != 44100 || (ovi->channels != 1 && ovi->channels != 2))
	{
		Msg("! Invalid source rate/channels: %s", pname.c_str());
		ov_clear(&ovf);
		FS.r_close(wave);
		return false;
	}

	const u32 bytesPerFrame = 2u * ovi->channels;
	const s64 pcmTotal = ov_pcm_total(&ovf, -1);
	if (pcmTotal <= 0 || pcmTotal > u32(-1) / bytesPerFrame)
	{
		Msg("! Invalid source length: %s", pname.c_str());
		ov_clear(&ovf);
		FS.r_close(wave);
		return false;
	}

#ifdef DEBUG
    if (ovi->channels == 2)
    {
        Msg("stereo sound source [%s]", pname.c_str());
    }
#endif // #ifdef DEBUG

	float minDist = m_fMinDist;
	float maxDist = m_fMaxDist;
	float maxAIDist = m_fMaxAIDist;
	float baseVolume = m_fBaseVolume;
	u32 gameType = m_uGameType;
	const vorbis_comment* ovm = ov_comment(&ovf, -1);
	if (ovm && ovm->comments > 0 && ovm->user_comments && ovm->comment_lengths &&
		ovm->user_comments[0] && ovm->comment_lengths[0] >= int(sizeof(u32)))
	{
		IReader F(ovm->user_comments[0], ovm->comment_lengths[0]);
		const int length = ovm->comment_lengths[0];
		u32 vers = F.r_u32();
		if (vers == 0x0001 && length >= 16)
		{
			minDist = F.r_float();
			maxDist = F.r_float();
			baseVolume = 1.0f;
			gameType = F.r_u32();
			maxAIDist = maxDist;
		}
		else if (vers == 0x0002 && length >= 20)
		{
			minDist = F.r_float();
			maxDist = F.r_float();
			baseVolume = F.r_float();
			gameType = F.r_u32();
			maxAIDist = maxDist;
		}
		else if (vers == OGG_COMMENT_VERSION && length >= 24)
		{
			minDist = F.r_float();
			maxDist = F.r_float();
			baseVolume = F.r_float();
			gameType = F.r_u32();
			maxAIDist = F.r_float();
		}
		else
		{
			if (Core.isDebug())
			{
				Log("! Invalid ogg-comment version or length, file: ", pname.c_str());
			}
		}
	}
	else
	{
		if (Core.isDebug())
		{
			Log("! Missing or truncated ogg-comment, file: ", pname.c_str());
		}
	}
	if (!(maxAIDist >= 0.1f && maxDist >= 0.1f))
	{
		Msg("! Invalid max distance: %s", pname.c_str());
		ov_clear(&ovf);
		FS.r_close(wave);
		return false;
	}

	m_fMinDist = minDist;
	m_fMaxDist = maxDist;
	m_fMaxAIDist = maxAIDist;
	m_fBaseVolume = baseVolume;
	m_uGameType = gameType;

	m_wformat.nSamplesPerSec = ovi->rate;
	m_wformat.wFormatTag = WAVE_FORMAT_PCM;
	m_wformat.nChannels = static_cast<u16>(ovi->channels);
	m_wformat.wBitsPerSample = 16;
	m_wformat.nBlockAlign = static_cast<u16>(bytesPerFrame);
	m_wformat.nAvgBytesPerSec = m_wformat.nSamplesPerSec * m_wformat.nBlockAlign;
	dwBytesTotal = static_cast<u32>(pcmTotal * bytesPerFrame);
	fTimeTotal = s_f_def_source_footer + dwBytesTotal / float(m_wformat.nAvgBytesPerSec);

	ov_clear(&ovf);
	FS.r_close(wave);

	return true;
}

bool CSoundRender_Source::load(LPCSTR name, bool prefetch)
{
	string_path fn, N;
	xr_strcpy(N, name);
	strlwr(N);
	if (strext(N)) *strext(N) = 0;

	fname = N;

	strconcat(sizeof(fn), fn, N, ".ogg");
	if (!FS.exist("$level$", fn))
		FS.update_path(fn, "$game_sounds$", fn);

	const bool found = FS.exist(fn);
	if (!found)
		Msg("! Can't find sound '%s'", name);

	if (!found || !LoadWave(fn))
	{
		if (prefetch)
			return false;
		FS.update_path(fn, "$game_sounds$", "$no_sound.ogg");
		if (!LoadWave(fn))
			return false;
	}

	SoundRender->cache.cat_create(CAT, dwBytesTotal);
	return true;
}

void CSoundRender_Source::unload()
{
	SoundRender->cache.cat_destroy(CAT);
	fTimeTotal = 0.0f;
	dwBytesTotal = 0;
}
