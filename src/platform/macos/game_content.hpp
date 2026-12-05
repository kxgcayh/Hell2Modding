#pragma once

#include <string_view>

namespace memory
{
	class module;
}

namespace h2m::macos
{
	void install_content_hooks(const memory::module& game);
	bool content_redirects_ready();
	bool sjson_callbacks_ready();
	bool content_enumeration_ready();

	class scoped_bank_path
	{
	public:
		explicit scoped_bank_path(std::string_view path);
		~scoped_bank_path();
		scoped_bank_path(const scoped_bank_path&) = delete;
		scoped_bank_path& operator=(const scoped_bank_path&) = delete;

	private:
		std::string_view m_previous;
	};
}
