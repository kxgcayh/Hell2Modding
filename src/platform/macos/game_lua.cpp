#include "version.hpp"
#include "game_bindings.hpp"
#include "game_content.hpp"
#include "overlay.hpp"

#include <hooks/hooking.hpp>
#include <lua/lua_manager.hpp>
#include <memory/byte_patch_manager.hpp>
#include <memory/module.hpp>
#include <threads/thread_pool.hpp>

#include "lua_extensions/bindings/hades/audio.hpp"
#include "lua_extensions/bindings/hades/data.hpp"
#include "lua_extensions/bindings/hades/gpk.hpp"
#include "lua_extensions/bindings/gui_ext.hpp"
#include "lua_extensions/bindings/lpeg.hpp"
#include "lua_extensions/bindings/luasocket/luasocket.hpp"
#include "lua_extensions/bindings/paths_ext.hpp"
#include "lua_extensions/lua_module_ext.hpp"

extern "C"
{
#include <lmem.h>
#include <lstate.h>
#include <ltable.h>
	void luaV_execute(lua_State* L);
}

#include <mach-o/loader.h>
#include <uuid/uuid.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <csetjmp>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <utility>

#ifdef H2M_GAME_SMOKETEST
void h2m_run_game_smoketest();
#endif

std::recursive_mutex& h2m::macos::lua_mutex()
{
	static std::recursive_mutex mutex;
	return mutex;
}

namespace
{
	using h2m::macos::lua_mutex;

	// These offsets were checked against the arm64 game build identified below.
	static_assert(sizeof(Table) == 0x40 && offsetof(Table, lsizenode) == 0xb &&
	              offsetof(Table, metatable) == 0x10 && offsetof(Table, array) == 0x18 &&
	              offsetof(Table, node) == 0x20 && offsetof(Table, lastfree) == 0x28 &&
	              offsetof(Table, sizearray) == 0x38);
	static_assert(sizeof(TValue) == 0x10 && offsetof(TValue, value_) == 0 && offsetof(TValue, tt_) == 8);
	static_assert(sizeof(Node) == 0x28 && offsetof(Node, i_val) == 0 && offsetof(Node, i_key) == 0x10 &&
	              offsetof(Node, i_key.nk.tt_) == 0x18 && offsetof(Node, i_key.nk.next) == 0x20);
	static_assert(sizeof(lua_State) == 0xd0 && offsetof(lua_State, status) == 0xa &&
	              offsetof(lua_State, top) == 0x10 && offsetof(lua_State, l_G) == 0x18 &&
	              offsetof(lua_State, ci) == 0x20 && offsetof(lua_State, stack) == 0x38 &&
	              offsetof(lua_State, nCcalls) == 0x46 && offsetof(lua_State, errorJmp) == 0x70);
	static_assert(offsetof(CallInfo, func) == 0 && offsetof(global_State, l_registry) == 0x40 &&
	              offsetof(global_State, version) == 0x110 && offsetof(CClosure, nupvalues) == 0xa &&
	              offsetof(CClosure, upvalue) == 0x20);
	static_assert(sizeof(std::jmp_buf) == 0xc0 && offsetof(global_State, frealloc) == 0 &&
	              offsetof(global_State, ud) == 8 && offsetof(global_State, panic) == 0x100 &&
	              offsetof(global_State, mainthread) == 0x108);

	using game_build_uuid = std::array<unsigned char, 16>;
	constexpr game_build_uuid verified_game_uuid = {
	    0x35, 0xcd, 0x2e, 0x50, 0x2d, 0x78, 0x3a, 0x63, 0x83, 0x5b, 0x3e, 0xb1, 0x22, 0x4c, 0x6d, 0x65};

