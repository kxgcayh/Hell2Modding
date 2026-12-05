#pragma once

namespace memory
{
	class module;
}

namespace h2m::macos
{
	void install_overlay(const memory::module& game);
	void reset_overlay_frame();
}
