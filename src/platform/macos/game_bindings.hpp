#pragma once

#include <cstdint>
#include <mutex>

namespace sgg
{
	struct HashGuid
	{
		unsigned int mId;
	};
	static_assert(sizeof(HashGuid) == 4);

	enum class PackageGroup : int8_t
	{
		Weapons = 0,
		Level = 1,
		Base = 2,
	};
}

namespace h2m::macos
{
	std::recursive_mutex& lua_mutex();
	void resolve_binding_symbols();
}
