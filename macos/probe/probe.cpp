// Phase 0 probe: proves the dylib is loaded into the Hades II process and
// records facts needed later (image slide, UUID, exported Lua symbols).
//
// Log path: $H2M_PROBE_LOG if set, else /tmp/h2m_probe.<pid>.log.
// The file is opened with O_NOFOLLOW and the record ends with "=== end pid=N ===",
// so a launcher can tell a complete record from a truncated one.

#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

static FILE* open_log()
{
	char fallback[64];
	const char* path = getenv("H2M_PROBE_LOG");
	if (!path || !*path)
	{
		snprintf(fallback, sizeof(fallback), "/tmp/h2m_probe.%d.log", getpid());
		path = fallback;
	}

	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
	{
		fprintf(stderr, "[h2m probe] cannot open log %s: %s\n", path, strerror(errno));
		return nullptr;
	}
	FILE* f = fdopen(fd, "a");
	if (!f)
	{
		fprintf(stderr, "[h2m probe] fdopen failed for %s: %s\n", path, strerror(errno));
		close(fd);
	}
	return f;
}

static void log_main_image(FILE* f)
{
	// Inserted dylibs load before the executable, so index 0 is not reliable.
	uint32_t index = UINT32_MAX;
	for (uint32_t i = 0; i < _dyld_image_count(); i++)
	{
		const mach_header* h = _dyld_get_image_header(i);
		if (h && h->filetype == MH_EXECUTE)
		{
			index = i;
			break;
		}
	}
	if (index == UINT32_MAX)
	{
		fprintf(f, "main image: not found\n");
		return;
	}

	const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(index));
	fprintf(f, "main image: %s\n", _dyld_get_image_name(index));
	fprintf(f, "slide: 0x%lx\n", static_cast<unsigned long>(_dyld_get_image_vmaddr_slide(index)));
	if (header->magic != MH_MAGIC_64)
	{
		return;
	}

	fprintf(f, "cputype: 0x%x (%s)\n", header->cputype, header->cputype == CPU_TYPE_ARM64 ? "arm64" : "other");

	auto cmd = reinterpret_cast<const load_command*>(header + 1);
	for (uint32_t i = 0; i < header->ncmds; i++)
	{
		if (cmd->cmd == LC_UUID)
		{
			const uint8_t* u = reinterpret_cast<const uuid_command*>(cmd)->uuid;
			fprintf(f, "uuid: ");
			for (int b = 0; b < 16; b++)
			{
				fprintf(f, "%02X%s", u[b], (b == 3 || b == 5 || b == 7 || b == 9) ? "-" : "");
			}
			fprintf(f, "\n");
			break;
		}
		cmd = reinterpret_cast<const load_command*>(reinterpret_cast<const uint8_t*>(cmd) + cmd->cmdsize);
	}
}

static void log_lua_symbols(FILE* f)
{
	// Observations at constructor time only: libraries loaded later are not covered,
	// and stripped internals need Ghidra/patterns (Phase 2).
	struct Sym
	{
		const char* name;
		const char* note;
	};
	static const Sym syms[] = {
	    {"lua_pcallk", ""},
	    {"luaL_loadbufferx", ""},
	    {"lua_newstate", ""},
	    {"luaL_newstate", ""},
	    {"lua_getfield", ""},
	    {"luaH_new", "internal, usually not exported"},
	    {"index2addr", "static in stock Lua, usually not exported"},
	    {"lua_pcall", "macro in Lua 5.2+, a miss means nothing"},
	    {"luaL_loadbuffer", "macro in Lua 5.2+, a miss means nothing"},
	};

	for (const Sym& s : syms)
	{
		void* main_only = dlsym(RTLD_MAIN_ONLY, s.name);
		void* any       = main_only ? main_only : dlsym(RTLD_DEFAULT, s.name);

		const char* owner = "-";
		Dl_info info;
		if (any && dladdr(any, &info) && info.dli_fname)
		{
			owner = info.dli_fname;
		}

		fprintf(f, "dlsym %-18s main=%p any=%p owner=%s%s%s\n", s.name, main_only, any, owner, *s.note ? "  # " : "", s.note);
	}
}

__attribute__((constructor)) static void h2m_probe_init()
{
	FILE* f = open_log();
	if (!f)
	{
		return;
	}

	time_t now = time(nullptr);
	char when[64];
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&now));
	fprintf(f, "=== h2m probe loaded %s pid=%d ===\n", when, getpid());
	log_main_image(f);
	log_lua_symbols(f);
	fprintf(f, "image count: %u\n", _dyld_image_count());
	fprintf(f, "=== end pid=%d ===\n", getpid());

	if (ferror(f))
	{
		fprintf(stderr, "[h2m probe] write to log failed\n");
	}
	if (fclose(f) != 0)
	{
		fprintf(stderr, "[h2m probe] closing log failed: %s\n", strerror(errno));
	}
}