	std::optional<game_build_uuid> read_game_uuid(const memory::module& game)
	{
		const auto* header = game.begin().as<const mach_header_64*>();
		if (!header || header->filetype != MH_EXECUTE || header->cputype != CPU_TYPE_ARM64)
		{
			return std::nullopt;
		}

		auto cursor = reinterpret_cast<const char*>(header + 1);
		const auto end = cursor + header->sizeofcmds;
		for (uint32_t i = 0; i < header->ncmds && end - cursor >= sizeof(load_command); ++i)
		{
			const auto* command = reinterpret_cast<const load_command*>(cursor);
			if (command->cmdsize < sizeof(*command) || command->cmdsize > end - cursor)
			{
				return std::nullopt;
			}
			if (command->cmd == LC_UUID && command->cmdsize >= sizeof(uuid_command))
			{
				game_build_uuid uuid;
				std::ranges::copy(reinterpret_cast<const uuid_command*>(command)->uuid, uuid.begin());
				return uuid;
			}
			cursor += command->cmdsize;
		}
		return std::nullopt;
	}

	enum class lovely_status : int32_t
	{
		patched = 0,
		unchanged = 4,
	};

	struct lovely_buffer
	{
		char* data;
		size_t size;
		lovely_status status;
	};

	extern "C" int32_t lovely_init(const char* plugins);
	extern "C" lovely_buffer* lovely_apply_buffer_patches(const char* data, size_t size, const char* name, const char* plugins);

	const std::string* g_plugins_path;
	bool g_lovely_ready;
	big::lua_manager* g_manager;
	lua_State** g_game_state;
	int* g_memory_pool_size;
	const TValue* g_nil_object;
	const Node* g_dummy_node;

	template<auto Fn, bool lock = false>
	struct lua_redirect;

	template<typename R, typename... Args, R (*Fn)(Args...), bool lock>
	struct lua_redirect<Fn, lock>
	{
		static inline decltype(Fn) game_fn = nullptr;

		static R call(Args... args)
		{
			if constexpr (lock)
			{
				const std::scoped_lock guard(lua_mutex());
				return game_fn(args...);
			}
			else
			{
				return game_fn(args...);
			}
		}
	};

	struct hook_target
	{
		const char* symbol;
		void* target;
		void* detour;
		void (*set_game_address)(void*);
	};

	template<auto Fn, bool lock = false>
	hook_target redirect(const char* symbol)
	{
		using binding = lua_redirect<Fn, lock>;
		return {symbol, reinterpret_cast<void*>(Fn), reinterpret_cast<void*>(&binding::call),
		    [](void* address) { binding::game_fn = reinterpret_cast<decltype(Fn)>(address); }};
	}

	template<auto Fn>
	void* game_hook_address;

	template<auto Fn>
	hook_target game_hook(const char* symbol)
	{
		return {symbol, nullptr, reinterpret_cast<void*>(Fn), [](void* address) { game_hook_address<Fn> = address; }};
	}

	template<auto Fn>
	auto original()
	{
		return big::hooking::detour_hook_helper::get_original<decltype(Fn)>(game_hook_address<Fn>);
	}

	auto import_callbacks(std::vector<sol::protected_function> big::lua_module_data_ext::* member)
	{
		std::vector<sol::protected_function> callbacks;
		if (g_manager)
		{
			for (const auto& module : g_manager->m_modules)
			{
				const auto& registered = static_cast<big::lua_module_ext&>(*module).m_data_ext.*member;
				callbacks.insert(callbacks.end(), registered.begin(), registered.end());
			}
		}
		return callbacks;
	}

	struct script_import
	{
		lua_State* state;
		std::string_view filename;
		const void* chunk = nullptr;
		sol::optional<sol::environment> environment;
	};

	script_import* g_script_import;

	int delete_manager(lua_State* L)
	{
		const std::scoped_lock guard(lua_mutex());
		if (g_manager && g_manager->lua_state() == L)
		{
			h2m::macos::reset_overlay_frame();
			delete std::exchange(g_manager, nullptr);
		}
		return 0;
	}

