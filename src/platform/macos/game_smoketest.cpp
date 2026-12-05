// In-game smoke test for the macOS memory/hook layer (Phase 1 step 3).
// Built only with -DH2M_BUILD_GAME_SMOKETEST=ON and run only with H2M_GAMETEST=1.
// Resolves engine and Lua symbols in the running game through memory::module and
// installs a pass-through detour on lua_pcallk that only counts calls.

#include <hooks/detour_hook.hpp>
#include <logger/logger.hpp>
#include <memory/module.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <format>
#include <string_view>
#include <thread>

struct lua_State;

namespace
{
	using lua_KFunction = int (*)(lua_State*);
	using lua_pcallk_t  = int (*)(lua_State*, int, int, int, int, lua_KFunction);

	std::atomic<uint64_t> g_pcall_count{0};
	// Set before the hook is enabled; the original is published by enable() before the entry is patched.
	std::atomic<big::detour_hook*> g_pcallk_hook{nullptr};

	int pcallk_detour(lua_State* L, int nargs, int nresults, int errfunc, int ctx, lua_KFunction k)
	{
		g_pcall_count.fetch_add(1, std::memory_order_relaxed);
		return g_pcallk_hook.load(std::memory_order_acquire)->get_original<lua_pcallk_t>()(L, nargs, nresults, errfunc, ctx, k);
	}
} // namespace

void h2m_run_game_smoketest()
{
	const char* requested = std::getenv("H2M_GAMETEST");
	if (!requested || std::string_view(requested) != "1")
	{
		return;
	}

	memory::module game("Hades II");
	if (!game.loaded())
	{
		LOG(ERROR) << "Game smoke test: module 'Hades II' not found";
		return;
	}
	LOG(INFO) << std::format("Game smoke test: base {:#x}, __TEXT size {:#x}, slide {:#x}", game.begin().as<std::uintptr_t>(), game.size(), game.slide());

	constexpr std::string_view names[] = {
	    "sgg::ScriptManager::Load(char const*)",
	    "lua_pcallk",
	    "luaL_loadbufferx",
	    "lua_newstate",
	    "luaO_nilobject_",
	};
	bool all_found = true;
	for (const auto name : names)
	{
		const auto address = game.get_symbol(name);
		all_found         &= static_cast<bool>(address);
		LOG(INFO) << std::format("Game smoke test: {} -> {:#x}{}", name, address.as<std::uintptr_t>(), address ? std::format(" (static {:#x})", address.as<std::uintptr_t>() - game.slide()) : " NOT FOUND");
	}
	if (!all_found)
	{
		LOG(ERROR) << "Game smoke test: missing symbols, skipping hook test";
		return;
	}

	// Intentionally leaked: the trampoline must outlive any call still in flight.
	auto* hook = new big::detour_hook("lua_pcallk", game.get_symbol("lua_pcallk").as<void*>(), reinterpret_cast<void*>(&pcallk_detour));
	g_pcallk_hook.store(hook, std::memory_order_release);
	hook->enable();
	if (!hook->get_original<lua_pcallk_t>())
	{
		LOG(ERROR) << "Game smoke test: lua_pcallk hook failed";
		return;
	}
	LOG(INFO) << "Game smoke test: lua_pcallk hooked (pass-through counter)";

	std::thread(
	    [hook]
	    {
		    for (int i = 1; i <= 6; i++)
		    {
			    std::this_thread::sleep_for(std::chrono::seconds(5));
			    LOG(INFO) << std::format("Game smoke test: {}s, lua_pcallk calls = {}", i * 5, g_pcall_count.load());
		    }
		    hook->disable();
		    const auto at_disable = g_pcall_count.load();
		    std::this_thread::sleep_for(std::chrono::seconds(5));
		    LOG(INFO) << std::format("Game smoke test: hook disabled; calls after disable = {} (expected 0). Done.", g_pcall_count.load() - at_disable);
	    })
	    .detach();
}
