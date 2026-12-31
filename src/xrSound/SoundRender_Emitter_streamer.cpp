#include "stdafx.h"
#pragma hdrstop

#include "SoundRender_Core.h"
#include "SoundRender_Source.h"
#include "SoundRender_Emitter.h"
#include "SoundRender_Target.h"

void CSoundRender_Emitter::fill_data(u8* _dest, u32 offset, u32 size)
{
	CSoundRender_Source* currentSource = source();
	OggVorbis_File* ovf = target->get_data();
	const u32 lineSize = SoundRender->cache.get_linesize();
	if (!ovf || !lineSize || !currentSource->CAT.size || offset >= currentSource->dwBytesTotal)
	{
		Memory.mem_fill(_dest, 0, size);
		return;
	}

	const u32 bytesToRead = _min(size, currentSource->dwBytesTotal - offset);
	if (bytesToRead < size)
		Memory.mem_fill(_dest + bytesToRead, 0, size - bytesToRead);

	u32 remaining = bytesToRead;
	u32 line = offset / lineSize;
	u32 lineOffset = offset % lineSize;
	while (remaining)
	{
		if (SoundRender->cache.request(currentSource->CAT, line))
			currentSource->decompress(line, ovf);

		const u32 blockSize = _min(remaining, lineSize - lineOffset);
		const auto* data = static_cast<const u8*>(SoundRender->cache.get_dataptr(currentSource->CAT, line));
		CopyMemory(_dest, data + lineOffset, blockSize);
		_dest += blockSize;
		remaining -= blockSize;
		++line;
		lineOffset = 0;
	}
}

void CSoundRender_Emitter::fill_block(void* ptr, u32 size)
{
	//Msg			("stream: %10s - [%X]:%d, p=%d, t=%d",*source->fname,ptr,size,position,source->dwBytesTotal);
	LPBYTE dest = LPBYTE(ptr);
	u32 dwBytesTotal = get_bytes_total();

	if (!dwBytesTotal)
	{
		Memory.mem_fill(dest, 0, size);
		return;
	}

	if (u64(get_cursor(true)) + size > dwBytesTotal)
	{
		// We are reaching the end of data, what to do?
		switch (m_current_state)
		{
		case stPlaying:
			{
				// Fill as much data as we can, zeroing remainder
				if (get_cursor(true) >= dwBytesTotal)
				{
					// ??? We requested the block after remainder - just zero
					Memory.mem_fill(dest, 0, size);
				}
				else
				{
					// Calculate remainder
					u32 sz_data = dwBytesTotal - get_cursor(true);
					u32 sz_zero = size - sz_data;
					VERIFY(size == (sz_data+sz_zero));
					fill_data(dest, get_cursor(false), sz_data);
					Memory.mem_fill(dest + sz_data, 0, sz_zero);
				}
				move_cursor(size);
			}
			break;
		case stPlayingLooped:
			{
				u32 hw_position = 0;
				do
				{
					if (get_cursor(true) >= dwBytesTotal)
						set_cursor(get_cursor(true) % dwBytesTotal);
					u32 sz_data = dwBytesTotal - get_cursor(true);
					u32 sz_write = _min(size - hw_position, sz_data);
					fill_data(dest + hw_position, get_cursor(false), sz_write);
					hw_position += sz_write;
					move_cursor(sz_write);
					set_cursor(get_cursor(true) % dwBytesTotal);
				}
				while (0 != (size - hw_position));
			}
			break;
		default:
			FATAL("SOUND: Invalid emitter state");
			break;
		}
	}
	else
	{
		const u64 handleEnd = u64(m_cur_handle_cursor) + source()->dwBytesTotal;
		if (u64(get_cursor(true)) + size > handleEnd && owner_data->fn_attached[0].size())
		{
			u32 rem = 0;
			if (handleEnd > get_cursor(true))
			{
				rem = static_cast<u32>(handleEnd - get_cursor(true));

#ifdef DEBUG
				Msg						("reminder from prev source %d",rem);
#endif // #ifdef DEBUG
				fill_data(dest, get_cursor(false), rem);
				move_cursor(rem);
			}
#ifdef DEBUG
			Msg							("recurce from next source %d", size-rem);
#endif // #ifdef DEBUG
			if (rem == 0)
				set_cursor(get_cursor(true));
			fill_block(dest + rem, size - rem);
		}
		else
		{
			// Everything OK, just stream
			fill_data(dest, get_cursor(false), size);
			move_cursor(size);
		}
	}
}

u32 CSoundRender_Emitter::get_bytes_total() const
{
	u32 res = owner_data->dwBytesTotal;
	return res;
}

float CSoundRender_Emitter::get_length_sec() const
{
	float res = owner_data->get_length_sec();
	return res;
}