	void bind_game_lua(sol::state_view& state, sol::table& api)
	{
		auto on_import = api.create_named("on_import");
		on_import.set_function("pre", [](sol::protected_function callback, sol::this_environment env)
		{
			if (auto* module = static_cast<big::lua_module_ext*>(big::lua_module::this_from(env)))
			{
				module->m_data_ext.m_on_pre_import.push_back(std::move(callback));
			}
		});
		on_import.set_function("post", [](sol::protected_function callback, sol::this_environment env)
		{
			if (auto* module = static_cast<big::lua_module_ext*>(big::lua_module::this_from(env)))
			{
				module->m_data_ext.m_on_post_import.push_back(std::move(callback));
			}
		});

		for (const auto& [name, library] : {
		         std::pair{"package", sol::lib::package}, std::pair{"os", sol::lib::os},
		         std::pair{"debug", sol::lib::debug}, std::pair{"io", sol::lib::io}})
		{
			if (state[name] == sol::lua_nil)
			{
				state.open_libraries(library);
			}
		}
		lua::lpeg::bind(api);
		lua::luasocket::bind(api);

		h2m::macos::resolve_binding_symbols();
		lua::paths_ext::bind(api);
		lua::hades::gpk::bind(api);
		lua::hades::audio::bind(api);
		lua::hades::data::bind(state, api);
		lua::gui_ext::bind(api);

		// A registry reference keeps the finalizer alive until the game closes its Lua state.
		auto* L = state.lua_state();
		lua_newuserdata(L, 1);
		lua_newtable(L);
		lua_pushcfunction(L, delete_manager);
		lua_setfield(L, -2, "__gc");
		lua_setmetatable(L, -2);
		luaL_ref(L, LUA_REGISTRYINDEX);
	}

	sol::environment plugin_environment(sol::state_view& state)
	{
		const sol::table globals = state.globals();
		state[rom::g_lua_api_namespace]["game"] = globals;
		auto plugin_globals = state.create_table();
		for (const auto& [key, value] : globals)
		{
			if (!key.is<const char*>() || !std::isupper(static_cast<unsigned char>(key.as<const char*>()[0])))
			{
				plugin_globals[key] = value;
			}
		}
		plugin_globals[rom::g_lua_api_namespace] = state[rom::g_lua_api_namespace];
		plugin_globals["_G"] = plugin_globals;
		return sol::environment(state, sol::create, plugin_globals);
	}

	int check_lua_version(lua_State* L)
	{
		luaL_checkversion(L);
		return 0;
	}

	void hook_in(lua_State* L)
	{
		if (!L || g_manager)
		{
			return;
		}

		luaO_nilobject_external_address = reinterpret_cast<intptr_t>(g_nil_object);
		dummynode_external_address = reinterpret_cast<intptr_t>(g_dummy_node);

		lua_pushcfunction(L, check_lua_version);
		if (lua_pcall(L, 0, 0, 0) != LUA_OK)
		{
			const auto* error = lua_tostring(L, -1);
			LOG(ERROR) << "Game Lua version check failed: " << (error ? error : "unknown Lua error");
			lua_pop(L, 1);
			return;
		}

		auto& files = big::g_file_manager;
		auto manager = std::make_unique<big::lua_manager>(L, big::version::VERSION_NUMBER,
		    files.get_project_folder("config"), files.get_project_folder("plugins_data"),
		    files.get_project_folder("plugins"), bind_game_lua, plugin_environment);
		// Enable the watcher when the game has a Lua-thread pump for its queue.
		manager->init<big::lua_module_ext>(false);
		g_manager = manager.release();
		LOG(INFO) << "state is valid";
	}

	const char* canonical_chunk_name(const char* name)
	{
		const auto chunk = std::string_view(name);
		for (const std::string_view prefix : {"@Content/Scripts/", "Content/Scripts/"})
		{
			if (chunk.starts_with(prefix))
			{
				return name + prefix.size();
			}
		}
		return name;
	}

	bool shares_lua_vm(lua_State* thread, lua_State* state)
	{
		return state && G(thread) == G(state);
	}

	int game_loadbuffer(lua_State* L, const char* data, size_t size, const char* name, const char* mode)
	{
		const std::scoped_lock guard(lua_mutex());
		const auto loadbuffer = original<game_loadbuffer>();
		const auto release = [](lovely_buffer* patch)
		{
			if (patch->status == lovely_status::patched)
			{
				std::free(patch->data);
			}
			std::free(patch);
		};
		std::unique_ptr<lovely_buffer, decltype(release)> patch(nullptr, release);
		if (g_lovely_ready && name && data && shares_lua_vm(L, *g_game_state))
		{
			patch.reset(lovely_apply_buffer_patches(data, size, canonical_chunk_name(name), g_plugins_path->c_str()));
			if (patch && patch->status == lovely_status::patched)
			{
				data = patch->data;
				size = patch->size;
			}
			else if (patch && patch->status != lovely_status::unchanged)
			{
				LOG(WARNING) << "Lovely failed for " << name << " (status " << static_cast<int32_t>(patch->status) << ")";
			}
		}

		const auto result = loadbuffer(L, data, size, name, mode);
		if (result == LUA_OK && name && g_script_import && shares_lua_vm(L, g_script_import->state) &&
		    g_script_import->environment && g_script_import->filename == canonical_chunk_name(name))
		{
			g_script_import->chunk = lua_topointer(L, -1);
		}
		return result;
	}

