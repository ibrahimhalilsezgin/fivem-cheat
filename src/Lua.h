#pragma once
#include <windows.h>
#include <cstddef>

namespace Lua
{
	using lua_Reader = const char* (__fastcall*)(void* L, void* ud, size_t* sz);

	using lua_load_t     = int  (__fastcall*)(void* L, lua_Reader reader, void* dt, const char* chunkname, const char* mode);
	using luaD_pcall_t   = int  (__fastcall*)(void* L, void* func, void* u, std::ptrdiff_t old_top, std::ptrdiff_t ef);
	using lua_settop_t   = int  (__fastcall*)(void* L, int idx);
	using luaS_new_t     = void*(__fastcall*)(void* L, const char* str);
	using lua_getfield_t = void (__fastcall*)(void* L, void* table_obj, const char* key);

	void Init();

	bool IsReady();

	const char* StatusText();

	bool QueueExecute(const char* code);

	bool QueueExecuteTrusted(const char* code);

	void Cancel();
}
