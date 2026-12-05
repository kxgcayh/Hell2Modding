#ifdef __APPLE__
#include <sol/sol.hpp>
#include "platform/macos/game_bindings.hpp"
#endif
#include "gui_ext.hpp"

#include "gui/gui.hpp"

#include <lua/bindings/gui.hpp>

namespace lua::gui_ext
{
	static bool is_open()
	{
#ifdef __APPLE__
		const std::scoped_lock lock(h2m::macos::lua_mutex());
#endif
		return big::g_gui && big::g_gui->is_open();
	}

	static void toggle()
	{
#ifdef __APPLE__
		const std::scoped_lock lock(h2m::macos::lua_mutex());
#endif
		if (big::g_gui)
		{
			big::g_gui->toggle(!big::g_gui->is_open());
		}
	}

	void bind(sol::table& state)
	{
		lua::gui::g_on_is_open = is_open;
		lua::gui::g_on_toggle  = toggle;
	}
} // namespace lua::gui_ext