	int game_pcall(lua_State* L, int nargs, int nresults, int errfunc, int ctx, lua_CFunction k)
	{
		const std::scoped_lock guard(lua_mutex());
		const int function_index = -nargs - 1;
		if (g_script_import && shares_lua_vm(L, g_script_import->state) && g_script_import->chunk &&
		    g_script_import->chunk == lua_topointer(L, function_index))
		{
			g_script_import->chunk = nullptr;
			// Sol pushes the environment on the stack that owns its reference.
			const sol::environment environment(L, *g_script_import->environment);
			sol::set_environment(environment, sol::stack_reference(L, function_index));
			g_script_import->environment.reset();
		}
		return original<game_pcall>()(L, nargs, nresults, errfunc, ctx, k);
	}

	void* game_malloc(void* ud, void* ptr, size_t old_size, size_t new_size)
	{
		const std::scoped_lock guard(lua_mutex());
		return original<game_malloc>()(ud, ptr, old_size, new_size);
	}

	void game_init_lua()
	{
		*g_memory_pool_size = 0;
		original<game_init_lua>()();
	}

	void game_load_script(const char* filename)
	{
		const std::scoped_lock guard(lua_mutex());
		const auto load = original<game_load_script>();
		struct restore_import
		{
			script_import* previous;
			~restore_import() { g_script_import = previous; }
		} restore{std::exchange(g_script_import, nullptr)};

		if (!filename)
		{
			load(filename);
			return;
		}

		if (std::string_view(filename) == "Main.lua")
		{
			try
			{
				hook_in(*g_game_state);
			}
			catch (const std::exception& error)
			{
				LOG(ERROR) << "Could not initialize the game Lua manager: " << error.what();
			}
		}

		script_import script{*g_game_state, filename, nullptr, {}};
		for (auto& callback : import_callbacks(&big::lua_module_data_ext::m_on_pre_import))
		{
			auto result = callback(filename, script.environment ? sol::object(*script.environment) : sol::make_object(script.state, sol::lua_nil));
			if (result.valid() && result.get_type() == sol::type::table)
			{
				script.environment = result.get<sol::environment>();
			}
		}

		g_script_import = &script;
		load(filename);
		g_script_import = nullptr;

		for (auto& callback : import_callbacks(&big::lua_module_data_ext::m_on_post_import))
		{
			callback(filename);
		}
	}
}

