#include "xr_alloc.h"
#include "lj_def.h"
#include "lj_arch.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef long (*PNTAVM)(HANDLE handle, void **addr, ULONG zbits,
		       size_t *size, ULONG alloctype, ULONG prot);
extern PNTAVM ntavm;
/* Number of top bits of the lower 32 bits of an address that must be zero.
** Apparently 0 gives us full 64 bit addresses and 1 gives us the lower 2GB.
*/
#define NTAVM_ZEROBITS		1

#define MAX_SIZE_T		(~(size_t)0)
#define MFAIL			((void *)(MAX_SIZE_T))

// Луаджит выделяет память кусками, кратными 128К
// Поэтому сделаю два пула по эти размеры
#define CHUNK_SIZE (64 * 1024)
// 16384 chunks = 1 GB (was 8192 = 512 MB: with a large GAMMA modlist the heap reached ~390 MB of garbage
// right after a load, and a DXML reparse on top ran the pool dry, "LUA error: not enough memory").
// If the low 2 GB has no room for 1 GB, XR_INIT halves the pool down to the old 512 MB.
#define CHUNK_COUNT 16384
#define CHUNK_COUNT_MIN 8192

#define CHUNKS_FROM_SIZE(x) ((x + CHUNK_SIZE - 1) / CHUNK_SIZE)

static int inited = 0;
static int g_chunkCount = 0;
int g_xr_usedChunks = 0;  /* chunks handed out now (lj_gc.c reports new highs) */
void* g_heap;
char g_heapMap[CHUNK_COUNT + 1];
char* g_firstFreeChunk;
char* find_free(int size);

//#define DEBUG_MEM
#ifdef DEBUG_MEM
static char buf[100];
void dump_map(void* ptr, size_t size, char c);
#endif

void XR_INIT()
{
	if (inited)
		return;
	int count = CHUNK_COUNT;
	long st;
	for (;;)
	{
		size_t size = (size_t)CHUNK_SIZE * count;
		g_heap = NULL;
		st = ntavm(INVALID_HANDLE_VALUE, &g_heap, NTAVM_ZEROBITS, &size,
		           MEM_RESERVE|MEM_COMMIT, PAGE_READWRITE);
		if (st >= 0 && g_heap)
			break;
		if (count <= CHUNK_COUNT_MIN)
			break;
		count /= 2;
	}

	// The map's end marker sits after the chunks we got, so find_free never hands out more
	for (int i = 0; i < count; i++)
		g_heapMap[i] = 'x';
	g_heapMap[count] = 0;
	g_firstFreeChunk = g_heapMap;
	g_chunkCount = (st >= 0 && g_heap) ? count : 0;

#ifdef DEBUG_MEM	
	sprintf(buf, "XR_INIT create_block %p result=%X\r\n", g_heap, st);
	OutputDebugString(buf);
#endif
	inited = 1;
}

void* XR_MMAP(size_t size)
{
#ifdef DEBUG_MEM
	sprintf(buf, "XR_MMAP(%Iu)", size);
	OutputDebugString(buf);
#endif
	int chunks = CHUNKS_FROM_SIZE(size);
	char* s = find_free(chunks);
	void* ptr = MFAIL;
	if (s != NULL) {
		ptr = (char*)g_heap + CHUNK_SIZE * (s - g_heapMap);
		for (int i = 0; i < chunks; i++)
			s[i] = 'a';
		g_xr_usedChunks += chunks;
		if (s == g_firstFreeChunk)
			g_firstFreeChunk = find_free(1);
	}
#ifdef DEBUG_MEM
	sprintf(buf, " ptr=%p chunks %d\r\n", ptr, chunks);
	OutputDebugString(buf);
	dump_map(ptr, size, 'U');
#endif
	return ptr;
}

// Судя по комментарию к CALL_MUNMAP, луаджит может объединять выделенные ему чанки
// и освобождать их как один. Надеюсь он не слепит вместе чанки из разных пулов
void XR_DESTROY(void* ptr, size_t size)
{
#ifdef DEBUG_MEM
	sprintf(buf, "XR_DESTROY(ptr=%p, size=%Iu)", ptr, size);
	OutputDebugString(buf);
#endif
	char* s = g_heapMap + ((char*)ptr - (char*)g_heap) / CHUNK_SIZE;
	int count = CHUNKS_FROM_SIZE(size);
	for (int i = 0; i < count; i++)
		s[i] = 'x';
	g_xr_usedChunks -= count;
	if (s < g_firstFreeChunk || !g_firstFreeChunk)
		g_firstFreeChunk = s;
#ifdef DEBUG_MEM	
	dump_map(ptr, size, 'X');
#endif
}

// Находит подряд идущие свободные чанки количеством size, начиная с первого свободного
// Возвращает указатель на группу из heapMap или NULL, если найти не удалось
char* find_free(int size)
{
	char* p = g_firstFreeChunk;
	if (!p) return NULL;

	int count = 0;
	while (*p != '\0') {
		if (*p == 'x')
			count++;
		else
			count = 0;
		p++;
		if (count >= size)
			return p - count;
	}
	return NULL;
}

void XR_EARLY_INIT()
{
	ntavm = (PNTAVM)GetProcAddress(GetModuleHandleA("ntdll.dll"),
	                               "NtAllocateVirtualMemory");
	XR_INIT();
}

static 	char temp[1025];
void dump_map(void* ptr, size_t size, char c)
{
#ifdef DEBUG_MEM
	OutputDebugString("heap:\r\n|-------|-------|-------|-------|-------|-------|-------|-------|-------|-------|-------|-------|-------|-------|-------|-------\r\n");
	strcpy(temp, g_heapMap);
	char *cur = temp + ((char*)ptr - (char*)g_heap) / CHUNK_SIZE;
	for (int i = 0; i < size / CHUNK_SIZE; i++)
		cur[i] = c;
	
	for (int i = 0; i < 8; i++)
	{
		char a = temp[i * 128 + 128];
		temp[i * 128 + 128] = '\0';
		OutputDebugString(temp + i * 128);
		temp[i * 128 + 128] = a;
		OutputDebugString("\r\n");
	}
	OutputDebugString("--------------------------------------------------------------------------------------------------------------------------------\r\n");
#endif
}

// Pool use in 64 KB chunks: total, in use, and the longest free run (the biggest block LuaJIT can still get)
void XR_STATS(int* total, int* used, int* largest_free)
{
	int u = 0, run = 0, best = 0;
	for (int i = 0; i < g_chunkCount; i++)
	{
		if (g_heapMap[i] == 'x')
		{
			if (++run > best)
				best = run;
		}
		else
		{
			run = 0;
			u++;
		}
	}
	*total = g_chunkCount;
	*used = u;
	*largest_free = best;
}
