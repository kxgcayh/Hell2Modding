// macOS entry point for Hell2Modding (replaces DllMain + dll_proxy on Windows).
// Loaded into Hades II via DYLD_INSERT_LIBRARIES; see docs/macos.md.

#include "version.hpp"

#include <config/config.hpp>
#include <file_manager/file_manager.hpp>
#include <logger/logger.hpp>
#include <paths/paths.hpp>
#include <platform/platform.hpp>
#include <rom/rom.hpp>

#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string_view>

#ifdef H2M_GAME_SMOKETEST
void h2m_run_game_smoketest();
#endif
void h2m_init_game_lua();

namespace
{
	constexpr std::string_view game_executable = "Hades II";

	__attribute__((constructor)) void hell2modding_entry() noexcept
	{
		static std::atomic_bool initialized = false;
		if (initialized.exchange(true))
		{
			return;
		}

		try
		{
			const auto executable = big::platform::main_module_path();
			const char* force_init = std::getenv("H2M_FORCE_INIT");
			if (executable.filename() != game_executable && !(force_init && std::string_view(force_init) == "1"))
			{
				return;
			}
			if (!rom::is_rom_enabled())
			{
				return;
			}

			rom::init("Hell2Modding", game_executable, "rom");
			const auto root_folder = big::paths::get_project_root_folder();
			big::g_file_manager.init(root_folder);
			big::paths::init_dump_file_path();
			big::config::init_general();

			static const auto logger_instance = std::make_unique<big::logger>(
			    rom::g_project_name, big::g_file_manager.get_project_file("./LogOutput.log"));
			static const struct logger_cleanup
			{
				~logger_cleanup()
				{
					al::Logger::Destroy();
				}
			} cleanup;

			LOG(INFO) << rom::g_project_name << " " << big::version::VERSION_NUMBER << " (" << big::version::GIT_SHA1 << ", "
			          << big::version::GIT_BRANCH << ") loaded in pid " << getpid() << ", executable " << executable.string();
			if (executable.filename() == game_executable)
			{
#ifdef H2M_GAME_SMOKETEST
				const char* smoke_test = std::getenv("H2M_GAMETEST");
				if (smoke_test && std::string_view(smoke_test) == "1")
				{
					h2m_run_game_smoketest();
					return;
				}
#endif
				h2m_init_game_lua();
			}
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "[Hell2Modding] initialization failed: %s\n", error.what());
		}
		catch (...)
		{
			std::fputs("[Hell2Modding] initialization failed: unknown error\n", stderr);
		}
	}
} // namespace
