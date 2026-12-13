#include "Lua.h"
#include "Core/Common.hpp"
#include "Core/Memory.hpp"
#include "Core/MinHook/include/MinHook.h"
#include <string>
#include <mutex>
#include <atomic>
#include <vector>
#include <cstdio>
#include <cstdarg>
#include <tlhelp32.h>

namespace Lua
{

	constexpr std::ptrdiff_t LUA_TOP_OFFSET   = 0x10;
	constexpr std::ptrdiff_t LUA_STACK_OFFSET = 0x30;
	constexpr std::ptrdiff_t TValue_SIZE      = 0x20;

	using Pfunc_t = void(__fastcall*)(void* L, void* ud);

	lua_load_t       g_lua_load       = nullptr;
	luaD_pcall_t     g_luaD_pcall     = nullptr;
	luaD_pcall_t     g_luaD_pcallOrig = nullptr;
	lua_settop_t     g_lua_settop     = nullptr;
	luaS_new_t       g_luaS_new       = nullptr;
	lua_getfield_t   g_lua_getfield   = nullptr;
	void*            g_fcall          = nullptr;

	bool   g_syms = false;
	bool   g_hookLive = false;

	std::mutex         g_mtx;
	std::atomic<bool>  g_hasPending{ false };
	std::atomic<bool>  g_trampRun{ false };
	std::atomic<bool>  g_needsCleanup{ false };
	std::string        g_pending;
	std::string        g_trampCode;
	Pfunc_t            g_origPfunc = nullptr;

	volatile void*     g_lastL = nullptr;
	DWORD64            g_execTick = 0;

	thread_local bool t_inRun = false;

	static char g_status[160] = "Idle";
	static char g_logPath[MAX_PATH] = {};

	static const char* LogPath()
	{
		if (g_logPath[0]) return g_logPath;
		GetTempPathA(MAX_PATH, g_logPath);
		strcat_s(g_logPath, "svchost_lua.log");
		return g_logPath;
	}

	static void Log(const char* fmt, ...)
	{
		char line[512];
		SYSTEMTIME st{};
		GetLocalTime(&st);
		int n = std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] ",
			st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
		if (n < 0) n = 0;
		va_list ap;
		va_start(ap, fmt);
		std::vsnprintf(line + n, sizeof(line) - n, fmt, ap);
		va_end(ap);

