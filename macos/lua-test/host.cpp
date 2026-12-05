#include <cstdio>
#include <dlfcn.h>

int main()
{
	using test_fn = int (*)();
	const auto test = reinterpret_cast<test_fn>(dlsym(RTLD_DEFAULT, "h2m_run_lua_selftest"));
	if (!test)
	{
		std::fprintf(stderr, "Lua self-test entry unavailable: %s\n", dlerror());
		return 1;
	}
	return test();
}
