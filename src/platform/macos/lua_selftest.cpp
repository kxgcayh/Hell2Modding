#include "version.hpp"

#include <file_manager/file_manager.hpp>
#include <logger/logger.hpp>
#include <lua/lua_manager.hpp>
#include <rom/rom.hpp>

extern "C"
{
#include <lobject.h>
#include <ltable.h>
}

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>

namespace
{
	namespace fs = std::filesystem;
	using namespace std::chrono_literals;
	constexpr std::string_view plugin_guid = "Hell2Modding-LuaSelfTest";

	void require(bool condition, const char* message)
	{
		if (!condition)
		{
			throw std::runtime_error(message);
		}
	}

	sol::environment plugin_environment(sol::state_view& state)
	{
		sol::table globals = state.globals();
		state[rom::g_lua_api_namespace]["game"] = globals;

		sol::table plugin_globals = state.create_table();
		for (const auto& [key, value] : globals)
		{
			// Match the Windows loader's filter for native game globals.
			if (!key.is<const char*>() || !std::isupper(static_cast<unsigned char>(key.as<const char*>()[0])))
			{
				plugin_globals[key] = value;
			}
		}
		plugin_globals[rom::g_lua_api_namespace] = state[rom::g_lua_api_namespace];
		plugin_globals["_G"] = plugin_globals;
		return sol::environment(state, sol::create, plugin_globals);
	}

	void write_file(const fs::path& path, std::string_view contents)
	{
		std::ofstream file(path);
		file << contents;
		file.close();
		require(file.good(), "could not write the Lua self-test fixture");
	}

	void wait_for(big::lua_manager& manager, auto predicate, const char* message)
	{
		const auto deadline = std::chrono::steady_clock::now() + 5s;
		do
		{
			manager.process_file_watcher_queue();
			if (predicate())
			{
				return;
			}
			std::this_thread::sleep_for(25ms);
		} while (std::chrono::steady_clock::now() < deadline);
		throw std::runtime_error(message);
	}

	void run_test()
	{
		// The fork expects sentinels supplied by the owner of the Lua state.
		static const Node dummy_node{{NILCONSTANT}, {{NILCONSTANT, nullptr}}};
		luaO_nilobject_external_address = reinterpret_cast<intptr_t>(&luaO_nilobject_);
		dummynode_external_address = reinterpret_cast<intptr_t>(&dummy_node);

		std::unique_ptr<lua_State, decltype(&lua_close)> lua(luaL_newstate(), lua_close);
		require(lua != nullptr, "could not create the test Lua state");
		luaL_openlibs(lua.get());

		auto& files = big::g_file_manager;
		auto plugins = files.get_project_folder("plugins");
		auto plugins_data = files.get_project_folder("plugins_data");
		big::lua_manager manager(
		    lua.get(), big::version::VERSION_NUMBER, files.get_project_folder("config"), plugins_data, plugins,
		    [](sol::state_view& state, sol::table&)
		    {
			    // The standalone host supplies the libraries used by Hell2Modding's extended init callback.
			    state.open_libraries(sol::lib::package, sol::lib::os, sol::lib::debug, sol::lib::io);
		    },
		    plugin_environment);
		manager.init<big::lua_module>(true);

		const auto found = std::ranges::find_if(manager.m_modules, [](const auto& mod)
		{
			return mod->guid() == plugin_guid;
		});
		require(found != manager.m_modules.end(), "fixture plugin did not load");
		auto& mod = **found;
		auto phase = [&] { return mod.env().get<sol::optional<int>>("lua_selftest_phase").value_or(0); };
		auto runs = [&] { return mod.env().get<sol::optional<int>>("lua_selftest_runs").value_or(0); };
		require(phase() == 1 && runs() == 1 && mod.m_error_count == 0, "fixture plugin assertions failed on initial load");
		require(mod.m_data.m_independent_gui.size() == 1, "plugin ImGui callback was not registered");

		const auto watched_file = plugins_data.get_path() / plugin_guid / "nested" / "watch.txt";
		write_file(watched_file, "dispatch callback\n");
		wait_for(manager, [&]
		{
			return mod.env().get<sol::optional<std::string>>("lua_selftest_watch").value_or("") == "nested/watch.txt";
		}, "rom.path.add_file_watcher did not report the new file");

		const auto script = plugins.get_path() / plugin_guid / "scripts" / "phase.lua";
		write_file(script, "return 2\n");
		wait_for(manager, [&] { return phase() == 2; }, "in-place Lua edit did not trigger hot reload");
		require(runs() == 2 && manager.m_hot_reloading_generation_count == 1, "first reload did not read the saved config");

		const auto replacement = script.parent_path() / "editor.tmp";
		write_file(replacement, "return 3\n");
		fs::rename(replacement, script);
		wait_for(manager, [&] { return phase() == 3; }, "atomic Lua replacement did not trigger hot reload");
		require(runs() == 3 && mod.m_error_count == 0 && manager.m_hot_reloading_generation_count == 2,
		    "second reload did not read the saved config");
		LOG(INFO) << "Lua self-test passed: callback, in-place edit, atomic replacement, and two hot reloads";
	}
}

extern "C" __attribute__((visibility("default"))) int h2m_run_lua_selftest()
{
	if (!std::getenv("H2M_LUA_SELFTEST") || !std::getenv("rom_modding_root_folder") ||
	    rom::g_project_name != "Hell2Modding")
	{
		std::fputs("Lua self-test requires an initialized loader and a temporary modding root\n", stderr);
		return 1;
	}

	try
	{
		run_test();
		al::Logger::FlushQueue();
		return 0;
	}
	catch (const std::exception& error)
	{
		std::fprintf(stderr, "Lua self-test failed: %s\n", error.what());
		al::Logger::FlushQueue();
		return 1;
	}
}
