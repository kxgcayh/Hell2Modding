// macOS entry point for Hell2Modding (replaces DllMain + dll_proxy on Windows).
// Loaded into Hades II via DYLD_INSERT_LIBRARIES; see docs/macos.md.
//
// Phase 1: only proves the real build links and loads. Game-dependent init
// (symbol resolution, Lua hooks) is added in Phase 2.

#include "version.hpp"

#include <mach-o/dyld.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace
{
	std::filesystem::path log_path()
	{
		if (const char* env = std::getenv("H2M_LOG"); env && *env)
		{
			return env;
		}
		const char* home = std::getenv("HOME");
		return std::filesystem::path(home ? home : "/tmp") / "Library/Logs/Hell2Modding/hell2modding.log";
	}

	std::string executable_path()
	{
		uint32_t size = 0;
		_NSGetExecutablePath(nullptr, &size);
		std::string path(size, '\0');
		if (_NSGetExecutablePath(path.data(), &size) != 0)
		{
			return {};
		}
		path.resize(std::char_traits<char>::length(path.c_str()));
		return path;
	}

	__attribute__((constructor)) void hell2modding_entry()
	{
		static std::atomic_bool initialized = false;
		if (initialized.exchange(true))
		{
			return;
		}

		const auto path = log_path();
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);

		FILE* f = std::fopen(path.c_str(), "a");
		if (!f)
		{
			std::fprintf(stderr, "[Hell2Modding] cannot open log %s\n", path.c_str());
			return;
		}

		std::fprintf(f, "Hell2Modding %s (%s, %s) loaded in pid %d\n", big::version::VERSION_NUMBER, big::version::GIT_SHA1, big::version::GIT_BRANCH, getpid());
		std::fprintf(f, "executable: %s\n", executable_path().c_str());
		std::fclose(f);
	}
} // namespace