		std::FILE* f = nullptr;
		if (fopen_s(&f, LogPath(), "a") == 0 && f)
		{
			std::fputs(line, f);
			std::fputc('\n', f);
			std::fflush(f);
			std::fclose(f);
		}
		OutputDebugStringA(line);
		OutputDebugStringA("\n");
	}

	static void SetStatus(const char* s)
	{
		std::snprintf(g_status, sizeof(g_status), "%s", s);
	}

	static void DumpHex(const char* tag, const void* p, size_t n)
	{
		if (!p) { Log("%s: <null>", tag); return; }
		const unsigned char* b = static_cast<const unsigned char*>(p);
		char out[3 * 64 + 1]; size_t o = 0; out[0] = 0;
		if (n > 64) n = 64;
		for (size_t i = 0; i < n; ++i)
		{
			int w = std::snprintf(out + o, sizeof(out) - o, "%02X ", b[i]);
			if (w < 0) break;
			o += static_cast<size_t>(w);
			if (o >= sizeof(out) - 4) break;
		}
		Log("%s [%p]: %s", tag, p, out);
	}

	const char* StatusText() { return g_status; }
	bool IsReady() { return g_syms && g_fcall && g_lua_load && g_luaD_pcall; }

	struct ReaderCtx { const char* data; size_t size; bool done; };
	static const char* __fastcall reader(void* , void* ud, size_t* sz)
	{
		auto* c = static_cast<ReaderCtx*>(ud);
		if (c->done) { *sz = 0; return nullptr; }
		c->done = true;
		*sz = c->size;
		return c->data;
	}

	// Patch oncesi/sonrasi diger thread'leri askiya al. luaD_pcall cok sicak;
	// MinHook .text'i yamalarken baska thread oradaysa bozuk koda dallanir.
	static void FreezeOthers(std::vector<HANDLE>& out)
	{
		out.clear();
		const DWORD pid = GetCurrentProcessId();
		const DWORD self = GetCurrentThreadId();
		HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
		if (snap == INVALID_HANDLE_VALUE) return;
		THREADENTRY32 te{}; te.dwSize = sizeof(te);
		if (Thread32First(snap, &te))
		{
			do {
				if (te.th32OwnerProcessID != pid) continue;
				if (te.th32ThreadID == self) continue;
				HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
				if (!h) continue;
				if (SuspendThread(h) == (DWORD)-1) { CloseHandle(h); continue; }
				out.push_back(h);
			} while (Thread32Next(snap, &te));
		}
		CloseHandle(snap);
	}

	static void ResumeAll(std::vector<HANDLE>& v)
	{
		for (HANDLE h : v) { ResumeThread(h); CloseHandle(h); }
		v.clear();
	}

	// Frozen thread'lerden hicbiri patch bolgesinde degilse true.
	static bool RipSafe(const std::vector<HANDLE>& v, void* f, size_t len)
	{
		ULONG_PTR lo = reinterpret_cast<ULONG_PTR>(f);
		ULONG_PTR hi = lo + len;
		for (HANDLE h : v)
		{
			CONTEXT c{}; c.ContextFlags = CONTEXT_CONTROL;
			if (GetThreadContext(h, &c))
			{
				ULONG_PTR rip = static_cast<ULONG_PTR>(c.Rip);
				if (rip >= lo && rip < hi) return false;
			}
		}
		return true;
	}

	// Patch'i freeze + RIP kontrolu + retry ile uygula. Hot fonksiyon guvenli.
	static MH_STATUS PatchUnderFreeze(bool enable)
	{
		MH_STATUS st = MH_ERROR_NOT_INITIALIZED;
		for (int attempt = 0; attempt < 200; ++attempt)
		{
			std::vector<HANDLE> frozen;
			FreezeOthers(frozen);
			if (!RipSafe(frozen, reinterpret_cast<void*>(g_luaD_pcall), 16))
			{
				ResumeAll(frozen);
				Sleep(1);
				continue;
			}
			st = enable ? MH_EnableHook(reinterpret_cast<LPVOID>(g_luaD_pcall))
			            : MH_DisableHook(reinterpret_cast<LPVOID>(g_luaD_pcall));
			ResumeAll(frozen);
			return st;
		}
		Log("PatchUnderFreeze: RIP never safe (enable=%d)", enable ? 1 : 0);
		return st;
	}

	static void StripHook()
	{
		if (!g_hookLive || !g_luaD_pcall) return;
		// Sadece DISABLE: .text orijinaline doner. MH_RemoveHook KULLANMA —
		// trampoline'i serbest birakir; o anda baska bir thread trampoline
		// icindeyse freed sayfaya dallanip execute-fault olur. Trampoline'i
		// sizdir (kucuk, tek seferlik) -> re-enable icin de hazir kalir.
		MH_STATUS st = PatchUnderFreeze(false);
		g_hookLive = false;
		Log("MinHook disabled under freeze st=%s (.text restored, trampoline kept)",
			MH_StatusToString(st));
	}

	void Cancel()
	{
		// Hook'u silme — oyun hâlâ o kod üzerinde olabilir, crash olur.
		// Sadece kuyruğu temizle; hook bos birakilsin (zararsiz).
		{
			std::lock_guard<std::mutex> lk(g_mtx);
			g_pending.clear();
			g_hasPending.store(false, std::memory_order_relaxed);
			g_trampRun.store(false, std::memory_order_relaxed);
			g_trampCode.clear();
			g_origPfunc = nullptr;
		}
		g_needsCleanup.store(false, std::memory_order_relaxed);
		SetStatus("Idle (timeout, hook bos birakildi)");
		Log("Cancel called (queue cleared, hook left armed)");
	}

	static bool FlagFile(const char* name)
	{
		char tmp[MAX_PATH]{};
		if (GetEnvironmentVariableA("TEMP", tmp, MAX_PATH) == 0) return false;
		char p[MAX_PATH]{};
		std::snprintf(p, sizeof(p), "%s\\%s", tmp, name);
		return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
	}

	static void RunOnThread(void* L, const std::string& code)
	{
		if (!g_lua_load || !g_luaD_pcallOrig || !g_fcall || !L)
		{
			Log("RunOnThread: missing ptrs load=%p orig=%p fcall=%p L=%p",
				g_lua_load, g_luaD_pcallOrig, g_fcall, L);
			SetStatus("Run failed: missing symbols");
			return;
		}

		Log("RunOnThread begin L=%p bytes=%zu", L, code.size());
		t_inRun = true;
		g_lastL = L;
		g_execTick = GetTickCount64();

		if (FlagFile("svchost_noload"))
		{
			Log("RunOnThread: NOLOAD mode -> skip lua_load+luaD_call (trampoline swap only)");
			SetStatus("Executed (NOLOAD test)");
			t_inRun = false;
			return;
		}

		__try
		{
			char* stack0 = *reinterpret_cast<char**>(reinterpret_cast<char*>(L) + LUA_STACK_OFFSET);
			char* top0   = *reinterpret_cast<char**>(reinterpret_cast<char*>(L) + LUA_TOP_OFFSET);
			if (!stack0 || !top0 || top0 < stack0)
			{
				Log("RunOnThread: bad stack=%p top=%p", stack0, top0);
				SetStatus("Run failed: bad lua_State");
				t_inRun = false;
				return;
			}
			// top'u MUTLAK saklama: lua_load/pcall stack'i buyuturse (realloc)
			// stack tabani degisir ve mutlak top pointer'i dangling kalir -> L->top
			// cop olur -> oyun bozuk kod pointer'ina dallanip execute-fault verir.
			// Offset sakla, donuste O ANKI stack tabanina ekle (realloc-guvenli).
			const std::ptrdiff_t topOffBytes = top0 - stack0;

			auto curStack = [&]() -> char* {
				return *reinterpret_cast<char**>(reinterpret_cast<char*>(L) + LUA_STACK_OFFSET);
			};
			auto restoreTop = [&]() {
				char* sNow = curStack();
				if (sNow)
					*reinterpret_cast<char**>(reinterpret_cast<char*>(L) + LUA_TOP_OFFSET) = sNow + topOffBytes;
			};

			ReaderCtx ctx{ code.c_str(), code.size(), false };
			int r = g_lua_load(L, reader, &ctx, "@svchost_exec", "t");
			if (r != 0)
			{
				Log("lua_load failed status=%d", r);
				restoreTop();
				SetStatus("Run failed: lua_load error");
				t_inRun = false;
				return;
			}

			char* stack = curStack();
			char* top = *reinterpret_cast<char**>(reinterpret_cast<char*>(L) + LUA_TOP_OFFSET);
			char* func = top - TValue_SIZE;
			if (!stack || func < stack)
			{
				restoreTop();
				SetStatus("Run failed: stack underflow");
				t_inRun = false;
				return;
			}
			if (stack != stack0)
				Log("RunOnThread: stack realloc %p -> %p (offset=%td)",
					stack0, stack, topOffBytes);

			constexpr unsigned kLuaTFunction = 7;
			const unsigned tt = static_cast<unsigned char>(func[16]) & 0x0Fu;
			if (tt != kLuaTFunction)
			{
				Log("RunOnThread: top tt=%u (want %u) raw=%02X",
					tt, kLuaTFunction, static_cast<unsigned char>(func[16]));
				restoreTop();
				SetStatus("Run failed: not a function");
				t_inRun = false;
				return;
			}

			struct { void* func; int nresults; } ci = { func, 0 };
			const std::ptrdiff_t old_top = func - stack;
			if (FlagFile("svchost_noexec"))
			{
				Log("RunOnThread: NOEXEC mode -> loaded Proto, skip luaD_call");
				restoreTop();
				SetStatus("Executed (NOEXEC test)");
				t_inRun = false;
				return;
			}
			const int pr = g_luaD_pcallOrig(L, g_fcall, &ci, old_top, 0);
			restoreTop();
			if (curStack() != stack)
				Log("RunOnThread: stack realloc during exec %p -> %p", stack, curStack());
			Log("RunOnThread done pcall=%d", pr);
			SetStatus(pr == 0 ? "Executed OK" : "Executed with lua error");
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			Log("RunOnThread AV 0x%08X", GetExceptionCode());
			SetStatus("Run crashed (see lua log)");
		}

		t_inRun = false;
	}

	static void __fastcall Trampoline(void* L, void* ud)
	{
		Pfunc_t orig = g_origPfunc;
		if (orig) orig(L, ud);

		bool run = false;
		std::string code;
		{
			std::lock_guard<std::mutex> lk(g_mtx);
			if (g_trampRun)
			{
				code = std::move(g_trampCode);
				g_trampRun = false;
				g_origPfunc = nullptr;
				run = true;
			}
		}
		if (run)
		{
			Log("Trampoline consuming queue on L=%p", L);
			RunOnThread(L, code);
			Log("Tramp: RunOnThread returned, setting cleanup");
			g_needsCleanup.store(true, std::memory_order_release);
			Log("Tramp: cleanup set, returning into luaD_callnoyield");
		}
	}

	static int __fastcall hk_luaD_pcall(void* L, void* func, void* u, std::ptrdiff_t old_top, std::ptrdiff_t ef)
	{
		bool intercepted = false;
		if (!t_inRun && func != &Trampoline &&
			g_hasPending.load(std::memory_order_relaxed) &&
			!g_trampRun.load(std::memory_order_relaxed))
		{
			std::lock_guard<std::mutex> lk(g_mtx);
			if (g_hasPending.load(std::memory_order_relaxed) &&
				!g_trampRun.load(std::memory_order_relaxed))
			{
				g_trampCode = std::move(g_pending);
				g_hasPending.store(false, std::memory_order_relaxed);
				g_trampRun.store(true, std::memory_order_relaxed);
				g_origPfunc = reinterpret_cast<Pfunc_t>(func);
				func = reinterpret_cast<void*>(&Trampoline);
				intercepted = true;
				SetStatus("Running...");
			}
		}

		if (!g_luaD_pcallOrig) return 0;
		int r = g_luaD_pcallOrig(L, func, u, old_top, ef);
		if (intercepted)
			Log("hk: post-orig pr=%d (about to return to game)", r);
		return r;
	}

	static bool ArmHook()
	{
		if (g_hookLive) return true;
		if (!g_luaD_pcall) return false;

		MH_STATUS st = MH_Initialize();
		if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED)
		{
			Log("MH_Initialize fail %s", MH_StatusToString(st));
			SetStatus("FAIL: MH_Initialize");
			return false;
		}

		st = MH_CreateHook(
			reinterpret_cast<LPVOID>(g_luaD_pcall),
			reinterpret_cast<LPVOID>(&hk_luaD_pcall),
			reinterpret_cast<LPVOID*>(&g_luaD_pcallOrig));
		if (st == MH_ERROR_ALREADY_CREATED)
		{
			// Once olusturulmus, tekrar enable et (freeze + RIP-safe retry)
			st = PatchUnderFreeze(true);
			if (st == MH_OK || st == MH_ERROR_ENABLED)
			{
				g_hookLive = true;
				Log("MinHook re-enabled (freeze)");
				return true;
			}
		}
		if (st != MH_OK)
		{
			Log("MH_CreateHook fail %s", MH_StatusToString(st));
			SetStatus("FAIL: MH_CreateHook");
			return false;
		}

		DumpHex("pcall entry(before enable)", reinterpret_cast<void*>(g_luaD_pcall), 16);
		DumpHex("trampoline", reinterpret_cast<void*>(g_luaD_pcallOrig), 32);

		st = PatchUnderFreeze(true);
		if (st != MH_OK)
		{
			Log("MH_EnableHook fail %s", MH_StatusToString(st));
			SetStatus("FAIL: MH_EnableHook");
			return false;
		}

		DumpHex("pcall entry(after enable)", reinterpret_cast<void*>(g_luaD_pcall), 16);
		Log("hk detour=%p orig(tramp)=%p", reinterpret_cast<void*>(&hk_luaD_pcall), reinterpret_cast<void*>(g_luaD_pcallOrig));
		g_hookLive = true;
		Log("MinHook armed on luaD_pcall (freeze + RIP-safe)");
		return true;
	}

	static bool ResolveSymbols()
	{
		HMODULE m = GetModuleHandleA("citizen-scripting-lua.dll");
		if (!m)
		{
			SetStatus("Waiting for citizen-scripting-lua...");
			return false;
		}
		if (g_syms) return true;

		DWORD64 base = reinterpret_cast<DWORD64>(m);
		Log("Init scan base=%p log=%s", m, LogPath());

		// lua_load: b3258 orijinal + b3889 alternatif imzalar
		static const char* loadSigs[] = {
			"48 89 5C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 55 41 56 41 57 48 8D 6C 24 ? 48 81 EC ? ? ? ? 81 81",
			"48 89 5C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 55 41 56 41 57 48 8D 6C 24",
			"40 53 48 83 EC ? 49 89 D6 49 89 C7 48 8B D9 E8",
			"48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? 49 89 CE 49 89 C7",
			"48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 49 89 D6 49 89 C7 48 8B D9",
		};
		g_lua_load = nullptr;
		for (const char* sig : loadSigs) {
			g_lua_load = reinterpret_cast<lua_load_t>(Core::Mem::Scan(base, sig, 0));
			if (g_lua_load) {
				Log("lua_load found via: %.40s...", sig);
				break;
			}
		}

		g_luaD_pcall   = reinterpret_cast<luaD_pcall_t>  (Core::Mem::Scan(base, "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 83 EC ? 48 8B 44 24 ? 49 8B E9 48 8B B1", 0));
		g_fcall        = reinterpret_cast<void*>         (Core::Mem::Scan(base, "44 8B 42 08 41 B9 01 00 01 00 48 8B 12 E9", 0));
		g_lua_settop   = reinterpret_cast<lua_settop_t>  (Core::Mem::Scan(base, "48 89 5C 24 ? 48 89 6C 24 ? 57 48 83 EC ? 48 8B E9", 0));
		g_luaS_new     = reinterpret_cast<luaS_new_t>    (Core::Mem::Scan(base, "48 89 5C 24 ? 57 48 83 EC ? 4C 8B D2", 0));
		g_lua_getfield = reinterpret_cast<lua_getfield_t>(Core::Mem::Scan(base, "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B F2", 0));

		Log("syms load=%p pcall=%p fcall=%p settop=%p snew=%p getfield=%p",
			g_lua_load, g_luaD_pcall, g_fcall, g_lua_settop, g_luaS_new, g_lua_getfield);
		if (!g_lua_load || !g_luaD_pcall || !g_fcall)
		{
			SetStatus("FAIL: signature miss (see lua log)");
			return false;
		}

		g_syms = true;
		SetStatus("Ready (hook off until Execute)");
		Log("Init OK (short-lived MinHook, no VEH/HWBP)");
		return true;
	}

	void Init()
	{
		if (g_needsCleanup.exchange(false, std::memory_order_acq_rel))
		{
			// Exec bitti: referans gibi hook'u TAMAMEN sil (.text geri yazilir,
			// trampoline serbest birakilir). Boylece oyunun sonraki luaD_pcall'leri
			// bizim detour'dan gecmez -> kalici-arm bozulmasi ortadan kalkar.
			if (g_hookLive) StripHook();
			SetStatus("Executed OK (hook removed)");
		}

		ResolveSymbols();
	}

	static bool QueueExecuteInternal(const char* code)
	{
		if (!code || !*code) return false;
		if (!ResolveSymbols())
		{
			SetStatus("Not ready");
			return false;
		}
		if (g_hasPending.load(std::memory_order_relaxed) ||
			g_trampRun.load(std::memory_order_relaxed) ||
			g_needsCleanup.load(std::memory_order_relaxed))
		{
			SetStatus("Busy — wait for idle");
			return false;
		}

		const size_t n = std::strlen(code);
		{
			std::lock_guard<std::mutex> lk(g_mtx);
			g_pending.assign(code, n);
			g_hasPending.store(true, std::memory_order_relaxed);
		}

		if (!ArmHook())
		{
			std::lock_guard<std::mutex> lk(g_mtx);
			g_pending.clear();
			g_hasPending.store(false, std::memory_order_relaxed);
			return false;
		}

		Log("QueueExecute bytes=%zu armed=1", n);
		SetStatus("Queued — waiting for pcall...");
		return true;
	}

	bool QueueExecute(const char* code)
	{
		return QueueExecuteInternal(code);
	}

	bool QueueExecuteTrusted(const char* code)
	{
		return QueueExecuteInternal(code);
	}
}
