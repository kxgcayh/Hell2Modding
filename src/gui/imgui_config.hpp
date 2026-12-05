#pragma once

#if defined(__APPLE__) && !defined(NDEBUG)
#include <cstdio>
#include <cstdlib>

// Windows builds compile asserts out and rely on ImGui's own recovery, e.g. when a mod's
// Lua callback errors between Begin and End. Log each failing site once and continue the
// same way; test hosts set H2M_IMGUI_ASSERT_ABORT=1 to stop at the first failure.
inline void h2m_imgui_assert_failed(const char* expression, const char* file, int line)
{
	std::fprintf(stderr, "[ERROR] ImGui assertion failed: %s (%s:%d)\n", expression, file, line);
	std::fflush(stderr);
	if (std::getenv("H2M_IMGUI_ASSERT_ABORT"))
	{
		std::abort();
	}
}

#define IM_ASSERT(_EXPR)                                                                         \
	((void)((_EXPR) ? (void)0 : [](const char* expression, const char* file, int line) {         \
		static bool reported = false;                                                            \
		if (!reported)                                                                           \
		{                                                                                        \
			reported = true;                                                                     \
			h2m_imgui_assert_failed(expression, file, line);                                     \
		}                                                                                        \
	}(#_EXPR, __FILE__, __LINE__)))
#else
// Disable asserts
#define IM_ASSERT(_EXPR) ((void)(_EXPR))
#endif