void h2m_init_game_lua()
{
	const memory::module game("");
	const auto uuid = read_game_uuid(game);
	if (uuid != verified_game_uuid)
	{
		uuid_string_t found = "unavailable";
		if (uuid)
		{
			uuid_unparse_upper(uuid->data(), found);
		}
		LOG(WARNING) << "Unsupported Hades II build (UUID " << found << "). All game hooks disabled.";
		return;
	}

#ifdef H2M_GAME_SMOKETEST
	const char* smoke_test = std::getenv("H2M_GAMETEST");
	if (smoke_test && std::string_view(smoke_test) == "1")
	{
		h2m_run_game_smoketest();
		return;
	}
#endif

	auto hooks = std::array{
	    redirect<&luaV_execute, true>("_Z12luaV_executeP9lua_State"),
	    redirect<&lua_callk>("lua_callk"),
	    redirect<&lua_checkstack>("lua_checkstack"),
	    redirect<&lua_createtable>("lua_createtable"),
	    redirect<&lua_error>("lua_error"),
	    redirect<&lua_gc>("lua_gc"),
	    redirect<&lua_getfield>("lua_getfield"),
	    redirect<&lua_getmetatable>("lua_getmetatable"),
	    redirect<&lua_gettable>("lua_gettable"),
	    redirect<&lua_insert>("lua_insert"),
	    redirect<&lua_pcallk, true>("lua_pcallk"),
	    redirect<&lua_load>("lua_load"),
	    redirect<&luaL_ref>("luaL_ref"),
	    redirect<&lua_rawseti>("lua_rawseti"),
	    redirect<&luaH_setint>("_Z11luaH_setintP9lua_StateP5TableiP10lua_TValue"),
	    redirect<&luaH_newkey>("_Z11luaH_newkeyP9lua_StateP5TablePK10lua_TValue"),
	    redirect<&luaH_resize>("_Z11luaH_resizeP9lua_StateP5Tableii"),
	    redirect<&luaM_realloc_>("_Z13luaM_realloc_P9lua_StatePvmm"),
	    redirect<&luaH_free>("_Z9luaH_freeP9lua_StateP5Table"),
	    redirect<&luaH_getn, true>("_Z9luaH_getnP5Table"),
	    redirect<&luaH_new>("_Z8luaH_newP9lua_State"),
	    redirect<&luaH_resizearray>("_Z16luaH_resizearrayP9lua_StateP5Tablei"),
	    // luaL_checkversion_ compares version pointers as well as the version number.
	    redirect<&lua_version>("lua_version"),
	    game_hook<&game_loadbuffer>("luaL_loadbufferx"),
	    game_hook<&game_pcall>("lua_pcallk"),
	    game_hook<&game_malloc>("_ZL8l_mallocPvS_mm"),
	    game_hook<&game_init_lua>("_ZN3sgg13ScriptManager7InitLuaEv"),
	    game_hook<&game_load_script>("_ZN3sgg13ScriptManager4LoadEPKc"),
	};

	bool missing_symbol = false;
	const auto resolve = [&](const char* symbol)
	{
		const auto address = game.get_symbol(symbol);
		if (!address)
		{
			LOG(ERROR) << "Game Lua symbol missing or ambiguous: " << symbol;
			missing_symbol = true;
		}
		return address;
	};

	g_game_state = resolve("_ZN3sgg13ScriptManager12LuaInterfaceE").as<lua_State**>();
	g_memory_pool_size = resolve("_ZN3sgg13ConfigOptions17LuaMemoryPoolSizeE").as<int*>();
	g_nil_object = resolve("luaO_nilobject_").as<const TValue*>();
	g_dummy_node = resolve("_ZL10dummynode_").as<const Node*>();
	for (auto& hook : hooks)
	{
		auto address = resolve(hook.symbol).as<void*>();
		hook.set_game_address(address);
		if (!hook.target)
		{
			hook.target = address;
		}
	}

	if (missing_symbol)
	{
		LOG(ERROR) << "Game Lua hooks disabled: symbol lookup failed";
		return;
	}

	static auto plugins_path = big::g_file_manager.get_project_folder("plugins").get_path().string();
	g_plugins_path = &plugins_path;
	const auto lovely_result = lovely_init(g_plugins_path->c_str());
	g_lovely_ready = lovely_result == 0;
	LOG(INFO) << "lovely_init returned " << lovely_result;

	static big::thread_pool thread_pool;
	static const struct stop_threads
	{
		~stop_threads() { thread_pool.destroy(); }
	} stop;

	static big::byte_patch_manager byte_patches;
	const std::scoped_lock guard(lua_mutex());
	// Disabled detours stay registered after a failure. The macOS loader creates only one hooking object.
	auto hooking = std::make_unique<big::hooking>();
	for (const auto& hook : hooks)
	{
		big::hooking::detour_hook_helper::add(hook.symbol, hook.target, hook.detour);
	}
	try
	{
		hooking->enable();
	}
	catch (...)
	{
		hooking->disable();
		throw;
	}
	if (!hooking->all_detours_enabled())
	{
		hooking->disable();
		LOG(ERROR) << "Game Lua hooks disabled: detour installation failed";
		return;
	}

	static const auto installed_hooks = std::move(hooking);
	h2m::macos::install_content_hooks(game);
	h2m::macos::install_overlay(game);
	LOG(INFO) << "Game Lua hooks enabled";
}
