#pragma once

namespace memory
{
	class module;
}

namespace h2m::macos
{
	struct game_input_capture
	{
		bool keyboard;
		bool mouse;
	};

	game_input_capture overlay_input_capture();
	bool install_overlay_input(const memory::module& game);
}
